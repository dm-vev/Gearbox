// Gearbox6 OS — bounded DHCP acquisition, renewal and gateway discovery.
#include "TDeckWifiLinkPump.hpp"
namespace gbx::system_image
{
namespace net = api::networking;
namespace fnd = foundation;
constexpr net::MacAddress kBroadcastMac{255, 255, 255, 255, 255, 255};
constexpr net::Ipv4Address kZeroIp{};
constexpr net::Ipv4Address kBroadcastIp{255, 255, 255, 255};

void TDeckWifiLinkPump::RestartDhcp() noexcept
{
    NotifyDisconnect();
    m_bridgeSync.UpdateWifiLink(false, 0, {}, {});
    net::NetifConfig cfg{};
    const auto mac = m_radio.StaMac();
    cfg.localMac.octets = mac;
    m_bridgeSync.Netif().Configure(cfg);
    m_dhcp.Reset(m_dhcp.TransactionId() + 1);
    m_phase = WifiLinkPhase::DhcpDiscover;
    m_attempts = 0;
    m_lastRetryMs = m_renewAt = 0;
    m_hasGatewayMac = false;
    m_gatewayMac = {};
}

void TDeckWifiLinkPump::AdvanceLease(std::uint64_t nowMs) noexcept
{
    const auto& lease = m_dhcp.Lease();
    if (IsDhcpBound() && lease.leaseSeconds != UINT32_MAX)
    {
        const auto duration = (lease.leaseSeconds ? lease.leaseSeconds : 3600U) * 1000ULL;
        const auto age = nowMs >= lease.acquiredAtMs ? nowMs - lease.acquiredAtMs : 0;
        if (age >= duration)
            RestartDhcp();
        else if (age >= duration / 2 && nowMs >= m_renewAt)
        {
            m_renewAt = nowMs + kDhcpRetryMs;
            (void)SendDhcpFrame(true, nowMs);
        }
    }
    if (m_phase == WifiLinkPhase::Ready)
    {
        if (m_bridgeSync.Netif().LookupArpEntry(lease.routerIp, nowMs, m_gatewayMac))
            return;
        m_phase = WifiLinkPhase::ResolvingGateway;
        m_hasGatewayMac = false;
        m_lastRetryMs = 0;
    }
    const bool arp = m_phase == WifiLinkPhase::ResolvingGateway;
    if (m_lastRetryMs && nowMs - m_lastRetryMs < (arp ? kArpRetryMs : kDhcpRetryMs))
        return;
    if (m_attempts >= 4)
        RestartDhcp();
    ++m_attempts;
    m_lastRetryMs = nowMs;
    if (m_phase == WifiLinkPhase::ResolvingGateway)
        (void)SendArpRequest(lease.routerIp, nowMs);
    else
        (void)SendDhcpFrame(m_phase == WifiLinkPhase::DhcpRequest, nowMs);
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
    const auto src = IsDhcpBound() ? m_dhcp.Lease().offeredIp : kZeroIp;
    const auto udpLen = net::BareMetalNetif::EncodeUdp(src, kBroadcastIp, udp,
                                                       std::span<std::uint8_t>{m_ipScratch});
    if (!udpLen.has_value())
    {
        return udpLen.error();
    }
    return WrapTransmitIp(src, kBroadcastIp, net::IpProtocol::Udp,
                          std::span<const std::uint8_t>{m_ipScratch.data(), udpLen.value()},
                          kBroadcastMac, nowMs);
}

void TDeckWifiLinkPump::HandleInboundDhcp(std::span<const std::uint8_t> udpPayload,
                                          std::uint64_t nowMs) noexcept
{
    const auto st = m_dhcp.HandleServerPacket(udpPayload, nowMs);
    if (!st.is_ok())
    {
        return;
    }
    if (m_dhcp.State() == net::DhcpState::Init)
    {
        RestartDhcp();
        return;
    }
    m_attempts = 0;
    if (m_dhcp.State() == net::DhcpState::Selecting && !m_dhcp.Lease().offeredIp.is_unspecified())
    {
        m_phase = WifiLinkPhase::DhcpRequest;
        m_lastRetryMs = 0ULL;
    }
    else if (m_dhcp.State() == net::DhcpState::Bound)
    {
        const net::DhcpLease& lease = m_dhcp.Lease();
        net::NetifConfig cfg = m_bridgeSync.Netif().Config();
        if (lease.routerIp.is_unspecified())
        {
            RestartDhcp();
            return;
        }
        if (cfg.localIp != lease.offeredIp || cfg.gateway != lease.routerIp ||
            cfg.netmask != lease.subnetMask)
        {
            NotifyDisconnect();
            m_bridgeSync.UpdateWifiLink(false, 0, {}, {});
        }
        m_renewAt = 0;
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

void TDeckWifiLinkPump::HandleInboundArp(std::span<const std::uint8_t> arpBytes,
                                         std::uint64_t nowMs) noexcept
{
    const auto replyLen = m_bridgeSync.Netif().HandleArpFrame(arpBytes, nowMs, m_txFrame);
    if (replyLen.has_value() && replyLen.value() > 0U &&
        m_radio.TransmitFrame(std::span<const std::uint8_t>{m_txFrame.data(), replyLen.value()})
            .is_ok())
    {
        ++m_txFrames;
    }
    if (IsDhcpBound() &&
        m_bridgeSync.Netif().LookupArpEntry(m_dhcp.Lease().routerIp, nowMs, m_gatewayMac))
    {
        m_hasGatewayMac = true;
        m_attempts = 0;
        m_phase = WifiLinkPhase::Ready;
        m_bridgeSync.UpdateWifiLink(true, m_radio.RssiDbm(), m_dhcp.Lease().offeredIp,
                                    m_dhcp.Lease().routerIp);
    }
}
} // namespace gbx::system_image
