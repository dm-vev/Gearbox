/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckBridgeSyncCodec.cpp
 *
 * Stateless IPv4, Base64 SPKI SHA-256 pin decoder, tagged outbox framing,
 * and inbound TLS 1.3 handshake/record (`OUTBOX_ACK`/`PONG`) processing for
 * `TDeckBridgeSyncPump`.
 */

#include "TDeckBridgeSyncPump.hpp"

#include <algorithm>
#include <array>

#include "gbx/Foundation/BinaryWriter.hpp"

namespace gbx::system_image
{
namespace
{

namespace fnd = gbx::foundation;
namespace cmp = gbx::api::companion;
namespace net = gbx::api::networking;
namespace sync_svc = gbx::environment::companion_sync_service;

[[nodiscard]] int DecodeBase64Char(char c) noexcept
{
    if (c >= 'A' && c <= 'Z')
    {
        return c - 'A';
    }
    if (c >= 'a' && c <= 'z')
    {
        return (c - 'a') + 26;
    }
    if (c >= '0' && c <= '9')
    {
        return (c - '0') + 52;
    }
    return (c == '+') ? 62 : ((c == '/') ? 63 : -1);
}

} // namespace

bool TDeckBridgeSyncPump::ParseIpv4(std::string_view text, net::Ipv4Address& outIp) noexcept
{
    std::array<std::uint8_t, 4U> octets{};
    std::size_t idx = 0U;
    std::uint32_t val = 0U;
    bool hasDigit = false;
    for (const char c : text)
    {
        if (c >= '0' && c <= '9')
        {
            hasDigit = true;
            val = (val * 10U) + static_cast<std::uint32_t>(c - '0');
            if (val > 255U)
            {
                return false;
            }
        }
        else if (c == '.' && hasDigit && idx < 3U)
        {
            octets[idx++] = static_cast<std::uint8_t>(val);
            val = 0U;
            hasDigit = false;
        }
        else
        {
            return false;
        }
    }
    octets[3] = static_cast<std::uint8_t>(val);
    outIp = net::Ipv4Address{octets[0], octets[1], octets[2], octets[3]};
    return hasDigit && (idx == 3U);
}

bool TDeckBridgeSyncPump::DecodeSpkiPinBase64(std::string_view b64,
                                              net::SpkiSha256Digest& outDigest) noexcept
{
    if (b64.size() != 44U || b64[43] != '=')
    {
        return false;
    }
    std::size_t outPos = 0U;
    for (std::size_t i = 0U; i < b64.size(); i += 4U)
    {
        const int a = DecodeBase64Char(b64[i]);
        const int b = DecodeBase64Char(b64[i + 1U]);
        const int c = (b64[i + 2U] == '=') ? 0 : DecodeBase64Char(b64[i + 2U]);
        const int d = (b64[i + 3U] == '=') ? 0 : DecodeBase64Char(b64[i + 3U]);
        if (a < 0 || b < 0 || c < 0 || d < 0)
        {
            return false;
        }
        const std::uint32_t t =
            (static_cast<std::uint32_t>(a) << 18U) | (static_cast<std::uint32_t>(b) << 12U) |
            (static_cast<std::uint32_t>(c) << 6U) | static_cast<std::uint32_t>(d);
        const std::array<std::uint8_t, 3U> tri{static_cast<std::uint8_t>((t >> 16U) & 0xFFU),
                                               static_cast<std::uint8_t>((t >> 8U) & 0xFFU),
                                               static_cast<std::uint8_t>(t & 0xFFU)};
        const std::size_t emit = (b64[i + 2U] == '=') ? 1U : ((b64[i + 3U] == '=') ? 2U : 3U);
        for (std::size_t k = 0U; k < emit && outPos < outDigest.size(); ++k)
        {
            outDigest[outPos++] = tri[k];
        }
    }
    return outPos == outDigest.size();
}

fnd::Status TDeckBridgeSyncPump::ProcessTlsServerFlight(
    std::span<const std::uint8_t> serverFlightRecords,
    std::span<const std::uint8_t> /*serverFinishedMsg*/, const net::Tls13PeerCertInfo& /*peerCert*/,
    std::uint64_t utcEpochSeconds, bool clockSynced, std::uint64_t nowMs) noexcept
{
    if (m_psramScratch.size() < kMinPsramScratchBytes)
    {
        return fnd::StatusCode::BufferTooSmall;
    }
    // Disjoint PSRAM slices inside the 16 KiB scratch buffer (after 8 KiB TCP RX ring).
    auto clientFinishedBuf = m_psramScratch.subspan(kTcpRxRingBytes + 256U, 512U);
    auto tcpOut = m_psramScratch.subspan(kTcpRxRingBytes + 768U, 1024U);
    auto plaintextScratch = m_psramScratch.subspan(kTcpRxRingBytes + 1792U, 2048U);
    auto hsReasmBuf = m_psramScratch.subspan(kTcpRxRingBytes + 3840U, 4352U);
    const auto finLen = m_tlsHandshake.ProcessServerFlight(
        serverFlightRecords, m_pinValidator, utcEpochSeconds, clockSynced, false, plaintextScratch,
        hsReasmBuf, clientFinishedBuf, m_tlsRecord);
    if (!finLen.has_value())
    {
        m_bridgeConnected = false;
        m_tlsRecord.Wipe();
        return finLen.error();
    }
    const auto segLen =
        m_tcp.BuildDataSegment(clientFinishedBuf.subspan(0U, finLen.value()), nowMs, tcpOut);
    if (!segLen.has_value())
    {
        return segLen.error();
    }
    if (m_linkTx != nullptr)
    {
        if (const auto st = m_linkTx(m_linkTxCtx, tcpOut.subspan(0U, segLen.value())); !st.is_ok())
        {
            return st;
        }
    }
    m_bridgeConnected = m_tlsRecord.IsInitialized();
    (void)m_syncFsm.OnConnected(nowMs);
    return fnd::Status::ok();
}

fnd::Status TDeckBridgeSyncPump::ProcessInboundTcpPayload(std::span<const std::uint8_t> tcpPayload,
                                                          std::uint64_t nowMs) noexcept
{
    if (!m_tlsRecord.IsInitialized() || m_psramScratch.size() < kMinPsramScratchBytes)
    {
        return fnd::StatusCode::InvalidState;
    }
    auto plainOut = m_psramScratch.subspan(kTcpRxRingBytes + 1792U, 1024U);
    net::TlsContentType contentType = net::TlsContentType::Invalid;
    const auto plainLen = m_tlsRecord.OpenRecord(tcpPayload, contentType, plainOut);
    if (!plainLen.has_value())
    {
        return plainLen.error();
    }
    if (contentType != net::TlsContentType::ApplicationData)
    {
        return fnd::Status::ok();
    }
    const auto frame = cmp::BridgeFrameCodec::Decode(plainOut.subspan(0U, plainLen.value()));
    if (!frame.has_value())
    {
        return frame.error();
    }
    if (frame->msgType == cmp::BridgeMessageType::Pong)
    {
        return m_syncFsm.OnDeltasSynced(nowMs);
    }
    if (frame->msgType == cmp::BridgeMessageType::OutboxAck && m_inFlightEntryId != 0ULL)
    {
        const std::uint64_t ackId = m_inFlightEntryId;
        m_inFlightEntryId = 0ULL;
        return m_syncFsm.OnItemAcked(ackId, nowMs);
    }
    return fnd::Status::ok();
}

fnd::Status TDeckBridgeSyncPump::EnqueueTaggedPayload(sync_svc::OutboxEntryKind kind,
                                                      std::uint32_t tagA, std::uint32_t tagB,
                                                      std::string_view text,
                                                      std::uint64_t nowMs) noexcept
{
    std::array<std::uint8_t, sync_svc::OutboxEntry::kMaxPayloadBytes> buf{};
    fnd::BinaryWriter w{buf};
    if (!w.WriteU32(tagA).is_ok() || !w.WriteU32(tagB).is_ok())
    {
        return w.GetStatus();
    }
    const std::size_t copyLen = std::min(text.size(), buf.size() - w.BytesWritten());
    if (const auto st = w.WriteBytes(std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t*>(text.data()), copyLen));
        !st.is_ok())
    {
        return st;
    }
    const auto q = m_syncFsm.QueueOffline(
        kind, std::span<const std::uint8_t>(buf.data(), w.BytesWritten()), nowMs);
    return q.has_value() ? fnd::Status::ok() : q.error();
}

} // namespace gbx::system_image
