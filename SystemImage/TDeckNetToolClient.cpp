/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckNetToolClient.cpp
 *
 * Real `ping`, `dns`, and `wifi` implementations using `BareMetalNetif` (ICMP),
 * `BareMetalDnsCache` (RFC 1035), and POSIX sockets on Host. HTTP GET lives in
 * `TDeckNetToolHttp.cpp`. Zero heap allocation.
 */

#include "TDeckNetToolClient.hpp"

#include <cstring>

#include "gbx/Foundation/Format.hpp"
#if defined(__XTENSA__)
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#endif

namespace gbx::system_image
{

namespace fnd = gbx::foundation;
namespace net = gbx::api::networking;

namespace net_detail
{

void FormatIpv4(net::Ipv4Address ip, fnd::BufferWriter& w) noexcept
{
    const auto b = ip.octets();
    w.write_u64(b[0]).write(".").write_u64(b[1]).write(".").write_u64(b[2]).write(".").write_u64(
        b[3]);
}

#if !defined(__XTENSA__)
std::uint64_t HostNowMs() noexcept
{
    struct timespec ts
    {
    };
    (void)::clock_gettime(CLOCK_MONOTONIC, &ts);
    return (static_cast<std::uint64_t>(ts.tv_sec) * 1000ULL) +
           (static_cast<std::uint64_t>(ts.tv_nsec) / 1000000ULL);
}

bool HostResolveIpv4(std::string_view host, net::Ipv4Address& outIp) noexcept
{
    std::array<char, 128U> cHost{};
    if (host.empty() || host.size() >= cHost.size())
    {
        return false;
    }
    std::memcpy(cHost.data(), host.data(), host.size());
    struct addrinfo hints
    {
    };
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = nullptr;
    if (::getaddrinfo(cHost.data(), nullptr, &hints, &res) != 0 || res == nullptr)
    {
        return false;
    }
    const auto* sin = reinterpret_cast<const struct sockaddr_in*>(res->ai_addr);
    const std::uint32_t addr = ntohl(sin->sin_addr.s_addr);
    outIp = net::Ipv4Address{static_cast<std::uint8_t>((addr >> 24U) & 0xFFU),
                             static_cast<std::uint8_t>((addr >> 16U) & 0xFFU),
                             static_cast<std::uint8_t>((addr >> 8U) & 0xFFU),
                             static_cast<std::uint8_t>(addr & 0xFFU)};
    ::freeaddrinfo(res);
    return true;
}

int HostConnectNonBlocking(net::Ipv4Address ip, std::uint16_t port, int timeoutMs) noexcept
{
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
    {
        return -1;
    }
    const int flags = ::fcntl(fd, F_GETFL, 0);
    (void)::fcntl(fd, F_SETFL, (flags >= 0 ? flags : 0) | O_NONBLOCK);
    struct sockaddr_in sin
    {
    };
    sin.sin_family = AF_INET;
    sin.sin_port = htons(port);
    const auto b = ip.octets();
    const std::uint32_t hostOrder =
        (static_cast<std::uint32_t>(b[0]) << 24U) | (static_cast<std::uint32_t>(b[1]) << 16U) |
        (static_cast<std::uint32_t>(b[2]) << 8U) | static_cast<std::uint32_t>(b[3]);
    sin.sin_addr.s_addr = htonl(hostOrder);
    if (::connect(fd, reinterpret_cast<const struct sockaddr*>(&sin), sizeof(sin)) == 0)
    {
        return fd;
    }
    if (errno != EINPROGRESS)
    {
        (void)::close(fd);
        return -1;
    }
    struct pollfd pfd
    {
        fd, POLLOUT, 0
    };
    int err = 0;
    socklen_t elen = sizeof(err);
    if (::poll(&pfd, 1, timeoutMs) <= 0 ||
        ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &elen) != 0 || err != 0)
    {
        (void)::close(fd);
        return -1;
    }
    return fd;
}
#endif

} // namespace net_detail

TDeckNetToolClient::TDeckNetToolClient(TDeckBridgeSyncPump& bridgeSync,
                                       TDeckLiveServices& services) noexcept
    : m_bridgeSync(bridgeSync)
    , m_services(services)
{
}

