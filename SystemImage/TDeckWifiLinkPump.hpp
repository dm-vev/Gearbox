/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckWifiLinkPump.hpp
 *
 * Connects the bare-metal ESP32-S3 Wi-Fi STA radio bridge
 * (`Esp32S3WifiBlobBridge`) to `TDeckBridgeSyncPump` (`198.244.165.114:8443`)
 * via real Ethernet II framing, RFC 2131 DHCPv4 lease acquisition, ARP gateway
 * resolution, and bidirectional IPv4/TCP forwarding.
 *
 * Invariants:
 *   - Zero dynamic allocation; all Ethernet/IP/UDP/TCP scratch buffers live inline.
 *   - Reads SSID/password from runtime `ConfigureWifi()` or the selected persistent Wi-Fi profile.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "TDeckBridgeSyncPump.hpp"
#include "gbx/Api/Networking/BareMetalDhcpDns.hpp"
#include "gbx/Api/Networking/BareMetalNetif.hpp"
#include "gbx/Api/Networking/BareMetalTcpEngine.hpp"
#include "gbx/Environment/NetworkManager/WifiNetworkController.hpp"
#include "gbx/Environment/SettingsBrokerService/PersistentSettingsRepository.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiBlobOsiV9.hpp"

namespace gbx::system_image
{

class NetShellPort;
enum class WifiLinkPhase : std::uint8_t
{
    Idle = 0U,
    Associating = 1U,
    DhcpDiscover = 2U,
    DhcpRequest = 3U,
    ResolvingGateway = 4U,
    Ready = 5U,
};

/// @brief Bare-metal Wi-Fi STA + DHCPv4 + ARP + Ethernet II L2 bridge pump.
class TDeckWifiLinkPump
{
public:
    static constexpr std::size_t kMaxFrameBytes = 1536U;
    static constexpr std::uint64_t kDhcpRetryMs = 2500ULL;
    static constexpr std::uint64_t kArpRetryMs = 1500ULL;
    static constexpr std::size_t kMaxDrainPerTick = 8U;

    TDeckWifiLinkPump(hardware::realizations::Esp32S3WifiBlobBridge& radio,
                      TDeckBridgeSyncPump& bridgeSync) noexcept;
    ~TDeckWifiLinkPump() noexcept = default;
    TDeckWifiLinkPump(const TDeckWifiLinkPump&) = delete;
    TDeckWifiLinkPump& operator=(const TDeckWifiLinkPump&) = delete;

    [[nodiscard]] environment::network_manager::WifiScanProvider ScanProvider() noexcept
    {
        return {this,
                [](void* ctx) noexcept -> foundation::Status
                {
                    auto& self = *static_cast<TDeckWifiLinkPump*>(ctx);
                    if (self.m_phase != WifiLinkPhase::Idle && self.m_phase != WifiLinkPhase::Ready)
                    {
                        return foundation::StatusCode::Busy;
                    }
                    return self.m_radio.Scan().Start(self.m_radio.IsStaConnected());
                },
                [](void* ctx) noexcept
                { return static_cast<TDeckWifiLinkPump*>(ctx)->m_radio.Scan().Count(); },
                [](void* ctx, api::networking::WifiScanEntry& out) noexcept
                {
                    hardware::realizations::WifiApRecord record{};
                    auto& scan = static_cast<TDeckWifiLinkPump*>(ctx)->m_radio.Scan();
                    const auto st = scan.Read(record);
                    return st.is_ok() ? DecodeAccessPoint(record, out) : st;
                },
                [](void* ctx) noexcept
                { static_cast<TDeckWifiLinkPump*>(ctx)->m_radio.Scan().Finish(); }};
    }

    [[nodiscard]] static foundation::Status
    DecodeAccessPoint(const hardware::realizations::WifiApRecord& record,
                      api::networking::WifiScanEntry& out) noexcept
    {
        using Mode = api::networking::WifiSecurityMode;
        out = {};
        switch (record.authMode)
        {
        case 0U:
            out.security_mode = Mode::Open;
            break;
        case 3U:
        case 4U:
        case 7U:
            out.security_mode = Mode::Wpa2Psk;
            break;
        case 5U:
            out.security_mode = Mode::Wpa2Enterprise;
            break;
        case 6U:
            out.security_mode = Mode::Wpa3Sae;
            break;
        default:
            return foundation::StatusCode::NotSupported;
        }
        std::size_t len{};
        while (len < out.kMaxSsidBytes && record.ssid[len])
        {
            ++len;
        }
        (void)out.ssid.assign({record.ssid.data(), len});
        out.hidden_ssid = len == 0;
        out.bssid.octets = record.bssid;
        out.channel = record.channel;
        out.rssi_dbm = record.rssi < 0 ? record.rssi : 0;
        return foundation::Status::ok();
    }

