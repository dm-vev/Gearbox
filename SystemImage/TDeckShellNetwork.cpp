// Layer: System Image. Core 0 network diagnostics, driven by the existing Wi-Fi pump.
#include "TDeckShellNetwork.hpp"
#include "TDeckWifiLinkPump.hpp"
#include "gbx/Api/Networking/DnsWireCodec.hpp"

namespace gbx::system_image
{
namespace net = api::networking;
namespace fnd = foundation;
using Code = fnd::StatusCode;

bool NetShellPort::Online() const noexcept
{
    return m_deps.wifi && m_deps.wifi->Phase() == WifiLinkPhase::Ready &&
           m_deps.wifi->IsDhcpBound() && m_deps.bridgeSync.IsWifiConnected();
}

NetShellPort::Result NetShellPort::Ping(std::string_view host, Output out) noexcept
{
    return Begin(Operation::Ping, host, out);
}

NetShellPort::Result NetShellPort::ResolveDns(std::string_view host, Output out) noexcept
{
    return Begin(Operation::Dns, host, out);
}

NetShellPort::Result NetShellPort::HttpGet(std::string_view url, Output out) noexcept
{
    if (Pending())
        return fnd::unexpected(fnd::Status{Code::Busy});
    if (const auto st = ParseUrl(url); !st.is_ok())
        return fnd::unexpected(st);
    return Begin(Operation::Http, m_host.view(), out);
}

NetShellPort::Result NetShellPort::Begin(Operation op, std::string_view host, Output out) noexcept
{
    if (Pending())
        return fnd::unexpected(fnd::Status{Code::Busy});
    if (!Online())
        return fnd::unexpected(fnd::Status{Code::DeviceOffline});
    if (host.ends_with('.'))
        host.remove_suffix(1);
    if (!net::DnsWireCodec::IsValidHostname(host) ||
        (op != Operation::Http && !m_host.assign(host)))
        return fnd::unexpected(fnd::Status{Code::InvalidArgument});
    const auto& cfg = m_deps.bridgeSync.Netif().Config();
    m_local = cfg.localIp;
    m_dns = cfg.dnsServer;
    m_op = op;
    m_length = 0;
    m_status = fnd::Status::ok();
    ++m_sequence;
    m_port = static_cast<std::uint16_t>(40000U + m_sequence % 8000U);
    const auto now = m_deps.bridgeSync.NowMs();
    m_deadline = now + 8000U;
    m_retry = now;
    m_link = m_deps.wifi;
    m_link->AttachShell(this);
    m_phase = Ip::try_parse(host, m_remote).is_ok() ? Phase::Send : Phase::Resolve;
    Tick(now);
    if (m_phase == Phase::Done)
        return Poll(out);
    return fnd::unexpected(fnd::Status{Code::WouldBlock});
}

void NetShellPort::Finish(fnd::Status status) noexcept
{
    if (m_link)
        m_link->AttachShell(nullptr);
    m_link = nullptr;
    m_status = status;
    m_phase = Phase::Done;
}

void NetShellPort::Cancel() noexcept
{
    if (m_link && m_op == Operation::Http)
        CloseHttp(m_deps.bridgeSync.NowMs());
    Finish(Code::Canceled);
    m_phase = Phase::Idle;
}

void NetShellPort::LinkLost() noexcept
{
    Finish(Code::DeviceOffline);
}

NetShellPort::Result NetShellPort::Poll(Output out) noexcept
{
    if (m_phase != Phase::Done)
        return fnd::unexpected(fnd::Status{Pending() ? Code::WouldBlock : Code::InvalidState});
    if (!m_status.is_ok())
    {
        m_phase = Phase::Idle;
        return fnd::unexpected(m_status);
    }
    if (out.size() <= m_length)
        return fnd::unexpected(fnd::Status{Code::BufferTooSmall});
    std::copy_n(m_result.data(), m_length, out.data());
    out[m_length] = '\0';
    m_phase = Phase::Idle;
    return m_length;
}

void NetShellPort::Tick(std::uint64_t now) noexcept
{
    if (!m_link)
        return;
    if (!Online() || m_local != m_deps.bridgeSync.Netif().Config().localIp)
        return LinkLost();
    if (now >= m_deadline)
    {
        if (m_op == Operation::Http)
            CloseHttp(now);
        return Finish(Code::TimedOut);
    }
    if (now < m_retry || (m_phase != Phase::Send && m_phase != Phase::Resolve))
        return;
    const auto st = m_phase == Phase::Resolve ? SendQuery(now) : SendProbe(now);
    if (st.code() == Code::WouldBlock)
        m_retry = now + 250U;
    else if (!st.is_ok())
        Finish(st);
}

fnd::Status NetShellPort::SendQuery(std::uint64_t now) noexcept
{
    if (m_dns.is_unspecified())
        return Code::HostUnreachable;
    std::array<std::uint8_t, 160> name{};
    const auto n =
        net::DnsWireCodec::EncodeQuery(m_sequence, m_host.view(), net::DnsRecordType::A, name);
    if (!n)
        return n.error();
    std::array<std::uint8_t, 168> wire{};
    const auto bytes =
        net::BareMetalNetif::EncodeUdp(m_local, m_dns, {m_port, 53U, {name.data(), *n}}, wire);
    if (!bytes)
        return bytes.error();
    auto st = m_link->SendIp(m_dns, net::IpProtocol::Udp, {wire.data(), *bytes}, now);
    if (st.is_ok())
        m_phase = Phase::WaitDns;
    return st;
}

fnd::Status NetShellPort::SendProbe(std::uint64_t now) noexcept
{
    if (m_remote.is_unspecified() || m_remote.is_broadcast() || m_remote.is_loopback() ||
        m_remote.is_multicast())
        return Code::InvalidArgument;
    if (m_op == Operation::Dns)
    {
        m_length = fnd::BufferWriter{m_result}.write(m_remote.format().view()).write("\n").size();
        Finish(Code::Ok);
        return Code::Ok;
    }
    const bool ping = m_op == Operation::Ping;
    std::array<std::uint8_t, 64> wire{};
    if (!ping)
    {
        m_tcp = {};
        m_tcp.AttachRxBuffer(m_tcpRx);
    }
    const auto n =
        ping ? net::BareMetalNetif::EncodeIcmpEcho(
                   {net::IcmpEchoPacket::kTypeEchoRequest, 0U, m_port, m_sequence, {}}, wire)
             : m_tcp.InitiateConnect(
                   m_local, m_port, m_remote, m_httpPort,
                   static_cast<std::uint32_t>(now) ^ (std::uint32_t{m_sequence} << 16U), now, wire);
    if (!n)
        return n.error();
    auto st = m_link->SendIp(m_remote, ping ? net::IpProtocol::Icmp : net::IpProtocol::Tcp,
                             {wire.data(), *n}, now);
    if (st.is_ok())
    {
        m_sent = now;
        m_phase = ping ? Phase::WaitEcho : Phase::Handshake;
    }
    return st;
}

void NetShellPort::ReceiveDns(Bytes data) noexcept
{
    const auto udp = net::BareMetalNetif::DecodeUdp(m_dns, m_local, data);
    if (!udp || udp->srcPort != 53U || udp->dstPort != m_port)
        return;
    const auto reply = net::DnsWireCodec::DecodeMessage(udp->payload);
    if (!reply || reply->header.id != m_sequence || !reply->header.IsResponse() ||
        reply->questionCount != 1U || reply->questions[0].name.view() != m_host.view() ||
        reply->questions[0].type != net::DnsRecordType::A ||
        reply->questions[0].rrClass != net::DnsClass::Internet)
        return;
    if (reply->header.IsTruncated() || reply->header.ResponseCode() != 0U)
        return Finish(reply->header.ResponseCode() == 3U ? Code::NotFound : Code::ProtocolError);
    auto target = m_host.view();
    for (unsigned i = 0; i < reply->answerCount; ++i)
    {
        const auto& rr = reply->answers[i];
        if (rr.rrClass != net::DnsClass::Internet || rr.name.view() != target)
            continue;
        if (rr.type == net::DnsRecordType::Cname)
            target = rr.targetName.view();
        if (rr.type == net::DnsRecordType::A)
        {
            m_remote = rr.ipv4;
            m_phase = Phase::Send;
            return;
        }
    }
    Finish(Code::NotFound);
}

bool NetShellPort::Receive(const net::Ipv4Header& ip, Bytes payload, std::uint64_t now) noexcept
{
    if (ip.dstIp != m_local || now >= m_deadline)
        return false;
    if (m_phase == Phase::WaitDns && ip.protocol == net::IpProtocol::Udp && ip.srcIp == m_dns)
        ReceiveDns(payload);
    else if (ip.srcIp == m_remote && m_phase == Phase::WaitEcho &&
             ip.protocol == net::IpProtocol::Icmp)
    {
        auto echo = net::BareMetalNetif::DecodeIcmpEcho(payload);
        if (echo && echo->type == net::IcmpEchoPacket::kTypeEchoReply && !echo->code &&
            echo->identifier == m_port && echo->sequence == m_sequence && echo->payload.empty())
        {
            m_length = fnd::BufferWriter{m_result}
                           .write("reply from ")
                           .write(m_remote.format().view())
                           .write(" time=")
                           .write_u64(now - m_sent)
                           .write(" ms\n")
                           .size();
            Finish(Code::Ok);
        }
    }
    else if ((m_phase == Phase::Handshake || m_phase == Phase::Response) &&
             ip.protocol == net::IpProtocol::Tcp && ip.srcIp == m_remote)
    {
        const auto seg = net::BareMetalTcpConnection::DecodeSegment(ip.srcIp, ip.dstIp, payload);
        if (!seg || seg->dstPort != m_port || seg->srcPort != m_httpPort)
            return false;
        ReceiveHttp(payload, now);
        return true;
    }
    return false;
}
} // namespace gbx::system_image
