/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — API Kit (World1)
 * Module: GbxApiNetworking
 * File:   BareMetalDhcpDns.hpp
 *
 * RFC 2131 DHCPv4 client state machine and fixed-capacity TTL DNS resolver cache.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Networking/DnsWireCodec.hpp"
#include "gbx/Api/Networking/Ipv4Address.hpp"
#include "gbx/Api/Networking/NetworkInterface.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::networking
{

enum class DhcpState : std::uint8_t
{
    Init = 0U,
    Selecting = 1U,
    Requesting = 2U,
    Bound = 3U,
    Renewing = 4U,
};

struct DhcpLease
{
    Ipv4Address offeredIp{};
    Ipv4Address subnetMask{};
    Ipv4Address routerIp{};
    Ipv4Address dnsServerIp{};
    Ipv4Address serverId{};
    std::uint32_t leaseSeconds{0U};
    std::uint64_t acquiredAtMs{0ULL};
};

// RFC 2131 zero-heap bare-metal DHCPv4 client state machine (Discover/Offer/Request/Ack).
class BareMetalDhcpClient
{
public:
    static constexpr std::uint16_t kClientPort = 68U;
    static constexpr std::uint16_t kServerPort = 67U;
    static constexpr std::size_t kMinBootpBytes = 240U;
    static constexpr std::uint8_t kMsgDiscover = 1U;
    static constexpr std::uint8_t kMsgOffer = 2U;
    static constexpr std::uint8_t kMsgRequest = 3U;
    static constexpr std::uint8_t kMsgAck = 5U;
    static constexpr std::uint8_t kMsgNak = 6U;

    explicit BareMetalDhcpClient(const MacAddress& clientMac = {},
                                 std::uint32_t xid = 0x47425801U) noexcept;

    [[nodiscard]] DhcpState State() const noexcept { return m_state; }
    [[nodiscard]] const DhcpLease& Lease() const noexcept { return m_lease; }
    [[nodiscard]] std::uint32_t TransactionId() const noexcept { return m_xid; }

    [[nodiscard]] foundation::Expected<std::size_t>
    BuildDiscover(std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] foundation::Expected<std::size_t>
    BuildRequest(std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] foundation::Status HandleServerPacket(std::span<const std::uint8_t> udpPayload,
                                                        std::uint64_t nowMs) noexcept;

    void Reset(std::uint32_t nextXid) noexcept;

private:
    [[nodiscard]] foundation::Expected<std::size_t>
    WriteCommonHeader(std::uint8_t dhcpMsgType, bool includeRequestOpts,
                      std::span<std::uint8_t> dst) const noexcept;

    MacAddress m_mac{};
    std::uint32_t m_xid{0x47425801U};
    DhcpState m_state{DhcpState::Init};
    DhcpLease m_lease{};
};

// Bounded 8-entry DNS resolver cache pairing DnsWireCodec with TTL aging.
class BareMetalDnsCache
{
public:
    static constexpr std::size_t kCapacity = 8U;

    BareMetalDnsCache() noexcept = default;

    [[nodiscard]] foundation::Expected<std::size_t>
    BuildQueryPacket(std::string_view hostname, std::span<std::uint8_t> destination,
                     std::uint16_t& outQueryId) noexcept;

    [[nodiscard]] foundation::Expected<Ipv4Address>
    IngestResponsePacket(std::span<const std::uint8_t> udpPayload, std::uint16_t expectedQueryId,
                         std::uint64_t nowSec) noexcept;

    [[nodiscard]] bool Lookup(std::string_view hostname, std::uint64_t nowSec,
                              Ipv4Address& outIp) const noexcept;
    void Clear() noexcept { m_entries.fill(Entry{}); }

private:
    struct Entry
    {
        foundation::StaticString<DnsWireCodec::kMaxNameBytes> host{};
        Ipv4Address ipv4{};
        std::uint64_t expiresAtSec{0ULL};
        bool active{false};
    };

    void Insert(std::string_view hostname, Ipv4Address ip, std::uint64_t expiresAtSec) noexcept;

    std::array<Entry, kCapacity> m_entries{};
    std::uint16_t m_nextQueryId{0x1001U};
};

} // namespace gbx::api::networking