    /// @brief Configures Wi-Fi STA credentials at runtime (zero hardcoded secrets).
    [[nodiscard]] foundation::Status ConfigureWifi(std::string_view ssid,
                                                   std::string_view passphrase) noexcept
    {
        if (ssid.empty() || ssid.size() > 32U || passphrase.size() > 64U ||
            (!passphrase.empty() && passphrase.size() < 8U))
        {
            return foundation::StatusCode::InvalidArgument;
        }
        foundation::StaticString<32U> name{};
        foundation::StaticString<64U> key{};
        if (!name.assign(ssid) || !key.assign(passphrase))
        {
            return foundation::StatusCode::InvalidArgument;
        }
        m_ssid = name;
        m_passphrase = key;
        return foundation::Status::ok();
    }

    /// @brief Resolve the selected SSID exclusively through its persistent profile.
    [[nodiscard]] bool LoadFromSettings(
        const environment::settings_broker_service::PersistentSettingsRepository& repo) noexcept
    {
        using namespace environment::settings_broker_service;
        const auto ssid = repo.Store().Get(SettingsScope::System, "wifi.ssid");
        if (!ssid.has_value() || ssid->empty())
        {
            if (!m_ssid.empty())
            {
                Stop();
                m_ssid.clear();
                m_passphrase.clear();
            }
            return false;
        }
        const auto* profile = repo.FindWifiProfile(*ssid);
        if (!profile || (profile->security == WifiSecurityMode::Open) != profile->secret.empty())
        {
            return false;
        }
        if (*ssid == m_ssid.view() && profile->secret.view() == m_passphrase.view())
        {
            return true;
        }
        if (!ConfigureWifi(*ssid, profile->secret.view()).is_ok())
        {
            return false;
        }
        if (m_phase != WifiLinkPhase::Idle)
        {
            Stop();
        }
        m_nextStartMs = 0U;
        return true;
    }

    void StartIfDue(std::uint64_t nowMs) noexcept
    {
        if (m_enabled && !m_radio.Scan().Active() && m_phase == WifiLinkPhase::Idle &&
            !m_ssid.empty() &&
            nowMs >= m_nextStartMs)
        {
            m_nextStartMs = nowMs + kDhcpRetryMs;
            (void)Start(nowMs);
        }
    }

    [[nodiscard]] foundation::Status Start(std::uint64_t nowMs) noexcept;

    /// @brief Disconnects STA and resets DHCP/ARP/link state cleanly.
    [[nodiscard]] std::string_view Ssid() const noexcept { return m_ssid.view(); }
    [[nodiscard]] foundation::Status SetEnabled(bool enabled, std::uint64_t now) noexcept
    {
        m_enabled = enabled;
        if (!enabled)
        {
            Stop();
            return foundation::Status::ok();
        }
        return m_phase == WifiLinkPhase::Idle ? Start(now) : foundation::Status::ok();
    }
    void AttachShell(NetShellPort* port) noexcept { m_shell = port; }
    void Stop() noexcept
    {
        NotifyDisconnect();
        static_cast<void>(m_radio.DisconnectSta());
        m_bridgeSync.AttachLinkTxCallback(nullptr, nullptr);
        m_bridgeSync.UpdateWifiLink(false, 0, api::networking::Ipv4Address{},
                                    api::networking::Ipv4Address{});
        m_dhcp.Reset(m_dhcp.TransactionId() + 1U);
        m_hasGatewayMac = false;
        m_gatewayMac = {};
        m_phase = WifiLinkPhase::Idle;
    }

    /// @brief Attaches `TDeckBridgeSyncPump`'s TCP FSM so SYN-ACK advances to Established.
    void AttachTcpConnection(api::networking::BareMetalTcpConnection* tcp) noexcept
    {
        m_attachedTcp = tcp;
    }

    /// @brief Advances STA state, DHCPv4 lease negotiation, ARP resolution, and L2 RX/TX pump.
    void Tick(std::uint64_t nowMs, std::uint64_t utcEpochSeconds, bool clockSynced) noexcept;

    [[nodiscard]] foundation::Status SendIp(api::networking::Ipv4Address destination,
                                            api::networking::IpProtocol protocol,
                                            std::span<const std::uint8_t> bytes,
                                            std::uint64_t nowMs) noexcept
    {
        if (!IsDhcpBound())
            return foundation::StatusCode::DeviceOffline;
        auto& netif = m_bridgeSync.Netif();
        const auto next = netif.ResolveNextHop(destination);
        api::networking::MacAddress mac{};
        if (!netif.LookupArpEntry(next, nowMs, mac))
        {
            auto st = SendArpRequest(next, nowMs);
            return st.is_ok() ? foundation::Status{foundation::StatusCode::WouldBlock} : st;
        }
        return WrapTransmitIp(netif.Config().localIp, destination, protocol, bytes, mac, nowMs);
    }
    [[nodiscard]] WifiLinkPhase Phase() const noexcept { return m_phase; }
    [[nodiscard]] bool IsDhcpBound() const noexcept
    {
        return m_dhcp.State() == api::networking::DhcpState::Bound;
    }
    [[nodiscard]] bool HasGatewayMac() const noexcept { return m_hasGatewayMac; }
    [[nodiscard]] const api::networking::DhcpLease& Lease() const noexcept
    {
        return m_dhcp.Lease();
    }
    [[nodiscard]] api::networking::MacAddress GatewayMac() const noexcept { return m_gatewayMac; }
    [[nodiscard]] std::uint32_t RxFramesProcessed() const noexcept { return m_rxFrames; }
    [[nodiscard]] std::uint32_t TxFramesSent() const noexcept { return m_txFrames; }
    [[nodiscard]] std::uint32_t ArpRequestsSent() const noexcept { return m_arpRequests; }
    [[nodiscard]] std::uint32_t TcpSegmentsForwarded() const noexcept { return m_tcpForwarded; }

private:
    [[nodiscard]] static foundation::Status
    OnBridgeLinkTx(void* ctx, std::span<const std::uint8_t> tcpOrIpBytes) noexcept
    {
        auto* self = static_cast<TDeckWifiLinkPump*>(ctx);
        return (self != nullptr) ? self->HandleOutboundTcp(tcpOrIpBytes, self->m_lastNowMs)
                                 : foundation::Status{foundation::StatusCode::InvalidState};
    }

