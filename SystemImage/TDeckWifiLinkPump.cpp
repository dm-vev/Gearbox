/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckWifiLinkPump.cpp
 *
 * Implements the zero-heap Wi-Fi STA -> DHCPv4 -> ARP -> Ethernet II L2 bridge
 * feeding `TDeckBridgeSyncPump` (`198.244.165.114:8443`).
 */

#include "TDeckWifiLinkPump.hpp"
#include "TDeckShellNetwork.hpp"

#include <cstring>

namespace gbx::system_image
{
namespace
{

namespace fnd = gbx::foundation;
namespace net = gbx::api::networking;

constexpr net::MacAddress kBroadcastMac{0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU};
constexpr net::Ipv4Address kZeroIp{0U, 0U, 0U, 0U};
constexpr net::Ipv4Address kBroadcastIp{255U, 255U, 255U, 255U};

[[nodiscard]] net::MacAddress ToMac(const std::array<std::uint8_t, 6>& bytes) noexcept
{
    return net::MacAddress{bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5]};
}

} // namespace

TDeckWifiLinkPump::TDeckWifiLinkPump(hardware::realizations::Esp32S3WifiBlobBridge& radio,
                                     TDeckBridgeSyncPump& bridgeSync) noexcept
    : m_radio(radio)
    , m_bridgeSync(bridgeSync)
    , m_attachedTcp(&bridgeSync.Tcp())
    , m_dhcp(ToMac(radio.StaMac()), 0x47425836U)
{
}

fnd::Status TDeckWifiLinkPump::Start(std::uint64_t nowMs) noexcept
{
    if (m_ssid.empty())
    {
        return fnd::StatusCode::InvalidState;
    }
    const auto st = m_radio.StartSta(m_ssid.view(), m_passphrase.view());
    if (!st.is_ok())
    {
        return st;
    }
    net::NetifConfig cfg = m_bridgeSync.Netif().Config();
    cfg.localMac = ToMac(m_radio.StaMac());
    m_bridgeSync.Netif().Configure(cfg);
    m_dhcp = net::BareMetalDhcpClient{cfg.localMac, static_cast<std::uint32_t>(nowMs ^ 0x474258U)};
    m_hasGatewayMac = false;
    m_gatewayMac = {};
    m_nextRssiMs = 0;
    m_lastRetryMs = 0ULL;
    m_lastNowMs = nowMs;
    m_nextStartMs = nowMs + 10000ULL;
    m_bridgeSync.AttachLinkTxCallback(&TDeckWifiLinkPump::OnBridgeLinkTx, this);
    m_phase = m_radio.IsStaConnected() ? WifiLinkPhase::DhcpDiscover : WifiLinkPhase::Associating;
    return fnd::Status::ok();
}

void TDeckWifiLinkPump::AttachTcpConnection(api::networking::BareMetalTcpConnection* tcp) noexcept
{
    m_attachedTcp = tcp;
}
fnd::Status TDeckWifiLinkPump::HandleOutboundTcp(std::span<const std::uint8_t> tcpBytes,
                                                 std::uint64_t nowMs) noexcept
{
    return SendIp(m_bridgeSync.ServerIp(), api::networking::IpProtocol::Tcp, tcpBytes, nowMs);
}
void TDeckWifiLinkPump::NotifyDisconnect() noexcept
{
    if (m_shell)
        m_shell->LinkLost();
}
void TDeckWifiLinkPump::Tick(std::uint64_t nowMs, std::uint64_t utcEpochSeconds,
                             bool clockSynced) noexcept
{
    m_lastNowMs = nowMs;
    if (m_phase == WifiLinkPhase::Idle)
    {
        return;
    }
    if (!m_radio.IsStaConnected())
    {
        if (m_phase != WifiLinkPhase::Associating || nowMs >= m_nextStartMs)
        {
            Stop();
            m_nextStartMs = nowMs + kDhcpRetryMs;
        }
        return;
    }
    if (m_phase == WifiLinkPhase::Associating)
    {
        net::NetifConfig cfg = m_bridgeSync.Netif().Config();
        cfg.localMac = ToMac(m_radio.StaMac());
        m_bridgeSync.Netif().Configure(cfg);
        m_phase = WifiLinkPhase::DhcpDiscover;
        m_lastRetryMs = 0ULL;
    }
    if (nowMs >= m_nextRssiMs)
    {
        m_nextRssiMs = nowMs + 2000U;
        m_radio.RefreshRssi();
        if (m_phase == WifiLinkPhase::Ready)
        {
            m_bridgeSync.UpdateWifiLink(true, m_radio.RssiDbm(), m_dhcp.Lease().offeredIp,
                                        m_dhcp.Lease().routerIp);
        }
    }
    DrainInboundFrames(nowMs, utcEpochSeconds, clockSynced);
    if ((m_phase == WifiLinkPhase::DhcpDiscover || m_phase == WifiLinkPhase::DhcpRequest) &&
        (m_lastRetryMs == 0ULL || (nowMs - m_lastRetryMs) >= kDhcpRetryMs))
    {
        m_lastRetryMs = nowMs;
        (void)SendDhcpFrame(m_phase == WifiLinkPhase::DhcpRequest, nowMs);
    }
    else if (m_phase == WifiLinkPhase::ResolvingGateway &&
             (m_lastRetryMs == 0ULL || (nowMs - m_lastRetryMs) >= kArpRetryMs))
    {
        m_lastRetryMs = nowMs;
        (void)SendArpRequest(m_dhcp.Lease().routerIp, nowMs);
    }
}
fnd::Status TDeckWifiLinkPump::SendDhcpFrame(bool isRequest, std::uint64_t nowMs) noexcept
{
    const auto dhcpLen =
        isRequest ? m_dhcp.BuildRequest(m_dhcpScratch) : m_dhcp.BuildDiscover(m_dhcpScratch);
    if (!dhcpLen.has_value())
    {
        return dhcpLen.error();
    }
    net::UdpDatagram udp{};
    udp.srcPort = net::BareMetalDhcpClient::kClientPort;
    udp.dstPort = net::BareMetalDhcpClient::kServerPort;
    udp.payload = std::span<const std::uint8_t>{m_dhcpScratch.data(), dhcpLen.value()};
    const auto udpLen = net::BareMetalNetif::EncodeUdp(kZeroIp, kBroadcastIp, udp,
                                                       std::span<std::uint8_t>{m_ipScratch});
    if (!udpLen.has_value())
    {
        return udpLen.error();
    }
    return WrapTransmitIp(kZeroIp, kBroadcastIp, net::IpProtocol::Udp,
                          std::span<const std::uint8_t>{m_ipScratch.data(), udpLen.value()},
                          kBroadcastMac, nowMs);
}

