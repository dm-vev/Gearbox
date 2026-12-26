/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — API Kit (World1)
 * Module: GbxApiNetworking
 * File:   BareMetalArp.cpp
 *
 * ARP wire codec, 16-slot neighbor cache, and reply handler for BareMetalNetif.
 */

#include "gbx/Api/Networking/BareMetalNetif.hpp"

#include <cstring>

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::api::networking
{
namespace fnd = foundation;

fnd::Expected<std::size_t> BareMetalNetif::EncodeArp(const ArpPacket& pkt,
                                                     std::span<std::uint8_t> destination) noexcept
{
    if (destination.size() < ArpPacket::kWireBytes)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
    }
    fnd::write_big_endian_u16(destination.data() + 0U, 1U);
    fnd::write_big_endian_u16(destination.data() + 2U, static_cast<std::uint16_t>(EtherType::Ipv4));
    destination[4U] = 6U;
    destination[5U] = 4U;
    fnd::write_big_endian_u16(destination.data() + 6U, pkt.operation);
    std::memcpy(destination.data() + 8U, pkt.senderMac.octets.data(), 6U);
    const auto sip = pkt.senderIp.octets();
    std::memcpy(destination.data() + 14U, sip.data(), 4U);
    std::memcpy(destination.data() + 18U, pkt.targetMac.octets.data(), 6U);
    const auto tip = pkt.targetIp.octets();
    std::memcpy(destination.data() + 24U, tip.data(), 4U);
    return ArpPacket::kWireBytes;
}

fnd::Expected<ArpPacket> BareMetalNetif::DecodeArp(std::span<const std::uint8_t> bytes) noexcept
{
    if (bytes.size() < ArpPacket::kWireBytes)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MalformedPayload});
    }
    if (fnd::read_big_endian_u16(bytes.data()) != 1U ||
        fnd::read_big_endian_u16(bytes.data() + 2U) !=
            static_cast<std::uint16_t>(EtherType::Ipv4) ||
        bytes[4U] != 6U || bytes[5U] != 4U)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::ProtocolError});
    }
    ArpPacket pkt{};
    pkt.operation = fnd::read_big_endian_u16(bytes.data() + 6U);
    std::memcpy(pkt.senderMac.octets.data(), bytes.data() + 8U, 6U);
    pkt.senderIp = Ipv4Address{bytes[14U], bytes[15U], bytes[16U], bytes[17U]};
    std::memcpy(pkt.targetMac.octets.data(), bytes.data() + 18U, 6U);
    pkt.targetIp = Ipv4Address{bytes[24U], bytes[25U], bytes[26U], bytes[27U]};
    return pkt;
}

void BareMetalNetif::UpdateArpEntry(Ipv4Address ip, const MacAddress& mac,
                                    std::uint64_t nowMs) noexcept
{
    std::size_t victim = 0U;
    std::uint64_t oldest = ~0ULL;
    for (std::size_t i = 0U; i < kArpCacheCapacity; ++i)
    {
        if (m_arpCache[i].active && m_arpCache[i].ip == ip)
        {
            m_arpCache[i].mac = mac;
            m_arpCache[i].expiresAtMs = nowMs + kArpEntryTtlMs;
            return;
        }
        const std::uint64_t score = m_arpCache[i].active ? m_arpCache[i].expiresAtMs : 0ULL;
        if (score < oldest)
        {
            oldest = score;
            victim = i;
        }
    }
    m_arpCache[victim] = ArpCacheEntry{ip, mac, nowMs + kArpEntryTtlMs, true};
}

bool BareMetalNetif::LookupArpEntry(Ipv4Address ip, std::uint64_t nowMs,
                                    MacAddress& outMac) const noexcept
{
    for (const auto& entry : m_arpCache)
    {
        if (entry.active && entry.ip == ip && nowMs < entry.expiresAtMs)
        {
            outMac = entry.mac;
            return true;
        }
    }
    return false;
}

Ipv4Address BareMetalNetif::ResolveNextHop(Ipv4Address dstIp) const noexcept
{
    return (dstIp.is_broadcast() || dstIp.matches_mask(m_config.localIp, m_config.netmask))
               ? dstIp
               : m_config.gateway;
}

fnd::Expected<std::size_t>
BareMetalNetif::HandleArpFrame(std::span<const std::uint8_t> arpPayload, std::uint64_t nowMs,
                               std::span<std::uint8_t> outReplyEthFrame) noexcept
{
    const auto pkt = DecodeArp(arpPayload);
    if (!pkt.has_value())
    {
        return fnd::unexpected(pkt.error());
    }
    UpdateArpEntry(pkt->senderIp, pkt->senderMac, nowMs);
    if (pkt->operation != ArpPacket::kOpRequest || pkt->targetIp != m_config.localIp)
    {
        return std::size_t{0U};
    }
    const ArpPacket reply{ArpPacket::kOpReply, m_config.localMac, m_config.localIp, pkt->senderMac,
                          pkt->senderIp};
    std::array<std::uint8_t, ArpPacket::kWireBytes> arpWire{};
    const auto arpLen = EncodeArp(reply, arpWire);
    if (!arpLen.has_value())
    {
        return fnd::unexpected(arpLen.error());
    }
    return EncodeEthernetFrame(pkt->senderMac, m_config.localMac, EtherType::Arp,
                               std::span<const std::uint8_t>{arpWire.data(), *arpLen},
                               outReplyEthFrame);
}

} // namespace gbx::api::networking
