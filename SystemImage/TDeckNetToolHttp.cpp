/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckNetToolHttp.cpp
 *
 * HTTP/1.1 GET client and bare-metal ICMP/TCP response handlers backing
 * `TDeckNetToolClient`. Uses `HttpWireCodec` (RFC 9112) on both ESP32-S3 and
 * Host POSIX sockets. Zero heap allocation.
 */

#include "TDeckNetToolClient.hpp"

#include <cstring>

#include "gbx/Foundation/Format.hpp"
#if defined(__XTENSA__)
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#else
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace gbx::system_image
{

namespace fnd = gbx::foundation;
namespace net = gbx::api::networking;

namespace net_detail
{
void FormatIpv4(net::Ipv4Address ip, fnd::BufferWriter& w) noexcept;
#if !defined(__XTENSA__)
std::uint64_t HostNowMs() noexcept;
int HostConnectNonBlocking(net::Ipv4Address ip, std::uint16_t port, int timeoutMs) noexcept;
#endif
} // namespace net_detail

void TDeckNetToolClient::HandleHttpInboundPacket(const net::Ipv4Header& hdr,
                                                 std::span<const std::uint8_t> l4Payload,
                                                 std::uint64_t nowMs) noexcept
{
    if (!m_waitHttp || m_activeTcp == nullptr || hdr.protocol != net::IpProtocol::Tcp ||
        hdr.srcIp != m_httpPeerIp)
    {
        return;
    }
    const auto seg = net::BareMetalTcpConnection::DecodeSegment(hdr.srcIp, hdr.dstIp, l4Payload);
    if (!seg.has_value() || seg->srcPort != m_httpPeerPort)
    {
        return;
    }
    std::array<std::uint8_t, net::TcpSegment::kMinHeaderBytes + 64U> reply{};
    const auto rLen = m_activeTcp->HandleSegment(hdr.srcIp, hdr.dstIp, l4Payload, nowMs, reply);
    if (rLen.has_value() && rLen.value() > 0U && m_wifiLink != nullptr)
    {
        (void)m_wifiLink->SendRawIpv4(net::IpProtocol::Tcp, m_httpPeerIp,
                                      {reply.data(), rLen.value()}, nowMs);
    }
    const std::size_t avail = m_httpBuf.size() - m_httpLen;
    const std::size_t take = (seg->payload.size() < avail) ? seg->payload.size() : avail;
    if (take > 0U)
    {
        std::memcpy(m_httpBuf.data() + m_httpLen, seg->payload.data(), take);
        m_httpLen += take;
    }
    if ((seg->flags & (net::TcpFlags::kFin | net::TcpFlags::kRst)) != 0U ||
        m_httpLen == m_httpBuf.size())
    {
        m_gotHttpDone = true;
    }
}

fnd::Expected<std::size_t>
TDeckNetToolClient::ExecuteBareMetalPing(net::Ipv4Address ip, std::uint16_t seq,
                                         std::span<const std::uint8_t> echoWire,
                                         std::span<char> out) noexcept
{
#if defined(__XTENSA__)
    if (m_wifiLink == nullptr || !m_wifiLink->IsDhcpBound())
    {
        return CopyText("ping: wifi offline\n", out);
    }
    m_waitIcmp = true;
    m_gotIcmpReply = false;
    m_waitIcmpSeq = seq;
    const auto startMs = bootloader::esp32s3::HardwareBringup::Instance().MonotonicMs();
    if (!m_wifiLink->SendRawIpv4(net::IpProtocol::Icmp, ip, echoWire, startMs).is_ok())
    {
        m_waitIcmp = false;
        return CopyText("ping: tx failed\n", out);
    }
    std::uint64_t rttMs = 0ULL;
    while (!m_gotIcmpReply)
    {
        const auto nowMs = bootloader::esp32s3::HardwareBringup::Instance().MonotonicMs();
        if ((nowMs - startMs) >= 800ULL)
        {
            break;
        }
        bootloader::esp32s3::HardwareBringup::Instance().FeedWatchdog();
        m_wifiLink->Tick(nowMs, nowMs / 1000ULL, false);
        rttMs = nowMs - startMs;
        bootloader::esp32s3::HardwareBringup::Instance().DelayUs(2000U);
    }
    m_waitIcmp = false;
    fnd::BufferWriter w{out};
    w.write("PING ");
    net_detail::FormatIpv4(ip, w);
    if (m_gotIcmpReply)
    {
        w.write(": seq=")
            .write_u64(seq)
            .write(" ttl=")
            .write_u64(m_icmpReplyTtl)
            .write(" time=")
            .write_u64(rttMs)
            .write("ms\n");
    }
    else
    {
        w.write(": timeout\n");
    }
    return w.size();
#else
    (void)ip;
    (void)seq;
    (void)echoWire;
    return CopyText("ping: unsupported\n", out);
#endif
}

namespace
{
#if !defined(__XTENSA__)
std::size_t ReadHttpResponseHost(net::Ipv4Address ip, std::uint16_t port,
                                 std::span<const std::uint8_t> req,
                                 std::span<std::uint8_t> rxBuf) noexcept
{
    const int fd = net_detail::HostConnectNonBlocking(ip, port, 1000);
    if (fd < 0)
    {
        return 0U;
    }
    (void)::send(fd, req.data(), req.size(), MSG_NOSIGNAL);
    std::size_t rxLen = 0U;
    const auto t0 = net_detail::HostNowMs();
    while (rxLen < rxBuf.size() && (net_detail::HostNowMs() - t0) < 1200ULL)
    {
        struct pollfd pfd
        {
            fd, POLLIN, 0
        };
        if (::poll(&pfd, 1, 100) <= 0)
        {
            break;
        }
        const ssize_t n = ::recv(fd, rxBuf.data() + rxLen, rxBuf.size() - rxLen, 0);
        if (n <= 0)
        {
            break;
        }
        rxLen += static_cast<std::size_t>(n);
    }
    (void)::close(fd);
    return rxLen;
}
#endif

fnd::Expected<std::size_t> FormatHttpSummary(std::span<const std::uint8_t> raw,
                                             std::span<char> out) noexcept
{
    if (out.empty())
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
    }
    if (raw.empty())
    {
        constexpr std::string_view kEmpty = "http: empty response\n";
        std::memcpy(out.data(), kEmpty.data(), kEmpty.size());
        out[kEmpty.size()] = '\0';
        return kEmpty.size();
    }
    const auto resp = net::HttpWireCodec::DecodeResponse(raw);
    fnd::BufferWriter w{out};
    if (!resp.has_value())
    {
        const std::size_t n = (raw.size() < out.size() - 1U) ? raw.size() : (out.size() - 1U);
        std::memcpy(out.data(), raw.data(), n);
        out[n] = '\0';
        return n;
    }
    w.write("HTTP ").write_u64(resp->statusCode).write(" ").write(resp->reasonPhrase).write("\n");
    const std::size_t bodyTake = (resp->body.size() < 128U) ? resp->body.size() : 128U;
    w.write(std::string_view{reinterpret_cast<const char*>(resp->body.data()), bodyTake});
    return w.size();
}
} // namespace

