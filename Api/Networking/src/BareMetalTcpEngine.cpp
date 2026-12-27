/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — API Kit (World1)
 * Module: GbxApiNetworking
 * File:   BareMetalTcpEngine.cpp
 *
 * RFC 9293 bare-metal TCP connection state machine with caller-supplied RX ring span.
 */

#include "gbx/Api/Networking/BareMetalTcpEngine.hpp"

#include <cstring>

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::api::networking
{
namespace fnd = foundation;

namespace
{

[[nodiscard]] bool IsValidRst(TcpState state, std::uint32_t sndNxt, std::uint32_t rcvNxt,
                              std::uint16_t rcvWin, const TcpSegment& seg) noexcept
{
    if (state == TcpState::SynSent)
    {
        return (seg.flags & TcpFlags::kAck) != 0U && seg.ackNum == sndNxt;
    }
    return seg.seqNum == rcvNxt ||
           static_cast<std::uint32_t>(seg.seqNum - rcvNxt) < static_cast<std::uint32_t>(rcvWin);
}

void ApplyIncomingAck(TcpState& state, std::uint32_t& sndUna, std::uint32_t sndNxt,
                      std::uint32_t ackNum) noexcept
{
    const std::uint32_t unacked = static_cast<std::uint32_t>(sndNxt - sndUna);
    const std::uint32_t acked = static_cast<std::uint32_t>(ackNum - sndUna);
    if (acked > 0U && acked <= unacked)
    {
        sndUna = ackNum;
    }
    if (ackNum == sndNxt && state == TcpState::FinWait1)
    {
        state = TcpState::FinWait2;
    }
    else if (ackNum == sndNxt && state == TcpState::LastAck)
    {
        state = TcpState::Closed;
    }
}

} // namespace

void BareMetalTcpConnection::AttachRxBuffer(std::span<std::uint8_t> rxRingBuffer) noexcept
{
    m_rxBuf = rxRingBuffer;
    m_rxHead = 0U;
    m_rxCount = 0U;
}

std::uint16_t BareMetalTcpConnection::AdvertisedWindow() const noexcept
{
    const std::size_t freeSpace = (m_rxBuf.size() > m_rxCount) ? (m_rxBuf.size() - m_rxCount) : 0U;
    return (freeSpace > 65535U) ? 65535U : static_cast<std::uint16_t>(freeSpace);
}

void BareMetalTcpConnection::AppendRxBytes(std::span<const std::uint8_t> data) noexcept
{
    if (m_rxBuf.empty())
    {
        return;
    }
    for (const std::uint8_t b : data)
    {
        if (m_rxCount >= m_rxBuf.size())
        {
            break;
        }
        m_rxBuf[(m_rxHead + m_rxCount) % m_rxBuf.size()] = b;
        ++m_rxCount;
    }
}

std::size_t BareMetalTcpConnection::ReadAvailable(std::span<std::uint8_t> dst) noexcept
{
    std::size_t copied = 0U;
    while (copied < dst.size() && m_rxCount > 0U)
    {
        dst[copied++] = m_rxBuf[m_rxHead];
        m_rxHead = (m_rxHead + 1U) % m_rxBuf.size();
        --m_rxCount;
    }
    return copied;
}

fnd::Expected<std::size_t>
BareMetalTcpConnection::EncodeSegment(Ipv4Address srcIp, Ipv4Address dstIp, const TcpSegment& seg,
                                      std::span<std::uint8_t> destination) noexcept
{
    const std::size_t total = TcpSegment::kMinHeaderBytes + seg.payload.size();
    if (total > 65535U || destination.size() < total)
    {
        return fnd::unexpected(fnd::Status{total > 65535U ? fnd::StatusCode::MessageTooLarge
                                                          : fnd::StatusCode::BufferTooSmall});
    }
    fnd::write_big_endian_u16(destination.data() + 0U, seg.srcPort);
    fnd::write_big_endian_u16(destination.data() + 2U, seg.dstPort);
    fnd::write_big_endian_u32(destination.data() + 4U, seg.seqNum);
    fnd::write_big_endian_u32(destination.data() + 8U, seg.ackNum);
    destination[12U] = 0x50U;
    destination[13U] = seg.flags;
    fnd::write_big_endian_u16(destination.data() + 14U, seg.windowSize);
    std::memset(destination.data() + 16U, 0, 4U);
    if (!seg.payload.empty())
    {
        std::memcpy(destination.data() + TcpSegment::kMinHeaderBytes, seg.payload.data(),
                    seg.payload.size());
    }
    const std::uint32_t pseudo = BareMetalNetif::ComputeIpv4PseudoHeaderSum(
        srcIp, dstIp, IpProtocol::Tcp, static_cast<std::uint16_t>(total));
    const std::uint16_t csum =
        BareMetalNetif::ComputeInternetChecksum(destination.subspan(0U, total), pseudo);
    fnd::write_big_endian_u16(destination.data() + 16U, csum);
    return total;
}

fnd::Expected<TcpSegment>
BareMetalTcpConnection::DecodeSegment(Ipv4Address srcIp, Ipv4Address dstIp,
                                      std::span<const std::uint8_t> bytes) noexcept
{
    if (bytes.size() < TcpSegment::kMinHeaderBytes || bytes.size() > 65535U)
    {
        return fnd::unexpected(fnd::Status{bytes.size() > 65535U
                                               ? fnd::StatusCode::MessageTooLarge
                                               : fnd::StatusCode::MalformedPayload});
    }
    const std::size_t dataOffset = static_cast<std::size_t>(bytes[12U] >> 4U) * 4U;
    if (dataOffset < TcpSegment::kMinHeaderBytes || dataOffset > bytes.size())
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MalformedPayload});
    }
    const std::uint32_t pseudo = BareMetalNetif::ComputeIpv4PseudoHeaderSum(
        srcIp, dstIp, IpProtocol::Tcp, static_cast<std::uint16_t>(bytes.size()));
    if (BareMetalNetif::ComputeInternetChecksum(bytes, pseudo) != 0U)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::ChecksumMismatch});
    }
    TcpSegment seg{};
    seg.srcPort = fnd::read_big_endian_u16(bytes.data() + 0U);
    seg.dstPort = fnd::read_big_endian_u16(bytes.data() + 2U);
    seg.seqNum = fnd::read_big_endian_u32(bytes.data() + 4U);
    seg.ackNum = fnd::read_big_endian_u32(bytes.data() + 8U);
    seg.flags = bytes[13U];
    seg.windowSize = fnd::read_big_endian_u16(bytes.data() + 14U);
    seg.payload = bytes.subspan(dataOffset);
    return seg;
}