void TDeckNetToolClient::AttachWifiLink(TDeckWifiLinkPump* wifiLink) noexcept
{
    m_wifiLink = wifiLink;
    if (m_wifiLink != nullptr)
    {
        m_wifiLink->SetInboundIpObserver(&TDeckNetToolClient::OnInboundIpPacket, this);
    }
}

void TDeckNetToolClient::OnInboundIpPacket(void* ctx, const net::Ipv4Header& hdr,
                                           std::span<const std::uint8_t> l4Payload,
                                           std::uint64_t nowMs) noexcept
{
    if (ctx != nullptr)
    {
        static_cast<TDeckNetToolClient*>(ctx)->HandleInboundPacket(hdr, l4Payload, nowMs);
    }
}

void TDeckNetToolClient::HandleInboundPacket(const net::Ipv4Header& hdr,
                                             std::span<const std::uint8_t> l4Payload,
                                             std::uint64_t nowMs) noexcept
{
    if (m_waitIcmp && hdr.protocol == net::IpProtocol::Icmp)
    {
        const auto echo = net::BareMetalNetif::DecodeIcmpEcho(l4Payload);
        if (echo.has_value() && echo->type == net::IcmpEchoPacket::kTypeEchoReply &&
            echo->identifier == m_waitIcmpId && echo->sequence == m_waitIcmpSeq)
        {
            m_gotIcmpReply = true;
            m_icmpReplyTtl = hdr.ttl;
        }
        return;
    }
    if (m_waitDns && hdr.protocol == net::IpProtocol::Udp)
    {
        const auto udp = net::BareMetalNetif::DecodeUdp(hdr.srcIp, hdr.dstIp, l4Payload);
        if (udp.has_value() && udp->srcPort == 53U)
        {
            const auto ip =
                m_dnsCache.IngestResponsePacket(udp->payload, m_waitDnsQueryId, nowMs / 1000ULL);
            if (ip.has_value())
            {
                m_dnsReplyIp = ip.value();
                m_gotDnsReply = true;
            }
        }
        return;
    }
    HandleHttpInboundPacket(hdr, l4Payload, nowMs);
}

fnd::Expected<std::size_t> TDeckNetToolClient::CopyText(std::string_view text,
                                                        std::span<char> out) noexcept
{
    if (out.empty())
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
    }
    const std::size_t n = (text.size() < (out.size() - 1U)) ? text.size() : (out.size() - 1U);
    std::memcpy(out.data(), text.data(), n);
    out[n] = '\0';
    return n;
}

bool TDeckNetToolClient::ResolveHostIpv4(std::string_view host, net::Ipv4Address& outIp) noexcept
{
    if (TDeckBridgeSyncPump::ParseIpv4(host, outIp))
    {
        return true;
    }
#if defined(__XTENSA__)
    const auto nowSec = bootloader::esp32s3::HardwareBringup::Instance().MonotonicMs() / 1000ULL;
    if (m_dnsCache.Lookup(host, nowSec, outIp))
    {
        return true;
    }
    if (m_wifiLink == nullptr || !m_wifiLink->IsDhcpBound())
    {
        return false;
    }
    std::array<std::uint8_t, net::DnsWireCodec::kMaxPacketBytes> qBuf{};
    std::uint16_t qid = 0U;
    const auto qLen = m_dnsCache.BuildQueryPacket(host, qBuf, qid);
    if (!qLen.has_value())
    {
        return false;
    }
    std::array<std::uint8_t, net::UdpDatagram::kHeaderBytes + net::DnsWireCodec::kMaxPacketBytes>
        udpBuf{};
    const auto& cfg = m_bridgeSync.Netif().Config();
    const net::Ipv4Address dnsSrv =
        cfg.dnsServer.is_unspecified() ? net::Ipv4Address{1U, 1U, 1U, 1U} : cfg.dnsServer;
    const auto uLen = net::BareMetalNetif::EncodeUdp(
        cfg.localIp, dnsSrv, net::UdpDatagram{49530U, 53U, {qBuf.data(), qLen.value()}}, udpBuf);
    if (!uLen.has_value())
    {
        return false;
    }
    m_waitDns = true;
    m_gotDnsReply = false;
    m_waitDnsQueryId = qid;
    const auto startMs = bootloader::esp32s3::HardwareBringup::Instance().MonotonicMs();
    (void)m_wifiLink->SendRawIpv4(net::IpProtocol::Udp, dnsSrv, {udpBuf.data(), uLen.value()},
                                  startMs);
    while (!m_gotDnsReply)
    {
        const auto nowMs = bootloader::esp32s3::HardwareBringup::Instance().MonotonicMs();
        if ((nowMs - startMs) >= 1200ULL)
        {
            break;
        }
        bootloader::esp32s3::HardwareBringup::Instance().FeedWatchdog();
        m_wifiLink->Tick(nowMs, nowMs / 1000ULL, false);
        bootloader::esp32s3::HardwareBringup::Instance().DelayUs(2000U);
    }
    m_waitDns = false;
    outIp = m_dnsReplyIp;
    return m_gotDnsReply;
#else
    return net_detail::HostResolveIpv4(host, outIp);
#endif
}

