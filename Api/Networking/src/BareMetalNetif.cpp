/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — API Kit (World1)
 * Module: GbxApiNetworking
 * File:   BareMetalNetif.cpp
 *
 * Freestanding Ethernet II, IPv4, ICMPv4, and UDP packet framing and dispatch.
 */

#include "gbx/Api/Networking/BareMetalNetif.hpp"

#include <cstring>

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::api::networking
{
namespace fnd = foundation;

BareMetalNetif::BareMetalNetif(const NetifConfig& config) noexcept
    : m_config(config)
{
}

std::uint16_t BareMetalNetif::ComputeInternetChecksum(std::span<const std::uint8_t> data,
                                                      std::uint32_t initialSum) noexcept
{
    std::uint32_t sum = initialSum;
    std::size_t i = 0U;
    while ((i + 1U) < data.size())
    {
        sum += static_cast<std::uint32_t>(fnd::read_big_endian_u16(data.data() + i));
        i += 2U;
    }
    if (i < data.size())
    {
        sum += static_cast<std::uint32_t>(data[i]) << 8U;
    }
    while ((sum >> 16U) != 0U)
    {
        sum = (sum & 0xFFFFU) + (sum >> 16U);
    }
    return static_cast<std::uint16_t>(~sum & 0xFFFFU);
}

std::uint32_t BareMetalNetif::ComputeIpv4PseudoHeaderSum(Ipv4Address src, Ipv4Address dst,
                                                         IpProtocol proto,
                                                         std::uint16_t length) noexcept
{
    const auto s = src.octets();
    const auto d = dst.octets();
    return static_cast<std::uint32_t>((static_cast<std::uint16_t>(s[0]) << 8U) | s[1]) +
           static_cast<std::uint32_t>((static_cast<std::uint16_t>(s[2]) << 8U) | s[3]) +
           static_cast<std::uint32_t>((static_cast<std::uint16_t>(d[0]) << 8U) | d[1]) +
           static_cast<std::uint32_t>((static_cast<std::uint16_t>(d[2]) << 8U) | d[3]) +
           static_cast<std::uint32_t>(proto) + static_cast<std::uint32_t>(length);
}

fnd::Expected<std::size_t>
BareMetalNetif::EncodeEthernetFrame(const MacAddress& dstMac, const MacAddress& srcMac,
                                    EtherType etherType, std::span<const std::uint8_t> payload,
                                    std::span<std::uint8_t> destination) noexcept
{
    if (destination.size() < kEthernetHeaderBytes ||
        payload.size() > (destination.size() - kEthernetHeaderBytes))
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
    }
    std::memcpy(destination.data(), dstMac.octets.data(), 6U);
    std::memcpy(destination.data() + 6U, srcMac.octets.data(), 6U);
    fnd::write_big_endian_u16(destination.data() + 12U, static_cast<std::uint16_t>(etherType));
    if (!payload.empty())
    {
        std::memcpy(destination.data() + kEthernetHeaderBytes, payload.data(), payload.size());
    }
    return kEthernetHeaderBytes + payload.size();
}

fnd::Expected<std::span<const std::uint8_t>>
BareMetalNetif::DecodeEthernetFrame(std::span<const std::uint8_t> frame, MacAddress& outDstMac,
                                    MacAddress& outSrcMac, EtherType& outEtherType) noexcept
{
    if (frame.size() < kEthernetHeaderBytes)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MalformedPayload});
    }
    std::memcpy(outDstMac.octets.data(), frame.data(), 6U);
    std::memcpy(outSrcMac.octets.data(), frame.data() + 6U, 6U);
    outEtherType = static_cast<EtherType>(fnd::read_big_endian_u16(frame.data() + 12U));
    return frame.subspan(kEthernetHeaderBytes);
}

fnd::Expected<std::size_t>
BareMetalNetif::EncodeIpv4Packet(const Ipv4Header& hdr, std::span<const std::uint8_t> payload,
                                 std::span<std::uint8_t> destination) noexcept
{
    if (payload.size() > (65535U - Ipv4Header::kMinHeaderBytes))
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MessageTooLarge});
    }
    const std::size_t total = Ipv4Header::kMinHeaderBytes + payload.size();
    if (destination.size() < total)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
    }
    destination[0U] = 0x45U;
    destination[1U] = hdr.dscpEcn;
    fnd::write_big_endian_u16(destination.data() + 2U, static_cast<std::uint16_t>(total));
    fnd::write_big_endian_u16(destination.data() + 4U, hdr.identification);
    fnd::write_big_endian_u16(destination.data() + 6U, hdr.flagsFragment);
    destination[8U] = hdr.ttl;
    destination[9U] = static_cast<std::uint8_t>(hdr.protocol);
    destination[10U] = 0U;
    destination[11U] = 0U;
    const auto s = hdr.srcIp.octets();
    const auto d = hdr.dstIp.octets();
    std::memcpy(destination.data() + 12U, s.data(), 4U);
    std::memcpy(destination.data() + 16U, d.data(), 4U);
    fnd::write_big_endian_u16(destination.data() + 10U,
                              ComputeInternetChecksum(destination.subspan(0U, 20U)));
    if (!payload.empty())
    {
        std::memcpy(destination.data() + 20U, payload.data(), payload.size());
    }
    return total;
}

