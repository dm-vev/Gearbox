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
 *   - Reads SSID/password from runtime `ConfigureWifi()` or `SettingsStore`.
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
#include "gbx/Environment/SettingsBrokerService/SettingsStore.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiBlobOsiV9.hpp"

namespace gbx::system_image
{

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

    /// @brief Configures Wi-Fi STA credentials at runtime (zero hardcoded secrets).
    [[nodiscard]] foundation::Status ConfigureWifi(std::string_view ssid,
                                                   std::string_view passphrase) noexcept
    {
        if (ssid.empty() || ssid.size() > 32U || passphrase.size() > 64U ||
            (!passphrase.empty() && passphrase.size() < 8U))
        {
            return foundation::StatusCode::InvalidArgument;
        }
        return (m_ssid.assign(ssid) && m_passphrase.assign(passphrase))
                   ? foundation::Status::ok()
                   : foundation::Status{foundation::StatusCode::BufferTooSmall};
    }

    /// @brief Loads `wifi.ssid` and `wifi.password` keys from `SettingsStore`.
    [[nodiscard]] bool
    LoadFromSettings(const environment::settings_broker_service::SettingsStore& store) noexcept
    {
        using environment::settings_broker_service::SettingsScope;
        const auto ssid = store.Get(SettingsScope::System, "wifi.ssid");
        if (!ssid.has_value() || ssid.value().empty())
        {
            return false;
        }
        const auto pw = store.Get(SettingsScope::System, "wifi.password");
        return ConfigureWifi(ssid.value(), pw.has_value() ? pw.value() : std::string_view{})
            .is_ok();
    }

    /// @brief Initiates Wi-Fi STA association and attaches L2 TX callback to `TDeckBridgeSyncPump`.
    [[nodiscard]] foundation::Status Start(std::uint64_t nowMs) noexcept;

    /// @brief Disconnects STA and resets DHCP/ARP/link state cleanly.
    void Stop() noexcept
    {
        static_cast<void>(m_radio.DisconnectSta());
        m_bridgeSync.AttachLinkTxCallback(nullptr, nullptr);
        m_bridgeSync.UpdateWifiLink(false, 0, api::networking::Ipv4Address{},
                                    api::networking::Ipv4Address{});
        m_dhcp.Reset(m_dhcp.TransactionId() + 1U);
        m_hasGatewayMac = false;
        m_gatewayMac = {};
        m_tlsFlightLen = 0U;
        m_phase = WifiLinkPhase::Idle;
    }

    /// @brief Attaches `TDeckBridgeSyncPump`'s TCP FSM so SYN-ACK advances to Established.
    void AttachTcpConnection(api::networking::BareMetalTcpConnection* tcp) noexcept
    {
        m_attachedTcp = tcp;
    }