fnd::Status TDeckWifiLinkPump::SendArpRequest(net::Ipv4Address targetIp,
                                              std::uint64_t /*nowMs*/) noexcept
{
    const net::NetifConfig& cfg = m_bridgeSync.Netif().Config();
    net::ArpPacket req{};
    req.operation = net::ArpPacket::kOpRequest;
    req.senderMac = cfg.localMac;
    req.senderIp = cfg.localIp;
    req.targetIp = targetIp;
    std::array<std::uint8_t, net::ArpPacket::kWireBytes> wire{};
    const auto arpLen = net::BareMetalNetif::EncodeArp(req, wire);
    if (!arpLen.has_value())
    {
        return arpLen.error();
    }
    const auto ethLen = net::BareMetalNetif::EncodeEthernetFrame(
        kBroadcastMac, cfg.localMac, net::EtherType::Arp,
        std::span<const std::uint8_t>{wire.data(), arpLen.value()}, m_txFrame);
    if (!ethLen.has_value())
    {
        return ethLen.error();
    }
    const auto st = m_radio.TransmitFrame(std::span<const std::uint8_t>{m_txFrame.data(), *ethLen});
    if (st.is_ok())
    {
        ++m_txFrames;
        ++m_arpRequests;
    }
    return st;
}

fnd::Status TDeckWifiLinkPump::WrapTransmitIp(net::Ipv4Address srcIp, net::Ipv4Address dstIp,
                                              net::IpProtocol proto,
                                              std::span<const std::uint8_t> l4Bytes,
                                              const net::MacAddress& dstMac,
                                              std::uint64_t /*nowMs*/) noexcept
{
    net::Ipv4Header hdr{};
    hdr.identification = m_ipId++;
    hdr.protocol = proto;
    hdr.srcIp = srcIp;
    hdr.dstIp = dstIp;
    constexpr std::size_t kEthOff = net::BareMetalNetif::kEthernetHeaderBytes;
    const auto ipLen = net::BareMetalNetif::EncodeIpv4Packet(
        hdr, l4Bytes,
        std::span<std::uint8_t>{m_txFrame.data() + kEthOff, m_txFrame.size() - kEthOff});
    if (!ipLen.has_value())
    {
        return ipLen.error();
    }
    const net::MacAddress srcMac = m_bridgeSync.Netif().Config().localMac;
    std::memcpy(m_txFrame.data(), dstMac.octets.data(), 6U);
    std::memcpy(m_txFrame.data() + 6U, srcMac.octets.data(), 6U);
    m_txFrame[12] = 0x08U;
    m_txFrame[13] = 0x00U;
    const auto st = m_radio.TransmitFrame(
        std::span<const std::uint8_t>{m_txFrame.data(), kEthOff + ipLen.value()});
    if (st.is_ok())
    {
        ++m_txFrames;
    }
    return st;
}

void TDeckWifiLinkPump::DrainInboundFrames(std::uint64_t nowMs, std::uint64_t utcEpochSeconds,
                                           bool clockSynced) noexcept
{
    for (std::size_t i = 0U; i < kMaxDrainPerTick; ++i)
    {
        const std::size_t len = m_radio.PopRxFrame(m_rxFrame);
        if (len == 0U)
        {
            break;
        }
        ++m_rxFrames;
        net::MacAddress dstMac{};
        net::MacAddress srcMac{};
        net::EtherType ethType = net::EtherType::Ipv4;
        const auto payload = net::BareMetalNetif::DecodeEthernetFrame(
            std::span<const std::uint8_t>{m_rxFrame.data(), len}, dstMac, srcMac, ethType);
        if (!payload.has_value())
        {
            continue;
        }
        if (ethType == net::EtherType::Arp)
        {
            HandleInboundArp(payload.value(), nowMs);
        }
        else if (ethType == net::EtherType::Ipv4)
        {
            HandleInboundIpv4(payload.value(), nowMs, utcEpochSeconds, clockSynced);
        }
    }
}