fnd::Expected<std::size_t> TDeckNetToolClient::HttpGet(std::string_view url,
                                                       std::span<char> out) noexcept
{
    std::string_view host{};
    std::string_view path{"/"};
    std::uint16_t port = 80U;
    net::Ipv4Address ip{};
    if (!ParseHttpUrl(url, host, port, path) || !ResolveHostIpv4(host, ip))
    {
        return CopyText("http: bad url or unresolved host\n", out);
    }
    const std::array<net::HttpWireHeader, 2U> hdrs{{{"Host", host}, {"Connection", "close"}}};
    std::array<std::uint8_t, 512U> reqBuf{};
    const auto reqLen = net::HttpWireCodec::EncodeRequest("GET", path, hdrs, {}, reqBuf);
    if (!reqLen.has_value())
    {
        return reqLen.error();
    }
    std::size_t rxLen = 0U;
#if defined(__XTENSA__)
    if (m_wifiLink == nullptr || !m_wifiLink->IsDhcpBound())
    {
        return CopyText("http: wifi offline\n", out);
    }
    net::BareMetalTcpConnection tcp{};
    std::array<std::uint8_t, 256U> seg{};
    const auto startMs = bootloader::esp32s3::HardwareBringup::Instance().MonotonicMs();
    const auto synLen = tcp.InitiateConnect(m_bridgeSync.Netif().Config().localIp, 49600U, ip, port,
                                            static_cast<std::uint32_t>(startMs), startMs, seg);
    if (!synLen.has_value())
    {
        return synLen.error();
    }
    m_waitHttp = true;
    m_gotHttpDone = false;
    m_httpPeerIp = ip;
    m_httpPeerPort = port;
    m_httpLen = 0U;
    m_activeTcp = &tcp;
    (void)m_wifiLink->SendRawIpv4(net::IpProtocol::Tcp, ip, {seg.data(), synLen.value()}, startMs);
    bool reqSent = false;
    while (!m_gotHttpDone)
    {
        const auto nowMs = bootloader::esp32s3::HardwareBringup::Instance().MonotonicMs();
        if ((nowMs - startMs) >= 1500ULL)
        {
            break;
        }
        bootloader::esp32s3::HardwareBringup::Instance().FeedWatchdog();
        m_wifiLink->Tick(nowMs, nowMs / 1000ULL, false);
        if (!reqSent && tcp.State() == net::TcpState::Established)
        {
            std::array<std::uint8_t, 640U> dataSeg{};
            const auto dLen = tcp.BuildDataSegment({reqBuf.data(), reqLen.value()}, nowMs, dataSeg);
            if (dLen.has_value())
            {
                (void)m_wifiLink->SendRawIpv4(net::IpProtocol::Tcp, ip,
                                              {dataSeg.data(), dLen.value()}, nowMs);
                reqSent = true;
            }
        }
        bootloader::esp32s3::HardwareBringup::Instance().DelayUs(2000U);
    }
    m_waitHttp = false;
    m_activeTcp = nullptr;
    rxLen = m_httpLen;
#else
    rxLen = ReadHttpResponseHost(ip, port, {reqBuf.data(), reqLen.value()}, m_httpBuf);
#endif
    return FormatHttpSummary({m_httpBuf.data(), rxLen}, out);
}

