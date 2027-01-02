/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — API Kit (World1)
 * Module: GbxApiNetworking
 * File:   BareMetalDhcpDns.cpp
 *
 * RFC 2131 DHCPv4 client state machine and fixed-capacity TTL DNS resolver cache.
 */

#include "gbx/Api/Networking/BareMetalDhcpDns.hpp"

#include <cstring>

#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::api::networking
{
namespace fnd = foundation;

namespace
{

constexpr std::array<std::uint8_t, 4U> kDhcpMagicCookie{99U, 130U, 83U, 99U};

fnd::Status ParseOptions(std::span<const std::uint8_t> udpPayload, DhcpLease& parsed,
                         std::uint8_t& msgType) noexcept
{

    for (std::size_t off = BareMetalDhcpClient::kMinBootpBytes; off < udpPayload.size();)
    {
        const std::uint8_t opt = udpPayload[off++];
        if (opt == 0U)
        {
            continue;
        }
        if (opt == 255U)
        {
            break;
        }
        if (off >= udpPayload.size())
        {
            return fnd::StatusCode::MalformedPayload;
        }
        const std::uint8_t len = udpPayload[off++];
        if (len > (udpPayload.size() - off))
        {
            return fnd::StatusCode::MalformedPayload;
        }
        if (opt == 53U && len == 1U)
        {
            msgType = udpPayload[off];
        }
        else if (opt == 1U && len == 4U)
        {
            parsed.subnetMask = Ipv4Address{udpPayload[off], udpPayload[off + 1U],
                                            udpPayload[off + 2U], udpPayload[off + 3U]};
        }
        else if (opt == 3U && len >= 4U)
        {
            parsed.routerIp = Ipv4Address{udpPayload[off], udpPayload[off + 1U],
                                          udpPayload[off + 2U], udpPayload[off + 3U]};
        }
        else if (opt == 6U && len >= 4U)
        {
            parsed.dnsServerIp = Ipv4Address{udpPayload[off], udpPayload[off + 1U],
                                             udpPayload[off + 2U], udpPayload[off + 3U]};
        }
        else if (opt == 51U && len == 4U)
        {
            parsed.leaseSeconds = fnd::read_big_endian_u32(udpPayload.data() + off);
        }
        else if (opt == 54U && len == 4U)
        {
            parsed.serverId = Ipv4Address{udpPayload[off], udpPayload[off + 1U],
                                          udpPayload[off + 2U], udpPayload[off + 3U]};
        }
        off += len;
    }

    return fnd::Status::ok();
}
} // namespace

BareMetalDhcpClient::BareMetalDhcpClient(const MacAddress& clientMac, std::uint32_t xid) noexcept
    : m_mac(clientMac)
    , m_xid(xid)
{
}

void BareMetalDhcpClient::Reset(std::uint32_t nextXid) noexcept
{
    m_xid = nextXid;
    m_state = DhcpState::Init;
    m_lease = DhcpLease{};
}

fnd::Expected<std::size_t>
BareMetalDhcpClient::WriteCommonHeader(std::uint8_t dhcpMsgType, bool includeRequestOpts,
                                       std::span<std::uint8_t> dst) const noexcept
{
    constexpr std::size_t needed = 300U;
    if (dst.size() < needed)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
    }
    std::memset(dst.data(), 0, needed);
    dst[0U] = 1U; // BOOTREQUEST
    dst[1U] = 1U; // Ethernet
    dst[2U] = 6U; // MAC len
    fnd::write_big_endian_u32(dst.data() + 4U, m_xid);
    fnd::write_big_endian_u16(dst.data() + 10U, 0x0000U); // Unicast reply (lwIP/RFC2131 default)
    std::memcpy(dst.data() + 28U, m_mac.octets.data(), 6U);
    std::memcpy(dst.data() + 236U, kDhcpMagicCookie.data(), 4U);

    std::size_t off = 240U;
    dst[off++] = 53U;
    dst[off++] = 1U;
    dst[off++] = dhcpMsgType;

    if (includeRequestOpts)
    {
        const auto reqIp = m_lease.offeredIp.octets();
        const auto srvIp = m_lease.serverId.octets();
        dst[off++] = 50U;
        dst[off++] = 4U;
        std::memcpy(dst.data() + off, reqIp.data(), 4U);
        off += 4U;
        dst[off++] = 54U;
        dst[off++] = 4U;
        std::memcpy(dst.data() + off, srvIp.data(), 4U);
        off += 4U;
    }

    dst[off++] = 55U; // Parameter Request List
    dst[off++] = 3U;
    dst[off++] = 1U; // Subnet Mask
    dst[off++] = 3U; // Router
    dst[off++] = 6U; // DNS
    dst[off++] = 255U;
    return needed;
}

fnd::Expected<std::size_t>
BareMetalDhcpClient::BuildDiscover(std::span<std::uint8_t> destination) noexcept
{
    const auto len = WriteCommonHeader(kMsgDiscover, false, destination);
    if (len.has_value())
    {
        m_state = DhcpState::Selecting;
    }
    return len;
}