    [[nodiscard]] foundation::Status SendDhcpFrame(bool isRequest, std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status SendArpRequest(api::networking::Ipv4Address targetIp,
                                                    std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status SendTcpAck(api::networking::Ipv4Address dstIp,
                                                std::uint16_t srcPort, std::uint16_t dstPort,
                                                std::uint32_t seqNum, std::uint32_t ackNum,
                                                std::uint64_t nowMs) noexcept
    {
        const auto& cfg = m_bridgeSync.Netif().Config();
        api::networking::TcpSegment ack{srcPort, dstPort, seqNum, ackNum,
                                        api::networking::TcpFlags::kAck};
        std::array<std::uint8_t, api::networking::TcpSegment::kMinHeaderBytes> seg{};
        const auto n =
            api::networking::BareMetalTcpConnection::EncodeSegment(cfg.localIp, dstIp, ack, seg);
        return n.has_value() ? HandleOutboundTcp({seg.data(), n.value()}, nowMs) : n.error();
    }
    [[nodiscard]] foundation::Status
    WrapTransmitIp(api::networking::Ipv4Address srcIp, api::networking::Ipv4Address dstIp,
                   api::networking::IpProtocol proto, std::span<const std::uint8_t> l4Bytes,
                   const api::networking::MacAddress& dstMac, std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status HandleOutboundTcp(std::span<const std::uint8_t> tcpBytes,
                                                       std::uint64_t nowMs) noexcept
    {
        return SendIp(m_bridgeSync.ServerIp(), api::networking::IpProtocol::Tcp, tcpBytes, nowMs);
    }

    void DrainInboundFrames(std::uint64_t nowMs, std::uint64_t utcEpochSeconds,
                            bool clockSynced) noexcept;
    void HandleInboundArp(std::span<const std::uint8_t> arpBytes, std::uint64_t nowMs) noexcept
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
            m_phase = WifiLinkPhase::Ready;
            m_bridgeSync.UpdateWifiLink(true, m_radio.RssiDbm(), m_dhcp.Lease().offeredIp,
                                        m_dhcp.Lease().routerIp);
        }
    }
    void HandleInboundIpv4(std::span<const std::uint8_t> ipBytes, std::uint64_t nowMs,
                           std::uint64_t utcEpochSeconds, bool clockSynced) noexcept;
    void HandleInboundDhcp(std::span<const std::uint8_t> udpPayload, std::uint64_t nowMs) noexcept;
    void HandleInboundTcp(const api::networking::Ipv4Header& ipHdr,
                          std::span<const std::uint8_t> tcpBytes, std::uint64_t nowMs,
                          std::uint64_t utcEpochSeconds, bool clockSynced) noexcept;

    void NotifyDisconnect() noexcept;
    NetShellPort* m_shell{};
    bool m_enabled{true};
    hardware::realizations::Esp32S3WifiBlobBridge& m_radio;
    TDeckBridgeSyncPump& m_bridgeSync;
    api::networking::BareMetalTcpConnection* m_attachedTcp{nullptr};
    api::networking::BareMetalDhcpClient m_dhcp{};
    foundation::StaticString<32U> m_ssid{};
    foundation::StaticString<64U> m_passphrase{};
    api::networking::MacAddress m_gatewayMac{};
    std::array<std::uint8_t, kMaxFrameBytes> m_rxFrame{};
    std::array<std::uint8_t, kMaxFrameBytes> m_txFrame{};
    std::array<std::uint8_t, kMaxFrameBytes> m_ipScratch{};
    std::array<std::uint8_t, 512U> m_dhcpScratch{};
    std::uint64_t m_nextStartMs{0U};
    std::uint64_t m_lastRetryMs{0ULL};
    std::uint64_t m_lastNowMs{0ULL};
    std::uint16_t m_ipId{1U};
    std::uint32_t m_rxFrames{0U};
    std::uint32_t m_txFrames{0U};
    std::uint32_t m_arpRequests{0U};
    std::uint32_t m_tcpForwarded{0U};
    std::uint64_t m_nextRssiMs{};
    WifiLinkPhase m_phase{WifiLinkPhase::Idle};
    bool m_hasGatewayMac{false};
};

} // namespace gbx::system_image