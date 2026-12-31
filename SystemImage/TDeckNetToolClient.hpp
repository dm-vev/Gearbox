/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckNetToolClient.hpp
 *
 * Real network diagnostic client backing `NetShellPort` (`ping`, `dns`, `http`,
 * `wifi`) over bare-metal ICMP/DNS/TCP (`TDeckWifiLinkPump`) on ESP32-S3 and
 * non-blocking POSIX sockets on Host. Zero heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "TDeckBridgeSyncPump.hpp"
#include "TDeckWifiLinkPump.hpp"
#include "gbx/Api/Networking/BareMetalDhcpDns.hpp"
#include "gbx/Api/Networking/BareMetalNetif.hpp"
#include "gbx/Api/Networking/BareMetalTcpEngine.hpp"
#include "gbx/Api/Networking/HttpWireCodec.hpp"
#include "gbx/Foundation/Expected.hpp"

namespace gbx::system_image
{

/// @brief Real `ping`, `dns`, `http`, and `wifi` backend for `Shell`'s `NetShellPort`.
class TDeckNetToolClient
{
public:
    explicit TDeckNetToolClient(TDeckBridgeSyncPump& bridgeSync,
                                TDeckLiveServices& services) noexcept;

    void AttachWifiLink(TDeckWifiLinkPump* wifiLink) noexcept;

    [[nodiscard]] foundation::Expected<std::size_t> Ping(std::string_view host,
                                                         std::span<char> out) noexcept;
    [[nodiscard]] foundation::Expected<std::size_t> ResolveDns(std::string_view host,
                                                               std::span<char> out) noexcept;
    [[nodiscard]] foundation::Expected<std::size_t> HttpGet(std::string_view url,
                                                            std::span<char> out) noexcept;
    [[nodiscard]] foundation::Expected<std::size_t>
    WifiCommand(std::string_view sub, std::string_view arg, std::span<char> out) noexcept;

    [[nodiscard]] api::networking::BareMetalDnsCache& DnsCache() noexcept { return m_dnsCache; }

    static void OnInboundIpPacket(void* ctx, const api::networking::Ipv4Header& hdr,
                                  std::span<const std::uint8_t> l4Payload,
                                  std::uint64_t nowMs) noexcept;

private:
    [[nodiscard]] bool ResolveHostIpv4(std::string_view host,
                                       api::networking::Ipv4Address& outIp) noexcept;
    [[nodiscard]] foundation::Expected<std::size_t> CopyText(std::string_view text,
                                                             std::span<char> out) noexcept;
    void HandleInboundPacket(const api::networking::Ipv4Header& hdr,
                             std::span<const std::uint8_t> l4Payload, std::uint64_t nowMs) noexcept;
    void HandleHttpInboundPacket(const api::networking::Ipv4Header& hdr,
                                 std::span<const std::uint8_t> l4Payload,
                                 std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Expected<std::size_t>
    ExecuteBareMetalPing(api::networking::Ipv4Address ip, std::uint16_t seq,
                         std::span<const std::uint8_t> echoWire, std::span<char> out) noexcept;
    [[nodiscard]] bool ParseHttpUrl(std::string_view url, std::string_view& outHost,
                                    std::uint16_t& outPort, std::string_view& outPath) noexcept;

    TDeckBridgeSyncPump& m_bridgeSync;
    TDeckLiveServices& m_services;
    TDeckWifiLinkPump* m_wifiLink{nullptr};
    api::networking::BareMetalDnsCache m_dnsCache{};
    std::uint16_t m_icmpSeq{1U};

    // Active synchronous diagnostic waiter state (zero heap, single-caller).
    bool m_waitIcmp{false};
    bool m_gotIcmpReply{false};
    std::uint8_t m_icmpReplyTtl{0U};
    std::uint16_t m_waitIcmpId{0x4742U};
    std::uint16_t m_waitIcmpSeq{0U};

    bool m_waitDns{false};
    bool m_gotDnsReply{false};
    std::uint16_t m_waitDnsQueryId{0U};
    api::networking::Ipv4Address m_dnsReplyIp{};

    bool m_waitHttp{false};
    bool m_gotHttpDone{false};
    api::networking::Ipv4Address m_httpPeerIp{};
    std::uint16_t m_httpPeerPort{80U};
    api::networking::BareMetalTcpConnection* m_activeTcp{nullptr};
    std::array<std::uint8_t, 2048U> m_httpBuf{};
    std::size_t m_httpLen{0U};
};

} // namespace gbx::system_image