fnd::Expected<std::size_t>
BareMetalTcpConnection::EmitControl(std::uint8_t flags, std::uint64_t nowMs,
                                    std::span<std::uint8_t> outSegment) noexcept
{
    TcpSegment seg{};
    seg.srcPort = m_localPort;
    seg.dstPort = m_remotePort;
    seg.seqNum = m_sndNxt;
    seg.ackNum = m_rcvNxt;
    seg.flags = flags;
    seg.windowSize = AdvertisedWindow();
    const auto len = EncodeSegment(m_localIp, m_remoteIp, seg, outSegment);
    if (len.has_value() && (flags & (TcpFlags::kSyn | TcpFlags::kFin)) != 0U)
    {
        ++m_sndNxt;
        m_lastTxMs = nowMs;
    }
    return len;
}

fnd::Expected<std::size_t> BareMetalTcpConnection::InitiateConnect(
    Ipv4Address localIp, std::uint16_t localPort, Ipv4Address remoteIp, std::uint16_t remotePort,
    std::uint32_t initialSeq, std::uint64_t nowMs, std::span<std::uint8_t> outSynSegment) noexcept
{
    if (m_state != TcpState::Closed)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::InvalidState});
    }
    m_localIp = localIp;
    m_localPort = localPort;
    m_remoteIp = remoteIp;
    m_remotePort = remotePort;
    m_sndUna = initialSeq;
    m_sndNxt = initialSeq;
    m_rcvNxt = 0U;
    m_state = TcpState::SynSent;
    return EmitControl(TcpFlags::kSyn, nowMs, outSynSegment);
}

void BareMetalTcpConnection::Listen(Ipv4Address localIp, std::uint16_t localPort,
                                    std::uint32_t initialSeq) noexcept
{
    m_localIp = localIp;
    m_localPort = localPort;
    m_sndUna = initialSeq;
    m_sndNxt = initialSeq;
    m_rcvNxt = 0U;
    m_state = TcpState::Listen;
}

