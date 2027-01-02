// Layer: System Image. A bounded plain HTTP GET probe. Only expose the response status line.
#include "TDeckShellNetwork.hpp"
#include "TDeckWifiLinkPump.hpp"
namespace gbx::system_image
{
namespace net = api::networking;
namespace fnd = foundation;
using Code = fnd::StatusCode;

fnd::Status NetShellPort::ParseUrl(std::string_view url) noexcept
{
    if (url.starts_with("https://"))
        return Code::NotSupported;
    if (!url.starts_with("http://"))
        return Code::InvalidArgument;
    url.remove_prefix(7U);
    for (const char c : url)
        if (c <= ' ' || c > 126 || c == '#')
            return Code::InvalidArgument;
    const auto sep = url.find_first_of("/?");
    auto authority = url.substr(0, sep);
    if (authority.empty() || !m_authority.assign(authority))
        return Code::InvalidArgument;
    m_path.clear();
    if (sep == url.npos || url[sep] == '?')
        (void)m_path.assign("/");
    if (sep != url.npos && !m_path.append(url.substr(sep)))
        return Code::BufferTooSmall;
    m_httpPort = 80U;
    if (const auto colon = authority.find(':'); colon != authority.npos)
    {
        std::uint32_t port = 0;
        for (char c : authority.substr(colon + 1U))
        {
            if (c < '0' || c > '9')
                return Code::InvalidArgument;
            port = port * 10U + static_cast<unsigned>(c - '0');
            if (port > 65535U)
                return Code::InvalidArgument;
        }
        if (!port)
            return Code::InvalidArgument;
        m_httpPort = static_cast<std::uint16_t>(port);
        authority = authority.substr(0, colon);
    }
    if (authority.ends_with('.'))
        authority.remove_suffix(1U);
    return m_host.assign(authority) ? Code::Ok : Code::InvalidArgument;
}

void NetShellPort::CloseHttp(std::uint64_t now) noexcept
{
    if (m_phase != Phase::Handshake && m_phase != Phase::Response)
        return;
    std::array<std::uint8_t, 64> fin{};
    const auto n = m_tcp.InitiateClose(now, fin);
    if (n)
        (void)m_link->SendIp(m_remote, net::IpProtocol::Tcp, {fin.data(), *n}, now);
}

void NetShellPort::ReceiveHttp(Bytes data, std::uint64_t now) noexcept
{
    std::array<std::uint8_t, 320> wire{};
    const auto reply = m_tcp.HandleSegment(m_remote, m_local, data, now, wire);
    if (!reply)
        return Finish(reply.error());
    if (m_tcp.State() == net::TcpState::Closed)
        return Finish(Code::ConnectionReset);
    if (*reply)
    {
        auto st = m_link->SendIp(m_remote, net::IpProtocol::Tcp, {wire.data(), *reply}, now);
        if (!st.is_ok())
            return Finish(st);
    }
    if (m_phase == Phase::Handshake && m_tcp.State() == net::TcpState::Established)
    {
        std::array<char, 256> request{};
        fnd::BufferWriter w{request};
        w.write("GET ")
            .write(m_path.view())
            .write(" HTTP/1.0\r\nHost: ")
            .write(m_authority.view())
            .write("\r\nConnection: close\r\n\r\n");
        if (w.truncated())
            return Finish(Code::BufferTooSmall);
        const auto n = m_tcp.BuildDataSegment(
            {reinterpret_cast<const std::uint8_t*>(request.data()), w.size()}, now, wire);
        if (!n)
            return Finish(n.error());
        auto st = m_link->SendIp(m_remote, net::IpProtocol::Tcp, {wire.data(), *n}, now);
        if (!st.is_ok())
            return Finish(st);
        m_phase = Phase::Response;
    }
    if (m_phase == Phase::Response)
        ReadHttp(now);
}

void NetShellPort::ReadHttp(std::uint64_t now) noexcept
{
    std::array<std::uint8_t, 128> chunk{};
    while (const auto n = m_tcp.ReadAvailable(chunk))
    {
        for (std::size_t i = 0; i < n; ++i)
        {
            const char c = static_cast<char>(chunk[i]);
            if (c == '\n')
            {
                CloseHttp(now);
                const std::string_view line{m_result.data(), m_length};
                if (line.size() < 13 ||
                    (!line.starts_with("HTTP/1.1 ") && !line.starts_with("HTTP/1.0 ")) ||
                    line[9] < '1' || line[9] > '5' || line[10] < '0' || line[10] > '9' ||
                    line[11] < '0' || line[11] > '9' || (line[12] != ' ' && line[12] != '\r') ||
                    line.back() != '\r')
                    return Finish(Code::ProtocolError);
                m_result[m_length - 1] = '\n';
                return Finish(Code::Ok);
            }
            if (m_length >= m_result.size() - 1U || (c < ' ' && c != '\r') ||
                (m_length && m_result[m_length - 1] == '\r'))
            {
                CloseHttp(now);
                return Finish(Code::ProtocolError);
            }
            m_result[m_length++] = c;
        }
    }
    if (m_tcp.State() == net::TcpState::CloseWait)
    {
        CloseHttp(now);
        Finish(Code::ProtocolError);
    }
}
} // namespace gbx::system_image