    using InboundIpFn = void (*)(void* ctx, const api::networking::Ipv4Header& hdr,
                                 std::span<const std::uint8_t> l4Payload,
                                 std::uint64_t nowMs) noexcept;
    void SetInboundIpObserver(InboundIpFn fn, void* ctx) noexcept
    {
        m_ipObserverFn = fn;
        m_ipObserverCtx = ctx;
    }
    [[nodiscard]] foundation::Status SendRawIpv4(api::networking::IpProtocol proto,
                                                 api::networking::Ipv4Address dstIp,
                                                 std::span<const std::uint8_t> l4Payload,
                                                 std::uint64_t nowMs) noexcept
    {
        if (!IsDhcpBound())
            return foundation::StatusCode::InvalidState;
        const auto nextHop = m_bridgeSync.Netif().ResolveNextHop(dstIp);
        api::networking::MacAddress dstMac{};
        if (!m_bridgeSync.Netif().LookupArpEntry(nextHop, nowMs, dstMac))
        {
            static_cast<void>(SendArpRequest(nextHop, nowMs));
            if (m_hasGatewayMac && nextHop == m_dhcp.Lease().routerIp)
            {
                dstMac = m_gatewayMac;
            }
            else
            {
                return foundation::StatusCode::WouldBlock;
            }
        }
        return WrapTransmitIp(m_bridgeSync.Netif().Config().localIp, dstIp, proto, l4Payload,
                              dstMac, nowMs);
    }
    /// @brief Advances STA state, DHCPv4 lease negotiation, ARP resolution, and L2 RX/TX pump.
    void Tick(std::uint64_t nowMs, std::uint64_t utcEpochSeconds, bool clockSynced) noexcept;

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
    [[nodiscard]] hardware::realizations::Esp32S3WifiBlobBridge& Radio() noexcept
    {
        return m_radio;
    }

private:
    [[nodiscard]] static bool HasCompleteTlsServerFlight(std::span<const std::uint8_t> buf) noexcept
    {
        std::size_t off = 0U;
        bool seenHandshake = false;
        bool seenAppData = false;
        while (off < buf.size())
        {
            if ((buf.size() - off) < 5U)
            {
                return false;
            }
            const std::uint8_t type = buf[off];
            const std::size_t payload =
                (static_cast<std::size_t>(buf[off + 3U]) << 8U) | buf[off + 4U];
            if (payload > (buf.size() - off - 5U))
            {
                return false;
            }
            if (type == 0x16U)
            {
                seenHandshake = true;
            }
            else if (type == 0x17U)
            {
                seenAppData = true;
            }
            off += 5U + payload;
        }
        return (off == buf.size()) && seenHandshake && seenAppData;
    }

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
        if (!IsDhcpBound())
        {
            return foundation::StatusCode::InvalidState;
        }
        const auto nextHop = m_bridgeSync.Netif().ResolveNextHop(m_bridgeSync.ServerIp());
        api::networking::MacAddress dstMac{};
        if (!m_bridgeSync.Netif().LookupArpEntry(nextHop, nowMs, dstMac))
        {
            static_cast<void>(SendArpRequest(nextHop, nowMs));
            if (m_hasGatewayMac && nextHop == m_dhcp.Lease().routerIp)
            {
                dstMac = m_gatewayMac;
            }
            else
            {
                return foundation::StatusCode::WouldBlock;
            }
        }
        return WrapTransmitIp(m_bridgeSync.Netif().Config().localIp, m_bridgeSync.ServerIp(),
                              api::networking::IpProtocol::Tcp, tcpBytes, dstMac, nowMs);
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
            if (!m_bridgeSync.IsWifiConnected())
            {
                m_bridgeSync.UpdateWifiLink(true, m_radio.RssiDbm(), m_dhcp.Lease().offeredIp,
                                            m_dhcp.Lease().routerIp);
            }
        }
    }
    void HandleInboundIpv4(std::span<const std::uint8_t> ipBytes, std::uint64_t nowMs,
                           std::uint64_t utcEpochSeconds, bool clockSynced) noexcept;
    void HandleInboundDhcp(std::span<const std::uint8_t> udpPayload, std::uint64_t nowMs) noexcept;
    void HandleInboundTcp(const api::networking::Ipv4Header& ipHdr,
                          std::span<const std::uint8_t> tcpBytes, std::uint64_t nowMs,
                          std::uint64_t utcEpochSeconds, bool clockSynced) noexcept;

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
    std::array<std::uint8_t, 4096U> m_tlsFlightBuf{};
    std::size_t m_tlsFlightLen{0U};
    std::uint64_t m_lastRetryMs{0ULL};
    std::uint64_t m_lastNowMs{0ULL};
    std::uint16_t m_ipId{1U};
    std::uint32_t m_rxFrames{0U};
    std::uint32_t m_txFrames{0U};
    std::uint32_t m_arpRequests{0U};
    std::uint32_t m_tcpForwarded{0U};
    WifiLinkPhase m_phase{WifiLinkPhase::Idle};
    bool m_hasGatewayMac{false};
    InboundIpFn m_ipObserverFn{nullptr};
    void* m_ipObserverCtx{nullptr};
};

} // namespace gbx::system_image