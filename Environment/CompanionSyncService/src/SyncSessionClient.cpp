/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   SyncSessionClient.cpp
 *
 * Zero-heap gearbox-bridge sync session client: strict CBOR/JSON ACK checks,
 * caller-supplied 4096 B frame buffers, and multi-frame inbound drain.
 */
#include "gbx/Environment/CompanionSyncService/SyncSessionClient.hpp"

#include <cstring>

#include "gbx/Api/Companion/CborMiniCodec.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"

namespace gbx::environment::companion_sync_service
{
namespace
{

namespace fnd = foundation;
using namespace api::companion;

[[nodiscard]] bool IsCborMap(std::span<const std::uint8_t> p) noexcept
{
    return !p.empty() && ((p[0] >= 0xA0U && p[0] <= 0xBBU) || p[0] == 0xBFU);
}

[[nodiscard]] bool IsFatal(fnd::StatusCode c) noexcept
{
    return c == fnd::StatusCode::DeviceOffline || c == fnd::StatusCode::ConnectionReset ||
           c == fnd::StatusCode::PeerClosed;
}

[[nodiscard]] bool IsDataType(BridgeMessageType t) noexcept
{
    return t == BridgeMessageType::TelegramDigest || t == BridgeMessageType::MailDigest ||
           t == BridgeMessageType::RssItem || t == BridgeMessageType::AiChunk;
}

[[nodiscard]] bool IsTerminalType(BridgeMessageType t) noexcept
{
    return t == BridgeMessageType::OutboxAck || t == BridgeMessageType::Pong ||
           t == BridgeMessageType::HelloAck;
}

[[nodiscard]] bool IsCborAckOk(std::span<const std::uint8_t> payload) noexcept
{
    CborReader r{payload};
    const auto pairs = r.ReadMapHeader();
    if (!pairs.has_value())
    {
        return false;
    }
    bool sawOk = false;
    for (std::size_t i = 0U; i < *pairs; ++i)
    {
        const auto k = r.ReadText();
        if (!k.has_value())
        {
            return false;
        }
        if (*k == "ok")
        {
            const auto v = r.ReadBool();
            if (!v.has_value() || !*v)
            {
                return false;
            }
            sawOk = true;
        }
        else if (!r.SkipValue().is_ok())
        {
            return false;
        }
    }
    return r.IsAtEnd() && sawOk;
}

template <typename MsgT, auto DecodeFn>
[[nodiscard]] fnd::Status DecodeInto(std::span<const std::uint8_t> payload, MsgT& out) noexcept
{
    const auto d = DecodeFn(payload);
    if (!d.has_value())
    {
        return d.error();
    }
    out = *d;
    return fnd::Status::ok();
}

[[nodiscard]] fnd::Status DecodeDataFrame(const BridgeFrame& f, InboundBridgeMessage& out) noexcept
{
    out.msgType = f.msgType;
    out.seqId = f.seqId;
    switch (f.msgType)
    {
    case BridgeMessageType::TelegramDigest:
        return DecodeInto<TelegramDigestMessage, &BridgeMessageCodec::DecodeTelegramDigest>(
            f.payload, out.telegram);
    case BridgeMessageType::MailDigest:
        return DecodeInto<MailDigestMessage, &BridgeMessageCodec::DecodeMailDigest>(f.payload,
                                                                                    out.mail);
    case BridgeMessageType::RssItem:
        return DecodeInto<RssItemMessage, &BridgeMessageCodec::DecodeRssItem>(f.payload, out.rss);
    case BridgeMessageType::AiChunk:
        return DecodeInto<AiChunkMessage, &BridgeMessageCodec::DecodeAiChunk>(f.payload,
                                                                              out.aiChunk);
    default:
        return fnd::StatusCode::MalformedPayload;
    }
}

void DispatchToSink(const InboundBridgeMessage& m, ISyncInboundSink& sink) noexcept
{
    switch (m.msgType)
    {
    case BridgeMessageType::TelegramDigest:
        sink.OnTelegramDigest(m.telegram);
        break;
    case BridgeMessageType::MailDigest:
        sink.OnMailDigest(m.mail);
        break;
    case BridgeMessageType::RssItem:
        sink.OnRssItem(m.rss);
        break;
    case BridgeMessageType::AiChunk:
        sink.OnAiChunk(m.aiChunk);
        break;
    default:
        break;
    }
}

} // namespace

bool SyncSessionClient::IsAckOk(std::span<const std::uint8_t> ackPayload) noexcept
{
    if (ackPayload.empty())
    {
        return false;
    }
    return IsCborMap(ackPayload) ? IsCborAckOk(ackPayload) : detail::IsJsonAckOk(ackPayload);
}

fnd::Expected<BridgeFrame>
SyncSessionClient::TransactFrame(BridgeMessageType msgType, std::uint32_t seqId,
                                 std::span<const std::uint8_t> payload) noexcept
{
    const auto tx = TxBuf();
    const auto frameLen = BridgeFrameCodec::Encode(msgType, seqId, payload, tx);
    if (!frameLen.has_value())
    {
        return fnd::unexpected(frameLen.error());
    }
    if (const auto st = m_transport.Send(tx.subspan(0U, *frameLen)); !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    return DrainResponseFrames(kDefaultMaxDrainFrames, m_inboundSink, false);
}

fnd::Expected<BridgeFrame> SyncSessionClient::DrainResponseFrames(std::size_t maxFrames,
                                                                  ISyncInboundSink* sink,
                                                                  bool stopOnFinalAiChunk) noexcept
{
    m_lastDrainedDataFrames = 0U;
    const auto rx = RxBuf();
    for (std::size_t i = 0U; i < maxFrames; ++i)
    {
        const auto rxLen = m_transport.Receive(rx);
        if (!rxLen.has_value())
        {
            return fnd::unexpected(rxLen.error());
        }
        const auto frame = BridgeFrameCodec::Decode(rx.subspan(0U, *rxLen));
        if (!frame.has_value())
        {
            return fnd::unexpected(frame.error());
        }
        if (IsTerminalType(frame->msgType))
        {
            return *frame;
        }
        if (!IsDataType(frame->msgType))
        {
            return fnd::unexpected(fnd::Status{fnd::StatusCode::ProtocolError});
        }
        InboundBridgeMessage decoded{};
        if (const auto st = DecodeDataFrame(*frame, decoded); !st.is_ok())
        {
            return fnd::unexpected(st);
        }
        ++m_lastDrainedDataFrames;
        if (sink != nullptr)
        {
            DispatchToSink(decoded, *sink);
        }
        if (stopOnFinalAiChunk && frame->msgType == BridgeMessageType::AiChunk &&
            decoded.aiChunk.isFinal)
        {
            return *frame;
        }
    }
    return fnd::unexpected(fnd::Status{fnd::StatusCode::QuotaExceeded});
}

fnd::Status SyncSessionClient::HandshakeHello(std::string_view bearerToken,
                                              std::uint64_t nowMs) noexcept
{
    CborWriter w{ScratchBuf()};
    if (!w.WriteMapHeader(1U).is_ok() || !w.WriteText("token").is_ok() ||
        !w.WriteText(bearerToken).is_ok())
    {
        return w.GetStatus();
    }
    const std::uint32_t seqId = AllocateSeqId();
    const auto ack = TransactFrame(BridgeMessageType::Hello, seqId, w.WrittenSpan());
    if (!ack.has_value())
    {
        return ack.error();
    }
    if (ack->msgType != BridgeMessageType::HelloAck || ack->seqId != seqId)
    {
        m_authenticated = false;
        return fnd::StatusCode::AuthenticationFailed;
    }
    m_authenticated = true;
    m_lastAckedSeqId = seqId;
    return (m_fsm.State() == BurstSyncState::Connecting) ? m_fsm.OnConnected(nowMs)
                                                         : fnd::Status::ok();
}

fnd::Status SyncSessionClient::SendPing(std::uint64_t nowMs) noexcept
{
    if (!m_authenticated)
    {
        return fnd::StatusCode::AuthenticationFailed;
    }
    fnd::BinaryWriter w{ScratchBuf()};
    if (const auto st = w.WriteU64(nowMs); !st.is_ok())
    {
        return st;
    }
    const auto ping = w.WrittenSpan();
    const std::uint32_t seqId = AllocateSeqId();
    const auto pong = TransactFrame(BridgeMessageType::Ping, seqId, ping);
    if (!pong.has_value())
    {
        return pong.error();
    }
    if (pong->msgType != BridgeMessageType::Pong || pong->seqId != seqId ||
        pong->payload.size() != ping.size() ||
        std::memcmp(pong->payload.data(), ping.data(), ping.size()) != 0)
    {
        return fnd::StatusCode::ProtocolError;
    }
    m_lastAckedSeqId = seqId;
    return fnd::Status::ok();
}

fnd::Expected<std::size_t> SyncSessionClient::FlushOutbox(std::uint64_t nowMs) noexcept
{
    if (!m_authenticated)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::AuthenticationFailed});
    }
    std::size_t flushed = 0U;
    while (const OutboxEntry* entry = m_fsm.NextPendingToFlush(nowMs))
    {
        const std::uint64_t id = entry->id;
        const std::uint32_t seqId = AllocateSeqId();
        const auto ack = TransactFrame(BridgeMessageType::OutboxPush, seqId, entry->PayloadSpan());
        if (!ack.has_value())
        {
            const auto failSt = m_fsm.OnItemFailed(id, nowMs);
            if (!failSt.is_ok() || IsFatal(ack.error().code()))
            {
                return flushed;
            }
            continue;
        }
        if (ack->msgType != BridgeMessageType::OutboxAck || ack->seqId != seqId ||
            !IsAckOk(ack->payload))
        {
            if (const auto st = m_fsm.OnItemFailed(id, nowMs); !st.is_ok())
            {
                return fnd::unexpected(st);
            }
            continue;
        }
        if (const auto st = m_fsm.OnItemAcked(id, nowMs); !st.is_ok())
        {
            return fnd::unexpected(st);
        }
        m_lastAckedSeqId = seqId;
        ++flushed;
    }
    if (m_fsm.State() == BurstSyncState::Flushing)
    {
        if (const auto st = m_fsm.CompleteFlushIfEmpty(nowMs); !st.is_ok())
        {
            return fnd::unexpected(st);
        }
    }
    return flushed;
}