fnd::Expected<std::size_t>
BareMetalDhcpClient::BuildRequest(std::span<std::uint8_t> destination) noexcept
{
    const bool renew = m_state == DhcpState::Bound || m_state == DhcpState::Renewing;
    if ((!renew && m_state != DhcpState::Selecting && m_state != DhcpState::Requesting) ||
        m_lease.offeredIp.is_unspecified())
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::InvalidState});
    }
    const auto len = WriteCommonHeader(kMsgRequest, !renew, destination);
    if (len.has_value())
    {
        if (m_state == DhcpState::Bound)
        {
            fnd::write_big_endian_u32(destination.data() + 4, ++m_xid);
        }
        if (renew)
        {
            const auto ip = m_lease.offeredIp.octets();
            std::memcpy(destination.data() + 12, ip.data(), ip.size());
        }
        m_state = renew ? DhcpState::Renewing : DhcpState::Requesting;
    }
    return len;
}

fnd::Status BareMetalDhcpClient::HandleServerPacket(std::span<const std::uint8_t> udpPayload,
                                                    std::uint64_t nowMs) noexcept
{
    if (udpPayload.size() < kMinBootpBytes || udpPayload[0U] != 2U)
    {
        return fnd::StatusCode::MalformedPayload;
    }
    if (fnd::read_big_endian_u32(udpPayload.data() + 4U) != m_xid ||
        std::memcmp(udpPayload.data() + 236U, kDhcpMagicCookie.data(), 4U) != 0)
    {
        return fnd::StatusCode::ProtocolError;
    }
    DhcpLease parsed = m_lease;
    parsed.offeredIp =
        Ipv4Address{udpPayload[16U], udpPayload[17U], udpPayload[18U], udpPayload[19U]};
    std::uint8_t msgType{};
    if (auto st = ParseOptions(udpPayload, parsed, msgType); !st.is_ok())
        return st;
    if (m_state == DhcpState::Selecting && msgType == kMsgOffer)
    {
        m_lease = parsed;
        return fnd::StatusCode::Ok;
    }
    const bool requesting = m_state == DhcpState::Requesting || m_state == DhcpState::Renewing;
    if (requesting && msgType == kMsgNak)
    {
        Reset(m_xid + 1);
        return fnd::StatusCode::Ok;
    }
    if (m_state == DhcpState::Renewing && parsed.offeredIp.is_unspecified())
        parsed.offeredIp = m_lease.offeredIp;
    if (requesting && msgType == kMsgAck && !parsed.offeredIp.is_unspecified())
    {
        parsed.acquiredAtMs = nowMs;
        m_lease = parsed;
        m_state = DhcpState::Bound;
        return fnd::StatusCode::Ok;
    }
    return fnd::StatusCode::ProtocolError;
}

fnd::Expected<std::size_t> BareMetalDnsCache::BuildQueryPacket(std::string_view hostname,
                                                               std::span<std::uint8_t> destination,
                                                               std::uint16_t& outQueryId) noexcept
{
    outQueryId = m_nextQueryId++;
    return DnsWireCodec::EncodeQuery(outQueryId, hostname, DnsRecordType::A, destination);
}

void BareMetalDnsCache::Insert(std::string_view hostname, Ipv4Address ip,
                               std::uint64_t expiresAtSec) noexcept
{
    std::size_t victim = 0U;
    std::uint64_t oldest = ~0ULL;
    for (std::size_t i = 0U; i < kCapacity; ++i)
    {
        if (m_entries[i].active &&
            fnd::AsciiText::EqualsIgnoreCase(m_entries[i].host.view(), hostname))
        {
            m_entries[i].ipv4 = ip;
            m_entries[i].expiresAtSec = expiresAtSec;
            return;
        }
        if (!m_entries[i].active)
        {
            victim = i;
            oldest = 0ULL;
        }
        else if (m_entries[i].expiresAtSec < oldest)
        {
            oldest = m_entries[i].expiresAtSec;
            victim = i;
        }
    }
    m_entries[victim] = Entry{};
    if (m_entries[victim].host.assign(hostname))
    {
        m_entries[victim].ipv4 = ip;
        m_entries[victim].expiresAtSec = expiresAtSec;
        m_entries[victim].active = true;
    }
}

fnd::Expected<Ipv4Address>
BareMetalDnsCache::IngestResponsePacket(std::span<const std::uint8_t> udpPayload,
                                        std::uint16_t expectedQueryId,
                                        std::uint64_t nowSec) noexcept
{
    const auto msg = DnsWireCodec::DecodeMessage(udpPayload);
    if (!msg.has_value())
    {
        return fnd::unexpected(msg.error());
    }
    if (!msg->header.IsResponse() || msg->header.id != expectedQueryId ||
        msg->header.ResponseCode() != 0U)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::ProtocolError});
    }
    for (std::uint8_t i = 0U; i < msg->answerCount; ++i)
    {
        const DnsWireAnswer& ans = msg->answers[i];
        if (ans.type == DnsRecordType::A && !ans.ipv4.is_unspecified())
        {
            const std::uint64_t ttl = (ans.ttlSeconds > 0U) ? ans.ttlSeconds : 60ULL;
            Insert(ans.name.view(), ans.ipv4, nowSec + ttl);
            return ans.ipv4;
        }
    }
    return fnd::unexpected(fnd::Status{fnd::StatusCode::NotFound});
}

bool BareMetalDnsCache::Lookup(std::string_view hostname, std::uint64_t nowSec,
                               Ipv4Address& outIp) const noexcept
{
    for (const auto& entry : m_entries)
    {
        if (entry.active && nowSec < entry.expiresAtSec &&
            fnd::AsciiText::EqualsIgnoreCase(entry.host.view(), hostname))
        {
            outIp = entry.ipv4;
            return true;
        }
    }
    return false;
}

} // namespace gbx::api::networking