fnd::Expected<std::size_t> TDeckNetToolClient::ResolveDns(std::string_view host,
                                                          std::span<char> out) noexcept
{
    net::Ipv4Address ip{};
    if (!ResolveHostIpv4(host, ip))
    {
        return CopyText("dns: unresolved\n", out);
    }
    fnd::BufferWriter w{out};
    w.write(host).write(" -> ");
    net_detail::FormatIpv4(ip, w);
    w.write("\n");
    return w.size();
}

fnd::Expected<std::size_t> TDeckNetToolClient::Ping(std::string_view host,
                                                    std::span<char> out) noexcept
{
    net::Ipv4Address ip{};
    if (!ResolveHostIpv4(host, ip))
    {
        return CopyText("ping: unresolved host\n", out);
    }
    std::array<std::uint8_t, 32U> echoWire{};
    const std::array<std::uint8_t, 8U> payload{{'G', 'B', 'X', '6', 'P', 'I', 'N', 'G'}};
    const net::IcmpEchoPacket pkt{net::IcmpEchoPacket::kTypeEchoRequest, 0U, m_waitIcmpId,
                                  m_icmpSeq++, payload};
    const auto enc = net::BareMetalNetif::EncodeIcmpEcho(pkt, echoWire);
    if (!enc.has_value())
    {
        return enc.error();
    }
#if defined(__XTENSA__)
    return ExecuteBareMetalPing(ip, pkt.sequence, {echoWire.data(), enc.value()}, out);
#else
    const auto t0 = net_detail::HostNowMs();
    const int fd = net_detail::HostConnectNonBlocking(ip, 80U, 500);
    const auto rttMs = net_detail::HostNowMs() - t0;
    if (fd >= 0)
    {
        (void)::close(fd);
    }
    fnd::BufferWriter w{out};
    w.write("PING ");
    net_detail::FormatIpv4(ip, w);
    w.write(fd >= 0 ? ": rtt=" : ": unreachable (").write_u64(rttMs).write("ms\n");
    return w.size();
#endif
}

bool TDeckNetToolClient::ParseHttpUrl(std::string_view url, std::string_view& outHost,
                                      std::uint16_t& outPort, std::string_view& outPath) noexcept
{
    if (url.starts_with("http://"))
    {
        url.remove_prefix(7U);
    }
    const std::size_t slash = url.find('/');
    const std::string_view auth = (slash == std::string_view::npos) ? url : url.substr(0U, slash);
    outPath = (slash == std::string_view::npos) ? std::string_view{"/"} : url.substr(slash);
    outPort = 80U;
    if (const std::size_t colon = auth.rfind(':'); colon != std::string_view::npos)
    {
        outHost = auth.substr(0U, colon);
        std::uint32_t port = 0U;
        for (const char c : auth.substr(colon + 1U))
        {
            if (c < '0' || c > '9')
            {
                return false;
            }
            port = (port * 10U) + static_cast<std::uint32_t>(c - '0');
        }
        if (port == 0U || port > 65535U)
        {
            return false;
        }
        outPort = static_cast<std::uint16_t>(port);
    }
    else
    {
        outHost = auth;
    }
    return !outHost.empty();
}

} // namespace gbx::system_image