fnd::Expected<std::span<const std::uint8_t>>
BareMetalNetif::DecodeIpv4Packet(std::span<const std::uint8_t> packet, Ipv4Header& outHdr) noexcept
{
    if (packet.size() < Ipv4Header::kMinHeaderBytes)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MalformedPayload});
    }
    const std::size_t ihl = static_cast<std::size_t>(packet[0U] & 0x0FU) * 4U;
    if ((packet[0U] >> 4U) != 4U || ihl < 20U || ihl > packet.size())
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MalformedPayload});
    }
    if (ComputeInternetChecksum(packet.subspan(0U, ihl)) != 0U)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::ChecksumMismatch});
    }
    const std::uint16_t totalLen = fnd::read_big_endian_u16(packet.data() + 2U);
    if (totalLen < ihl || totalLen > packet.size())
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MalformedPayload});
    }
    const std::uint16_t flagsFragment = fnd::read_big_endian_u16(packet.data() + 6U);
    if ((flagsFragment & 0x3FFFU) != 0U)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::NotSupported});
    }
    outHdr = Ipv4Header{
        packet[0U],
        packet[1U],
        totalLen,
        fnd::read_big_endian_u16(packet.data() + 4U),
        flagsFragment,
        packet[8U],
        static_cast<IpProtocol>(packet[9U]),
        fnd::read_big_endian_u16(packet.data() + 10U),
        Ipv4Address{packet[12U], packet[13U], packet[14U], packet[15U]},
        Ipv4Address{packet[16U], packet[17U], packet[18U], packet[19U]},
    };
    return packet.subspan(ihl, totalLen - ihl);
}

fnd::Expected<std::size_t>
BareMetalNetif::EncodeIcmpEcho(const IcmpEchoPacket& pkt,
                               std::span<std::uint8_t> destination) noexcept
{
    if (pkt.payload.size() > (65535U - IcmpEchoPacket::kHeaderBytes))
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MessageTooLarge});
    }
    const std::size_t total = IcmpEchoPacket::kHeaderBytes + pkt.payload.size();
    if (destination.size() < total)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
    }
    destination[0U] = pkt.type;
    destination[1U] = pkt.code;
    destination[2U] = 0U;
    destination[3U] = 0U;
    fnd::write_big_endian_u16(destination.data() + 4U, pkt.identifier);
    fnd::write_big_endian_u16(destination.data() + 6U, pkt.sequence);
    if (!pkt.payload.empty())
    {
        std::memcpy(destination.data() + 8U, pkt.payload.data(), pkt.payload.size());
    }
    fnd::write_big_endian_u16(destination.data() + 2U,
                              ComputeInternetChecksum(destination.subspan(0U, total)));
    return total;
}

fnd::Expected<IcmpEchoPacket>
BareMetalNetif::DecodeIcmpEcho(std::span<const std::uint8_t> bytes) noexcept
{
    if (bytes.size() < IcmpEchoPacket::kHeaderBytes)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MalformedPayload});
    }
    if (ComputeInternetChecksum(bytes) != 0U)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::ChecksumMismatch});
    }
    return IcmpEchoPacket{bytes[0U], bytes[1U], fnd::read_big_endian_u16(bytes.data() + 4U),
                          fnd::read_big_endian_u16(bytes.data() + 6U), bytes.subspan(8U)};
}

fnd::Expected<std::size_t> BareMetalNetif::EncodeUdp(Ipv4Address srcIp, Ipv4Address dstIp,
                                                     const UdpDatagram& dgram,
                                                     std::span<std::uint8_t> destination) noexcept
{
    if (dgram.payload.size() > (65535U - UdpDatagram::kHeaderBytes))
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MessageTooLarge});
    }
    const std::size_t total = UdpDatagram::kHeaderBytes + dgram.payload.size();
    if (destination.size() < total)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
    }
    fnd::write_big_endian_u16(destination.data() + 0U, dgram.srcPort);
    fnd::write_big_endian_u16(destination.data() + 2U, dgram.dstPort);
    fnd::write_big_endian_u16(destination.data() + 4U, static_cast<std::uint16_t>(total));
    destination[6U] = 0U;
    destination[7U] = 0U;
    if (!dgram.payload.empty())
    {
        std::memcpy(destination.data() + 8U, dgram.payload.data(), dgram.payload.size());
    }
    const std::uint32_t pseudo = ComputeIpv4PseudoHeaderSum(srcIp, dstIp, IpProtocol::Udp,
                                                            static_cast<std::uint16_t>(total));
    std::uint16_t csum = ComputeInternetChecksum(destination.subspan(0U, total), pseudo);
    fnd::write_big_endian_u16(destination.data() + 6U, csum == 0U ? 0xFFFFU : csum);
    return total;
}

fnd::Expected<UdpDatagram> BareMetalNetif::DecodeUdp(Ipv4Address srcIp, Ipv4Address dstIp,
                                                     std::span<const std::uint8_t> bytes) noexcept
{
    if (bytes.size() < UdpDatagram::kHeaderBytes)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MalformedPayload});
    }
    const std::uint16_t len = fnd::read_big_endian_u16(bytes.data() + 4U);
    if (len < UdpDatagram::kHeaderBytes || len > bytes.size())
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MalformedPayload});
    }
    if (fnd::read_big_endian_u16(bytes.data() + 6U) != 0U)
    {
        const std::uint32_t pseudo = ComputeIpv4PseudoHeaderSum(srcIp, dstIp, IpProtocol::Udp, len);
        if (ComputeInternetChecksum(bytes.subspan(0U, len), pseudo) != 0U)
        {
            return fnd::unexpected(fnd::Status{fnd::StatusCode::ChecksumMismatch});
        }
    }
    return UdpDatagram{fnd::read_big_endian_u16(bytes.data()),
                       fnd::read_big_endian_u16(bytes.data() + 2U), bytes.subspan(8U, len - 8U)};
}

} // namespace gbx::api::networking