fnd::Expected<std::size_t> TDeckNetToolClient::WifiCommand(std::string_view sub,
                                                           std::string_view arg,
                                                           std::span<char> out) noexcept
{
    if (sub == "disconnect" && m_wifiLink != nullptr)
    {
        m_wifiLink->Stop();
        return CopyText("wifi: disconnected\n", out);
    }
    if (sub == "connect" && m_wifiLink != nullptr && !arg.empty())
    {
        const std::size_t sp = arg.find(' ');
        const std::string_view ssid = (sp == std::string_view::npos) ? arg : arg.substr(0U, sp);
        const std::string_view pw =
            (sp == std::string_view::npos) ? std::string_view{} : arg.substr(sp + 1U);
        if (!m_wifiLink->ConfigureWifi(ssid, pw).is_ok())
            return CopyText("wifi: invalid credentials\n", out);
        return CopyText(
            m_wifiLink->Start(0ULL).is_ok() ? "wifi: connecting\n" : "wifi: start failed\n", out);
    }
    if (sub == "scan")
    {
        auto* radio = m_services.WifiBlobBridge();
        if (radio == nullptr)
            return CopyText("wifi: radio unavailable\n", out);
        std::array<hardware::realizations::WifiScanApRecord, 8U> recs{};
        std::size_t found = 0U;
        if (!radio->ScanNearbyNetworks(recs, found).is_ok())
            return CopyText("wifi: scan failed\n", out);
        fnd::BufferWriter w{out};
        for (std::size_t i = 0U; i < found; ++i)
        {
            const std::int32_t rssi = recs[i].rssiDbm;
            w.write(std::string_view{recs[i].ssid.data(), recs[i].ssidLength}).write(" (");
            if (rssi < 0)
                w.write("-").write_u64(static_cast<std::uint64_t>(-rssi));
            else
                w.write_u64(static_cast<std::uint64_t>(rssi));
            w.write(" dBm)\n");
        }
        return w.size();
    }
    const auto& cfg = m_bridgeSync.Netif().Config();
    fnd::BufferWriter w{out};
    w.write(m_bridgeSync.IsWifiConnected() ? "wifi: connected ip=" : "wifi: idle ip=");
    net_detail::FormatIpv4(cfg.localIp, w);
    w.write(" gw=");
    net_detail::FormatIpv4(cfg.gateway, w);
    return w.write("\n").size();
}

} // namespace gbx::system_image
