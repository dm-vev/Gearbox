/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   AiSyncBackend.cpp
 *
 * Streaming AI Assist CBOR completion client with chunk reassembly and SD history log.
 */

#include "gbx/Environment/CompanionSyncService/RssAiBackends.hpp"

#include "gbx/Api/Companion/BridgeFrameCodec.hpp"
#include "gbx/Api/Companion/CborMiniCodec.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"

namespace gbx::environment::companion_sync_service
{
namespace fnd = foundation;

fnd::Expected<std::size_t> AiSyncBackend::BuildCompleteRequestFrame(
    std::uint32_t seqId, std::uint64_t requestId, std::string_view prompt, std::string_view model,
    std::span<std::uint8_t> outFrame, std::string_view clientId) noexcept
{
    if (prompt.empty())
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::InvalidArgument});
    }
    std::array<std::uint8_t, 384U> cbor{};
    api::companion::CborWriter w{cbor};
    const bool ok = w.WriteMapHeader(clientId.empty() ? 4U : 5U).is_ok() &&
                    w.WriteText("op").is_ok() && w.WriteText("ai_complete").is_ok() &&
                    w.WriteText("request_id").is_ok() && w.WriteUInt(requestId).is_ok() &&
                    w.WriteText("prompt").is_ok() && w.WriteText(prompt).is_ok() &&
                    w.WriteText("model").is_ok() && w.WriteText(model).is_ok() &&
                    (clientId.empty() ||
                     (w.WriteText("client_request_id").is_ok() && w.WriteText(clientId).is_ok()));
    if (!ok)
    {
        return fnd::unexpected(w.GetStatus());
    }
    return api::companion::BridgeFrameCodec::Encode(api::companion::BridgeMessageType::OutboxPush,
                                                    seqId, w.WrittenSpan(), outFrame);
}

void AiSyncBackend::PushTurn(const AiChatTurn& turn) noexcept
{
    if (m_historyCount >= kMaxHistoryTurns)
    {
        for (std::size_t i = 1U; i < kMaxHistoryTurns; ++i)
        {
            m_history[i - 1U] = m_history[i];
        }
        m_historyCount = kMaxHistoryTurns - 1U;
    }
    m_history[m_historyCount++] = turn;
}

void AiSyncBackend::BeginStream(std::uint64_t requestId, std::string_view userPrompt) noexcept
{
    m_activeRequestId = requestId;
    m_expectedChunkIndex = 0U;
    m_streamComplete = false;
    m_activeReply.clear();
    AiChatTurn userTurn{requestId, false, {}};
    static_cast<void>(userTurn.text.assign(userPrompt.substr(0U, userTurn.text.capacity())));
    PushTurn(userTurn);
}

fnd::Status AiSyncBackend::IngestStreamChunk(const api::companion::AiChunkMessage& chunk) noexcept
{
    if (chunk.requestId != m_activeRequestId || chunk.chunkIndex != m_expectedChunkIndex)
    {
        return fnd::StatusCode::ProtocolError;
    }
    const std::size_t remain = m_activeReply.capacity() - m_activeReply.size();
    const std::string_view tok = chunk.tokenText.view();
    if (remain > 0U && !tok.empty())
    {
        static_cast<void>(m_activeReply.append(tok.substr(0U, remain)));
    }
    ++m_expectedChunkIndex;
    if (chunk.isFinal)
    {
        m_streamComplete = true;
        PushTurn(AiChatTurn{m_activeRequestId, true, m_activeReply});
    }
    return fnd::StatusCode::Ok;
}

fnd::Status AiSyncBackend::SaveHistory(ISyncFileStore& store, std::span<std::uint8_t> envelopeBuf,
                                       std::span<std::uint8_t> scratchBuf) const noexcept
{
    fnd::BinaryWriter w{scratchBuf};
    if (!w.WriteU32(static_cast<std::uint32_t>(m_historyCount)).is_ok())
    {
        return w.GetStatus();
    }
    for (std::size_t i = 0U; i < m_historyCount; ++i)
    {
        if (!w.WriteU64(m_history[i].requestId).is_ok() ||
            !w.WriteU8(m_history[i].isAssistant ? 1U : 0U).is_ok() ||
            !w.WriteLengthPrefixedString(m_history[i].text.view()).is_ok())
        {
            return w.GetStatus();
        }
    }
    const auto sealed =
        fnd::CheckpointEnvelope::Seal(kHistoryMagic, kHistorySchema, w.WrittenSpan(), envelopeBuf);
    if (!sealed.has_value())
    {
        return sealed.error();
    }
    return store.WriteFileAtomic(kHistoryPath, {envelopeBuf.data(), *sealed});
}

fnd::Status AiSyncBackend::LoadHistory(ISyncFileStore& store,
                                       std::span<std::uint8_t> readBuf) noexcept
{
    const auto len = store.ReadFile(kHistoryPath, readBuf);
    if (!len.has_value())
    {
        return len.error();
    }
    const auto payload =
        fnd::CheckpointEnvelope::Verify(kHistoryMagic, kHistorySchema, {readBuf.data(), *len});
    if (!payload.has_value())
    {
        return payload.error();
    }
    fnd::BinaryReader r{*payload};
    const auto count = r.ReadU32();
    if (!count.has_value() || *count > kMaxHistoryTurns)
    {
        return fnd::StatusCode::CheckpointCorrupt;
    }
    std::array<AiChatTurn, kMaxHistoryTurns> staged{};
    for (std::uint32_t i = 0U; i < *count; ++i)
    {
        const auto reqId = r.ReadU64();
        const auto isAsst = r.ReadU8();
        const auto txt = r.ReadLengthPrefixedString();
        if (!reqId || !isAsst || !txt || *isAsst > 1U || !staged[i].text.assign(*txt))
        {
            return fnd::StatusCode::CheckpointCorrupt;
        }
        staged[i].requestId = *reqId;
        staged[i].isAssistant = (*isAsst == 1U);
    }
    m_history = staged;
    m_historyCount = *count;
    return fnd::StatusCode::Ok;
}

} // namespace gbx::environment::companion_sync_service
