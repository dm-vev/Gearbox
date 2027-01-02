/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — API Kit (World1)
 * Module: GbxApiNetworking
 * File:   BareMetalTcpEngine.hpp
 *
 * RFC 9293 bare-metal TCP connection state machine with caller-supplied RX ring span.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Api/Networking/BareMetalNetif.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::networking
{

enum class TcpState : std::uint8_t
{
    Closed = 0U,
    Listen = 1U,
    SynSent = 2U,
    SynReceived = 3U,
    Established = 4U,
    FinWait1 = 5U,
    FinWait2 = 6U,
    CloseWait = 7U,
    LastAck = 8U,
    TimeWait = 9U,
};

struct TcpFlags
{
    static constexpr std::uint8_t kFin = 0x01U;
    static constexpr std::uint8_t kSyn = 0x02U;
    static constexpr std::uint8_t kRst = 0x04U;
    static constexpr std::uint8_t kPsh = 0x08U;
    static constexpr std::uint8_t kAck = 0x10U;
};

struct TcpSegment
{
    static constexpr std::size_t kMinHeaderBytes = 20U;

    std::uint16_t srcPort{0U};
    std::uint16_t dstPort{0U};
    std::uint32_t seqNum{0U};
    std::uint32_t ackNum{0U};
    std::uint8_t flags{0U};
    std::uint16_t windowSize{4096U};
    std::span<const std::uint8_t> payload{};
};

// Zero-heap RFC 9293 bare-metal TCP connection FSM backed by caller-supplied RX ring span
// (PSRAM-compatible on ESP32-S3 with zero static internal DRAM footprint).
class BareMetalTcpConnection
{
public:
    static constexpr std::uint64_t kRetransmitRtoMs = 1000ULL;

    BareMetalTcpConnection() noexcept = default;

    void AttachRxBuffer(std::span<std::uint8_t> rxRingBuffer) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    EncodeSegment(Ipv4Address srcIp, Ipv4Address dstIp, const TcpSegment& seg,
                  std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] static foundation::Expected<TcpSegment>
    DecodeSegment(Ipv4Address srcIp, Ipv4Address dstIp,
                  std::span<const std::uint8_t> bytes) noexcept;

    [[nodiscard]] foundation::Expected<std::size_t>
    InitiateConnect(Ipv4Address localIp, std::uint16_t localPort, Ipv4Address remoteIp,
                    std::uint16_t remotePort, std::uint32_t initialSeq, std::uint64_t nowMs,
                    std::span<std::uint8_t> outSynSegment) noexcept;

    void Listen(Ipv4Address localIp, std::uint16_t localPort, std::uint32_t initialSeq) noexcept;

    // Processes an incoming TCP segment and optionally emits a response segment into outReply.
    [[nodiscard]] foundation::Expected<std::size_t>
    HandleSegment(Ipv4Address srcIp, Ipv4Address dstIp, std::span<const std::uint8_t> rawSegment,
                  std::uint64_t nowMs, std::span<std::uint8_t> outReplySegment) noexcept;

    [[nodiscard]] foundation::Expected<std::size_t>
    BuildDataSegment(std::span<const std::uint8_t> appData, std::uint64_t nowMs,
                     std::span<std::uint8_t> outSegment) noexcept;

    [[nodiscard]] foundation::Expected<std::size_t>
    InitiateClose(std::uint64_t nowMs, std::span<std::uint8_t> outFinSegment) noexcept;

    [[nodiscard]] bool NeedsRetransmit(std::uint64_t nowMs) const noexcept;
    void Reset() noexcept
    {
        m_state = TcpState::Closed;
        m_sndUna = m_sndNxt = m_rcvNxt = 0U;
        m_lastTxMs = 0ULL;
        m_rxHead = m_rxCount = 0U;
    }
    [[nodiscard]] foundation::Expected<std::size_t>
    RetransmitSyn(std::uint64_t nowMs, std::span<std::uint8_t> outSynSegment) noexcept
    {
        if (m_state != TcpState::SynSent)
        {
            return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
        }
        const TcpSegment seg{m_localPort, m_remotePort,   m_sndUna,
                             0U,          TcpFlags::kSyn, AdvertisedWindow()};
        const auto len = EncodeSegment(m_localIp, m_remoteIp, seg, outSynSegment);
        if (len.has_value())
        {
            m_lastTxMs = nowMs;
        }
        return len;
    }
    [[nodiscard]] std::size_t ReadAvailable(std::span<std::uint8_t> dst) noexcept;

    [[nodiscard]] TcpState State() const noexcept { return m_state; }
    [[nodiscard]] std::size_t RxBufferedBytes() const noexcept { return m_rxCount; }
    [[nodiscard]] std::uint32_t SendNext() const noexcept { return m_sndNxt; }
    [[nodiscard]] std::uint32_t SendUnacked() const noexcept { return m_sndUna; }
    [[nodiscard]] std::uint32_t RecvNext() const noexcept { return m_rcvNxt; }

private:
    [[nodiscard]] foundation::Expected<std::size_t>
    EmitControl(std::uint8_t flags, std::uint64_t nowMs,
                std::span<std::uint8_t> outSegment) noexcept;
    void AppendRxBytes(std::span<const std::uint8_t> data) noexcept;
    [[nodiscard]] std::uint16_t AdvertisedWindow() const noexcept;

    TcpState m_state{TcpState::Closed};
    Ipv4Address m_localIp{};
    Ipv4Address m_remoteIp{};
    std::uint16_t m_localPort{0U};
    std::uint16_t m_remotePort{0U};
    std::uint32_t m_sndUna{0U};
    std::uint32_t m_sndNxt{0U};
    std::uint32_t m_rcvNxt{0U};
    std::uint16_t m_peerWindow{4096U};
    std::uint64_t m_lastTxMs{0ULL};
    std::span<std::uint8_t> m_rxBuf{};
    std::size_t m_rxHead{0U};
    std::size_t m_rxCount{0U};
};

} // namespace gbx::api::networking
