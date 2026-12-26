/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   SyncSessionClient.cpp
 *
 * Implementation of the zero-heap gearbox-bridge sync session client handling
 * HELLO auth, PING/PONG checks, outbox flushing, and inbound digest decoding.
 */
#include "gbx/Environment/CompanionSyncService/SyncSessionClient.hpp"

#include <cstring>

#include "gbx/Api/Companion/CborMiniCodec.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"

namespace gbx::environment::companion_sync_service
{
namespace
{

using api::companion::BridgeFrame;
using api::companion::BridgeFrameCodec;
using api::companion::BridgeMessageCodec;
using api::companion::BridgeMessageType;
using api::companion::CborReader;
using api::companion::CborWriter;
using api::companion::TelegramDigestMessage;

[[nodiscard]] bool IsCborMapPrefix(std::span<const std::uint8_t> payload) noexcept
{
    return !payload.empty() &&
           ((payload[0] >= 0xA0U && payload[0] <= 0xBBU) || payload[0] == 0xBFU);
}

[[nodiscard]] bool IsFatalTransportError(foundation::StatusCode code) noexcept
{
    return code == foundation::StatusCode::DeviceOffline ||
           code == foundation::StatusCode::ConnectionReset ||
           code == foundation::StatusCode::PeerClosed;
}

} // namespace

SyncSessionClient::SyncSessionClient(ISyncTransport& transport, BurstSyncFsm& fsm) noexcept
    : m_transport(transport)
    , m_fsm(fsm)
{
}

std::uint32_t SyncSessionClient::AllocateSeqId() noexcept
{
    const std::uint32_t id = m_nextSeqId;
    // Skip sequence id 0 so callers can distinguish unset IDs from valid ones.
    m_nextSeqId = (m_nextSeqId == 0xFFFFFFFFU) ? 1U : (m_nextSeqId + 1U);
    return id;
}

foundation::Expected<BridgeFrame>
SyncSessionClient::TransactFrame(BridgeMessageType msgType, std::uint32_t seqId,
                                 std::span<const std::uint8_t> payload) noexcept
{
    const auto frameLen = BridgeFrameCodec::Encode(msgType, seqId, payload, m_txBuffer);
    if (!frameLen.has_value())
    {
        return foundation::unexpected(frameLen.error());
    }
    if (const auto sendSt = m_transport.Send(std::span{m_txBuffer.data(), frameLen.value()});
        !sendSt.is_ok())
    {
        return foundation::unexpected(sendSt);
    }
    const auto rxLen = m_transport.Receive(m_rxBuffer);
    if (!rxLen.has_value())
    {
        return foundation::unexpected(rxLen.error());
    }
    return BridgeFrameCodec::Decode(std::span{m_rxBuffer.data(), rxLen.value()});
}

bool SyncSessionClient::IsAckOk(std::span<const std::uint8_t> ackPayload) noexcept
{
    // Non-map ACKs are treated as legacy empty confirmations.
    if (!IsCborMapPrefix(ackPayload))
    {
        return true;
    }
    CborReader reader{ackPayload};
    const auto pairs = reader.ReadMapHeader();
    if (!pairs.has_value())
    {
        return false;
    }
    for (std::size_t i = 0U; i < pairs.value(); ++i)
    {
        const auto key = reader.ReadText();
        if (!key.has_value())
        {
            return false;
        }
        if (key.value() == "ok")
        {
            const auto okVal = reader.ReadBool();
            return okVal.has_value() && okVal.value();
        }
        if (const auto st = reader.SkipValue(); !st.is_ok())
        {
            return false;
        }
    }
    return true;
}

foundation::Status SyncSessionClient::HandshakeHello(std::string_view bearerToken,
                                                     std::uint64_t nowMs) noexcept
{
    CborWriter writer{m_cborBuffer};
    if (const auto st = writer.WriteMapHeader(1U); !st.is_ok())
    {
        return st;
    }
    if (const auto st = writer.WriteText("token"); !st.is_ok())
    {
        return st;
    }
    if (const auto st = writer.WriteText(bearerToken); !st.is_ok())
    {
        return st;
    }
    const std::uint32_t seqId = AllocateSeqId();
    const auto ack = TransactFrame(BridgeMessageType::Hello, seqId, writer.WrittenSpan());
    if (!ack.has_value())
    {
        return ack.error();
    }
    if (ack.value().msgType != BridgeMessageType::HelloAck || ack.value().seqId != seqId)
    {
        m_authenticated = false;
        return foundation::StatusCode::AuthenticationFailed;
    }
    m_authenticated = true;
    m_lastAckedSeqId = seqId;
    if (m_fsm.State() == BurstSyncState::Connecting)
    {
        return m_fsm.OnConnected(nowMs);
    }
    return foundation::Status::ok();
}

foundation::Status SyncSessionClient::SendPing(std::uint64_t nowMs) noexcept
{
    if (!m_authenticated)
    {
        return foundation::StatusCode::AuthenticationFailed;
    }
    foundation::BinaryWriter writer{m_cborBuffer};
    if (const auto st = writer.WriteU64(nowMs); !st.is_ok())
    {
        return st;
    }
    const std::span<const std::uint8_t> pingPayload = writer.WrittenSpan();
    const std::uint32_t seqId = AllocateSeqId();
    const auto pong = TransactFrame(BridgeMessageType::Ping, seqId, pingPayload);
    if (!pong.has_value())
    {
        return pong.error();
    }
    if (pong.value().msgType != BridgeMessageType::Pong || pong.value().seqId != seqId ||
        pong.value().payload.size() != pingPayload.size() ||
        std::memcmp(pong.value().payload.data(), pingPayload.data(), pingPayload.size()) != 0)
    {
        return foundation::StatusCode::ProtocolError;
    }
    m_lastAckedSeqId = seqId;
    return foundation::Status::ok();
}

foundation::Expected<std::size_t> SyncSessionClient::FlushOutbox(std::uint64_t nowMs) noexcept
{
    if (!m_authenticated)
    {
        return foundation::unexpected(
            foundation::Status{foundation::StatusCode::AuthenticationFailed});
    }
    std::size_t flushed = 0U;
    while (const OutboxEntry* entry = m_fsm.NextPendingToFlush(nowMs))
    {
        const std::uint64_t entryId = entry->id;
        const std::uint32_t seqId = AllocateSeqId();
        const auto ack = TransactFrame(BridgeMessageType::OutboxPush, seqId, entry->PayloadSpan());
        if (!ack.has_value())
        {
            const auto failSt = m_fsm.OnItemFailed(entryId, nowMs);
            if (!failSt.is_ok() || IsFatalTransportError(ack.error().code()))
            {
                return flushed;
            }
            continue;
        }
        if (ack.value().msgType != BridgeMessageType::OutboxAck || ack.value().seqId != seqId ||
            !IsAckOk(ack.value().payload))
        {
            if (const auto failSt = m_fsm.OnItemFailed(entryId, nowMs); !failSt.is_ok())
            {
                return foundation::unexpected(failSt);
            }
            continue;
        }
        if (const auto ackSt = m_fsm.OnItemAcked(entryId, nowMs); !ackSt.is_ok())
        {
            return foundation::unexpected(ackSt);
        }
        m_lastAckedSeqId = seqId;
        flushed += 1U;
    }
    if (m_fsm.State() == BurstSyncState::Flushing)
    {
        const auto doneSt = m_fsm.CompleteFlushIfEmpty(nowMs);
        if (!doneSt.is_ok())
        {
            return foundation::unexpected(doneSt);
        }
    }
    return flushed;
}

foundation::Status SyncSessionClient::IngestInboundFrame(std::span<const std::uint8_t> rawFrame,
                                                         TelegramDigestMessage& outDigest) noexcept
{
    const auto frame = BridgeFrameCodec::Decode(rawFrame);
    if (!frame.has_value())
    {
        return frame.error();
    }
    if (frame.value().msgType != BridgeMessageType::TelegramDigest)
    {
        return foundation::StatusCode::MalformedPayload;
    }
    const auto decoded = BridgeMessageCodec::DecodeTelegramDigest(frame.value().payload);
    if (!decoded.has_value())
    {
        return decoded.error();
    }
    outDigest = decoded.value();
    return foundation::Status::ok();
}

void SyncSessionClient::Reset() noexcept
{
    m_authenticated = false;
    m_nextSeqId = 1U;
    m_lastAckedSeqId = 0U;
}

} // namespace gbx::environment::companion_sync_service
