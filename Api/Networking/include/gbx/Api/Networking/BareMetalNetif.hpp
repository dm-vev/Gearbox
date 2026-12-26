/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — API Kit (World1)
 * Module: GbxApiNetworking
 * File:   BareMetalNetif.hpp
 *
 * Freestanding Ethernet II, IPv4, ICMPv4, and UDP packet framing and dispatch.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Api/Networking/Ipv4Address.hpp"
#include "gbx/Api/Networking/NetworkInterface.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::networking
{

enum class EtherType : std::uint16_t
{
    Ipv4 = 0x0800U,
    Arp = 0x0806U,
};

enum class IpProtocol : std::uint8_t
{
    Icmp = 1U,
    Tcp = 6U,
    Udp = 17U,
};

struct ArpPacket
{
    static constexpr std::uint16_t kOpRequest = 1U;
    static constexpr std::uint16_t kOpReply = 2U;
    static constexpr std::size_t kWireBytes = 28U;

    std::uint16_t operation{kOpRequest};
    MacAddress senderMac{};
    Ipv4Address senderIp{};
    MacAddress targetMac{};
    Ipv4Address targetIp{};
};

struct Ipv4Header
{
    static constexpr std::size_t kMinHeaderBytes = 20U;

    std::uint8_t versionIhl{0x45U};
    std::uint8_t dscpEcn{0U};
    std::uint16_t totalLength{20U};
    std::uint16_t identification{0U};
    std::uint16_t flagsFragment{0x4000U};
    std::uint8_t ttl{64U};
    IpProtocol protocol{IpProtocol::Udp};
    std::uint16_t headerChecksum{0U};
    Ipv4Address srcIp{};
    Ipv4Address dstIp{};
};

struct IcmpEchoPacket
{
    static constexpr std::uint8_t kTypeEchoReply = 0U;
    static constexpr std::uint8_t kTypeEchoRequest = 8U;
    static constexpr std::size_t kHeaderBytes = 8U;

    std::uint8_t type{kTypeEchoRequest};
    std::uint8_t code{0U};
    std::uint16_t identifier{0U};
    std::uint16_t sequence{0U};
    std::span<const std::uint8_t> payload{};
};

struct UdpDatagram
{
    static constexpr std::size_t kHeaderBytes = 8U;

    std::uint16_t srcPort{0U};
    std::uint16_t dstPort{0U};
    std::span<const std::uint8_t> payload{};
};

struct NetifConfig
{
    MacAddress localMac{};
    Ipv4Address localIp{};
    Ipv4Address netmask{255U, 255U, 255U, 0U};
    Ipv4Address gateway{};
    Ipv4Address dnsServer{};
};

// Zero-heap bare-metal L2/L3/L4 netif codec & ARP cache (Ethernet II, ARP, IPv4, ICMP, UDP).
class BareMetalNetif
{
public:
    static constexpr std::size_t kEthernetHeaderBytes = 14U;
    static constexpr std::size_t kArpCacheCapacity = 16U;
    static constexpr std::uint64_t kArpEntryTtlMs = 120'000ULL;

    explicit BareMetalNetif(const NetifConfig& config = {}) noexcept;

    void Configure(const NetifConfig& config) noexcept { m_config = config; }
    [[nodiscard]] const NetifConfig& Config() const noexcept { return m_config; }

    [[nodiscard]] static std::uint16_t
    ComputeInternetChecksum(std::span<const std::uint8_t> data,
                            std::uint32_t initialSum = 0U) noexcept;

    [[nodiscard]] static std::uint32_t ComputeIpv4PseudoHeaderSum(Ipv4Address src, Ipv4Address dst,
                                                                  IpProtocol proto,
                                                                  std::uint16_t length) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    EncodeEthernetFrame(const MacAddress& dstMac, const MacAddress& srcMac, EtherType etherType,
                        std::span<const std::uint8_t> payload,
                        std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] static foundation::Expected<std::span<const std::uint8_t>>
    DecodeEthernetFrame(std::span<const std::uint8_t> frame, MacAddress& outDstMac,
                        MacAddress& outSrcMac, EtherType& outEtherType) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    EncodeArp(const ArpPacket& pkt, std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] static foundation::Expected<ArpPacket>
    DecodeArp(std::span<const std::uint8_t> bytes) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    EncodeIpv4Packet(const Ipv4Header& hdr, std::span<const std::uint8_t> payload,
                     std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] static foundation::Expected<std::span<const std::uint8_t>>
    DecodeIpv4Packet(std::span<const std::uint8_t> packet, Ipv4Header& outHdr) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    EncodeIcmpEcho(const IcmpEchoPacket& pkt, std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] static foundation::Expected<IcmpEchoPacket>
    DecodeIcmpEcho(std::span<const std::uint8_t> bytes) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    EncodeUdp(Ipv4Address srcIp, Ipv4Address dstIp, const UdpDatagram& dgram,
              std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] static foundation::Expected<UdpDatagram>
    DecodeUdp(Ipv4Address srcIp, Ipv4Address dstIp, std::span<const std::uint8_t> bytes) noexcept;

    void UpdateArpEntry(Ipv4Address ip, const MacAddress& mac, std::uint64_t nowMs) noexcept;
    [[nodiscard]] bool LookupArpEntry(Ipv4Address ip, std::uint64_t nowMs,
                                      MacAddress& outMac) const noexcept;
    [[nodiscard]] Ipv4Address ResolveNextHop(Ipv4Address dstIp) const noexcept;

    // Processes an incoming ARP request/reply and optionally writes an ARP reply frame.
    [[nodiscard]] foundation::Expected<std::size_t>
    HandleArpFrame(std::span<const std::uint8_t> arpPayload, std::uint64_t nowMs,
                   std::span<std::uint8_t> outReplyEthFrame) noexcept;

private:
    struct ArpCacheEntry
    {
        Ipv4Address ip{};
        MacAddress mac{};
        std::uint64_t expiresAtMs{0ULL};
        bool active{false};
    };

    NetifConfig m_config{};
    std::array<ArpCacheEntry, kArpCacheCapacity> m_arpCache{};
};

} // namespace gbx::api::networking