fnd::Expected<std::size_t>
BareMetalTcpConnection::HandleSegment(Ipv4Address srcIp, Ipv4Address dstIp,
                                      std::span<const std::uint8_t> rawSegment, std::uint64_t nowMs,
                                      std::span<std::uint8_t> outReplySegment) noexcept
{
    const auto dec = DecodeSegment(srcIp, dstIp, rawSegment);
    if (!dec.has_value())
    {
        return fnd::unexpected(dec.error());
    }
    const TcpSegment& seg = *dec;
    if (m_state == TcpState::Closed || dstIp != m_localIp || seg.dstPort != m_localPort ||
        (m_state != TcpState::Listen && (srcIp != m_remoteIp || seg.srcPort != m_remotePort)))
    {
        return std::size_t{0U};
    }
    if ((seg.flags & TcpFlags::kRst) != 0U)
    {
        if (m_state != TcpState::Listen &&
            IsValidRst(m_state, m_sndNxt, m_rcvNxt, AdvertisedWindow(), seg))
        {
            m_state = TcpState::Closed;
        }
        return std::size_t{0U};
    }
    m_peerWindow = seg.windowSize;
    if (m_state == TcpState::Listen && (seg.flags & TcpFlags::kSyn) != 0U)
    {
        m_remoteIp = srcIp;
        m_remotePort = seg.srcPort;
        m_rcvNxt = static_cast<std::uint32_t>(seg.seqNum + 1U);
        m_state = TcpState::SynReceived;
        return EmitControl(TcpFlags::kSyn | TcpFlags::kAck, nowMs, outReplySegment);
    }
    if (m_state == TcpState::SynSent &&
        (seg.flags & (TcpFlags::kSyn | TcpFlags::kAck)) == (TcpFlags::kSyn | TcpFlags::kAck) &&
        seg.ackNum == m_sndNxt)
    {
        m_sndUna = seg.ackNum;
        m_rcvNxt = static_cast<std::uint32_t>(seg.seqNum + 1U);
        m_state = TcpState::Established;
        return EmitControl(TcpFlags::kAck, nowMs, outReplySegment);
    }
    if (m_state == TcpState::SynReceived && (seg.flags & TcpFlags::kAck) != 0U &&
        seg.ackNum == m_sndNxt)
    {
        m_sndUna = seg.ackNum;
        m_state = TcpState::Established;
        return std::size_t{0U};
    }
    if ((seg.flags & TcpFlags::kAck) != 0U)
    {
        ApplyIncomingAck(m_state, m_sndUna, m_sndNxt, seg.ackNum);
        if (m_state == TcpState::Closed)
        {
            return std::size_t{0U};
        }
    }
    bool needAck = false;
    const bool canRx = (m_state == TcpState::Established || m_state == TcpState::FinWait1 ||
                        m_state == TcpState::FinWait2);
    if (!seg.payload.empty() && seg.seqNum == m_rcvNxt && canRx)
    {
        const std::size_t space = (m_rxBuf.size() > m_rxCount) ? (m_rxBuf.size() - m_rxCount) : 0U;
        const std::size_t accept = (seg.payload.size() < space) ? seg.payload.size() : space;
        AppendRxBytes(seg.payload.subspan(0U, accept));
        m_rcvNxt = static_cast<std::uint32_t>(m_rcvNxt + static_cast<std::uint32_t>(accept));
        needAck = true;
    }
    const std::uint32_t finSeq =
        static_cast<std::uint32_t>(seg.seqNum + static_cast<std::uint32_t>(seg.payload.size()));
    if ((seg.flags & TcpFlags::kFin) != 0U && finSeq == m_rcvNxt)
    {
        m_rcvNxt = static_cast<std::uint32_t>(m_rcvNxt + 1U);
        m_state = (m_state == TcpState::Established)
                      ? TcpState::CloseWait
                      : ((m_state == TcpState::FinWait2 || m_state == TcpState::FinWait1)
                             ? TcpState::TimeWait
                             : m_state);
        needAck = true;
    }
    return needAck ? EmitControl(TcpFlags::kAck, nowMs, outReplySegment)
                   : fnd::Expected<std::size_t>{0U};
}

fnd::Expected<std::size_t>
BareMetalTcpConnection::BuildDataSegment(std::span<const std::uint8_t> appData, std::uint64_t nowMs,
                                         std::span<std::uint8_t> outSegment) noexcept
{
    if (m_state != TcpState::Established)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::InvalidState});
    }
    if (appData.size() > m_peerWindow)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::WouldBlock});
    }
    TcpSegment seg{};
    seg.srcPort = m_localPort;
    seg.dstPort = m_remotePort;
    seg.seqNum = m_sndNxt;
    seg.ackNum = m_rcvNxt;
    seg.flags = TcpFlags::kPsh | TcpFlags::kAck;
    seg.windowSize = AdvertisedWindow();
    seg.payload = appData;
    const auto len = EncodeSegment(m_localIp, m_remoteIp, seg, outSegment);
    if (len.has_value())
    {
        m_sndNxt += static_cast<std::uint32_t>(appData.size());
        m_lastTxMs = nowMs;
    }
    return len;
}

fnd::Expected<std::size_t>
BareMetalTcpConnection::InitiateClose(std::uint64_t nowMs,
                                      std::span<std::uint8_t> outFinSegment) noexcept
{
    if (m_state == TcpState::Established)
    {
        m_state = TcpState::FinWait1;
        return EmitControl(TcpFlags::kFin | TcpFlags::kAck, nowMs, outFinSegment);
    }
    if (m_state == TcpState::CloseWait)
    {
        m_state = TcpState::LastAck;
        return EmitControl(TcpFlags::kFin | TcpFlags::kAck, nowMs, outFinSegment);
    }
    return fnd::unexpected(fnd::Status{fnd::StatusCode::InvalidState});
}

bool BareMetalTcpConnection::NeedsRetransmit(std::uint64_t nowMs) const noexcept
{
    return (m_sndUna != m_sndNxt) && (nowMs >= m_lastTxMs + kRetransmitRtoMs);
}

} // namespace gbx::api::networking