fnd::Status SyncSessionClient::IngestInboundFrame(std::span<const std::uint8_t> rawFrame,
                                                  TelegramDigestMessage& outDigest) noexcept
{
    InboundBridgeMessage msg{};
    const auto st = IngestInboundFrame(rawFrame, msg);
    if (!st.is_ok())
    {
        return st;
    }
    if (msg.msgType != BridgeMessageType::TelegramDigest)
    {
        return fnd::StatusCode::MalformedPayload;
    }
    outDigest = msg.telegram;
    return fnd::Status::ok();
}

fnd::Status SyncSessionClient::IngestInboundFrame(std::span<const std::uint8_t> rawFrame,
                                                  InboundBridgeMessage& outMessage) noexcept
{
    const auto frame = BridgeFrameCodec::Decode(rawFrame);
    return frame.has_value() ? DecodeDataFrame(*frame, outMessage) : frame.error();
}

fnd::Status SyncSessionClient::IngestInboundFrame(std::span<const std::uint8_t> rawFrame,
                                                  ISyncInboundSink& sink) noexcept
{
    InboundBridgeMessage msg{};
    const auto st = IngestInboundFrame(rawFrame, msg);
    if (st.is_ok())
    {
        DispatchToSink(msg, sink);
    }
    return st;
}

} // namespace gbx::environment::companion_sync_service