void TDeckWifiLinkPump::HandleInboundIpv4(std::span<const std::uint8_t> ipBytes,
                                          std::uint64_t nowMs, std::uint64_t utcEpochSeconds,
                                          bool clockSynced) noexcept
{
    net::Ipv4Header ipHdr{};
    const auto l4 = net::BareMetalNetif::DecodeIpv4Packet(ipBytes, ipHdr);
    if (!l4.has_value())
    {
        return;
    }
    if (m_shell && m_shell->Receive(ipHdr, *l4, nowMs))
        return;
    if (ipHdr.protocol == net::IpProtocol::Udp)
    {
        const auto udp = net::BareMetalNetif::DecodeUdp(ipHdr.srcIp, ipHdr.dstIp, l4.value());
        if (udp.has_value() && udp->srcPort == net::BareMetalDhcpClient::kServerPort &&
            udp->dstPort == net::BareMetalDhcpClient::kClientPort)
        {
            HandleInboundDhcp(udp->payload, nowMs);
        }
    }
    else if (ipHdr.protocol == net::IpProtocol::Tcp && ipHdr.srcIp == m_bridgeSync.ServerIp())
    {
        HandleInboundTcp(ipHdr, l4.value(), nowMs, utcEpochSeconds, clockSynced);
    }
}

void TDeckWifiLinkPump::HandleInboundDhcp(std::span<const std::uint8_t> udpPayload,
                                          std::uint64_t nowMs) noexcept
{
    const auto st = m_dhcp.HandleServerPacket(udpPayload, nowMs);
    if (!st.is_ok())
    {
        return;
    }
    if (m_dhcp.State() == net::DhcpState::Selecting && !m_dhcp.Lease().offeredIp.is_unspecified())
    {
        m_phase = WifiLinkPhase::DhcpRequest;
        m_lastRetryMs = 0ULL;
    }
    else if (m_dhcp.State() == net::DhcpState::Bound)
    {
        const net::DhcpLease& lease = m_dhcp.Lease();
        net::NetifConfig cfg = m_bridgeSync.Netif().Config();
        cfg.localIp = lease.offeredIp;
        cfg.netmask = lease.subnetMask;
        cfg.gateway = lease.routerIp;
        cfg.dnsServer = lease.dnsServerIp;
        m_bridgeSync.Netif().Configure(cfg);
        m_phase = m_bridgeSync.Netif().LookupArpEntry(lease.routerIp, nowMs, m_gatewayMac)
                      ? WifiLinkPhase::Ready
                      : WifiLinkPhase::ResolvingGateway;
        m_hasGatewayMac = (m_phase == WifiLinkPhase::Ready);
        if (m_hasGatewayMac)
        {
            m_bridgeSync.UpdateWifiLink(true, m_radio.RssiDbm(), lease.offeredIp, lease.routerIp);
        }
        m_lastRetryMs = 0ULL;
    }
}

void TDeckWifiLinkPump::HandleInboundTcp(const net::Ipv4Header& ipHdr,
                                         std::span<const std::uint8_t> tcpBytes,
                                         std::uint64_t nowMs, std::uint64_t utcEpochSeconds,
                                         bool clockSynced) noexcept
{
    const auto seg = net::BareMetalTcpConnection::DecodeSegment(ipHdr.srcIp, ipHdr.dstIp, tcpBytes);
    if (!seg.has_value() || seg->srcPort != m_bridgeSync.ServerPort())
    {
        return;
    }
    ++m_tcpForwarded;
    if (m_attachedTcp != nullptr)
    {
        std::array<std::uint8_t, net::TcpSegment::kMinHeaderBytes + 64U> reply{};
        const auto rLen =
            m_attachedTcp->HandleSegment(ipHdr.srcIp, ipHdr.dstIp, tcpBytes, nowMs, reply);
        if (rLen.has_value() && rLen.value() > 0U)
        {
            static_cast<void>(HandleOutboundTcp({reply.data(), rLen.value()}, nowMs));
        }
    }
    else if ((seg->flags & net::TcpFlags::kSyn) != 0U || !seg->payload.empty())
    {
        const std::uint32_t inc = ((seg->flags & net::TcpFlags::kSyn) != 0U ? 1U : 0U) +
                                  static_cast<std::uint32_t>(seg->payload.size());
        static_cast<void>(SendTcpAck(ipHdr.srcIp, seg->dstPort, seg->srcPort, seg->ackNum,
                                     seg->seqNum + inc, nowMs));
    }
    if (m_attachedTcp == &m_bridgeSync.Tcp())
    {
        m_bridgeSync.DrainTcp(nowMs, utcEpochSeconds, clockSynced);
    }
}

} // namespace gbx::system_image
