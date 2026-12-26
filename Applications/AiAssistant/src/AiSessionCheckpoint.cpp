/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   AiSessionCheckpoint.cpp
 *
 * Implements CRC-sealed checkpoint encoding and two-phase (validate then apply)
 * decoding for AiSessionModel, preserving existing session state on any error.
 */

#include "gbx/Applications/AiAssistant/AiSessionModel.hpp"

#include <array>

#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"

namespace gbx::apps::ai_assistant
{
using namespace gbx::foundation;
namespace
{
[[nodiscard]] bool IsValidPreset(std::uint8_t raw) noexcept
{
    return raw <= static_cast<std::uint8_t>(AiModelPreset::ReasoningCloud);
}
template <std::size_t Cap>
[[nodiscard]] bool ReadStr(BinaryReader& r, StaticString<Cap>& out, bool apply) noexcept
{
    const auto s = r.ReadLengthPrefixedString();
    return s.has_value() && s.value().size() <= Cap && (!apply || out.assign(s.value()));
}

[[nodiscard]] bool WriteTurn(BinaryWriter& w, const AiTurn& t) noexcept
{
    return w.WriteU32(t.turnId).is_ok() && w.WriteU8(static_cast<std::uint8_t>(t.role)).is_ok() &&
           w.WriteU8(static_cast<std::uint8_t>(t.state)).is_ok() &&
           w.WriteU16(t.tokenEstimate).is_ok() && w.WriteU64(t.timestampMs).is_ok() &&
           w.WriteLengthPrefixedString(t.text.view()).is_ok();
}

[[nodiscard]] bool ReadTurn(BinaryReader& r, AiTurn& out, bool apply) noexcept
{
    const auto id = r.ReadU32();
    const auto role = r.ReadU8();
    const auto state = r.ReadU8();
    const auto tokens = r.ReadU16();
    const auto ts = r.ReadU64();
    if (!id.has_value() || !role.has_value() || !state.has_value() || !tokens.has_value() ||
        !ts.has_value() || id.value() == 0U ||
        role.value() > static_cast<std::uint8_t>(AiRole::Assistant) ||
        state.value() > static_cast<std::uint8_t>(AiTurnState::Canceled))
    {
        return false;
    }
    if (apply)
    {
        out.turnId = id.value();
        out.role = static_cast<AiRole>(role.value());
        out.state = static_cast<AiTurnState>(state.value());
        out.tokenEstimate = tokens.value();
        out.timestampMs = ts.value();
    }
    return ReadStr(r, out.text, apply);
}

[[nodiscard]] bool WritePrompt(BinaryWriter& w, const QueuedPrompt& q) noexcept
{
    return w.WriteU32(q.promptId).is_ok() && w.WriteU64(q.queuedAtMs).is_ok() &&
           w.WriteLengthPrefixedString(q.text.view()).is_ok();
}

[[nodiscard]] bool ReadPrompt(BinaryReader& r, QueuedPrompt& out, bool apply) noexcept
{
    const auto id = r.ReadU32();
    const auto ts = r.ReadU64();
    if (!id.has_value() || !ts.has_value() || id.value() == 0U)
    {
        return false;
    }
    if (apply)
    {
        out.promptId = id.value();
        out.queuedAtMs = ts.value();
    }
    return ReadStr(r, out.text, apply);
}
} // namespace

Expected<std::size_t>
AiSessionModel::SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept
{
    std::array<std::uint8_t, kMaxPayloadBytes> payload{};
    BinaryWriter w{payload};
    bool ok = w.WriteU8(static_cast<std::uint8_t>(m_modelPreset)).is_ok() &&
              w.WriteLengthPrefixedString(m_systemPromptTag.view()).is_ok() &&
              w.WriteU32(m_tokenBudget).is_ok() && w.WriteU32(m_usedTokens).is_ok() &&
              w.WriteU8(m_online ? 1U : 0U).is_ok() && w.WriteU8(m_streaming ? 1U : 0U).is_ok() &&
              w.WriteU32(m_nextTurnId).is_ok() && w.WriteU32(m_nextPromptId).is_ok() &&
              w.WriteU16(static_cast<std::uint16_t>(m_turnCount)).is_ok();
    for (std::size_t i = 0U; i < m_turnCount && ok; ++i)
    {
        ok = WriteTurn(w, m_turns[RingSlot(i)]);
    }
    ok = ok && w.WriteU16(static_cast<std::uint16_t>(m_queueCount)).is_ok();
    for (std::size_t i = 0U; i < m_queueCount && ok; ++i)
    {
        ok = WritePrompt(w, m_promptQueue[i]);
    }
    if (!ok)
    {
        return unexpected(w.GetStatus().is_ok() ? Status{StatusCode::BufferTooSmall}
                                                : w.GetStatus());
    }
    return CheckpointEnvelope::Seal(kCheckpointMagic, kCheckpointSchemaVersion, w.WrittenSpan(),
                                    destination);
}

Status AiSessionModel::DecodePayload(std::span<const std::uint8_t> payload, bool apply) noexcept
{
    BinaryReader r{payload};
    const auto preset = r.ReadU8();
    StaticString<63U> sTag{};
    if (!preset.has_value() || !IsValidPreset(preset.value()) ||
        !ReadStr(r, apply ? m_systemPromptTag : sTag, apply))
    {
        return StatusCode::MalformedPayload;
    }
    const auto budget = r.ReadU32();
    const auto used = r.ReadU32();
    const auto online = r.ReadU8();
    const auto streaming = r.ReadU8();
    const auto nextTurn = r.ReadU32();
    const auto nextPrompt = r.ReadU32();
    const auto tCount = r.ReadU16();
    // Reject a streaming flag with zero turns because m_activeStreamSlot requires a valid slot.
    if (!budget.has_value() || !used.has_value() || !online.has_value() || !streaming.has_value() ||
        !nextTurn.has_value() || !nextPrompt.has_value() || !tCount.has_value() ||
        budget.value() == 0U || online.value() > 1U || streaming.value() > 1U ||
        nextTurn.value() == 0U || nextPrompt.value() == 0U || tCount.value() > kMaxTurns ||
        (streaming.value() == 1U && tCount.value() == 0U))
    {
        return StatusCode::MalformedPayload;
    }
    if (apply)
    {
        m_modelPreset = static_cast<AiModelPreset>(preset.value());
        m_tokenBudget = budget.value();
        m_usedTokens = used.value();
        m_online = (online.value() == 1U);
        m_streaming = (streaming.value() == 1U);
        m_nextTurnId = nextTurn.value();
        m_nextPromptId = nextPrompt.value();
        m_turnHead = 0U;
        m_turnCount = tCount.value();
        m_activeStreamSlot = (m_streaming && m_turnCount > 0U) ? (m_turnCount - 1U) : 0U;
    }
    AiTurn sTurn{};
    for (std::size_t i = 0U; i < tCount.value(); ++i)
    {
        if (!ReadTurn(r, apply ? m_turns[i] : sTurn, apply))
        {
            return StatusCode::MalformedPayload;
        }
    }
    const auto qCount = r.ReadU16();
    if (!qCount.has_value() || qCount.value() > kMaxQueuedPrompts)
    {
        return StatusCode::MalformedPayload;
    }
    m_queueCount = apply ? qCount.value() : m_queueCount;
    QueuedPrompt sQ{};
    for (std::size_t i = 0U; i < qCount.value(); ++i)
    {
        if (!ReadPrompt(r, apply ? m_promptQueue[i] : sQ, apply))
        {
            return StatusCode::MalformedPayload;
        }
    }
    return r.IsAtEnd() ? Status::ok() : StatusCode::MalformedPayload;
}

Status AiSessionModel::RestoreCheckpoint(std::span<const std::uint8_t> envelope) noexcept
{
    const auto payload =
        CheckpointEnvelope::Verify(kCheckpointMagic, kCheckpointSchemaVersion, envelope);
    if (!payload.has_value())
    {
        return payload.error();
    }
    // Two-phase decode: validate the entire payload into scratch storage before mutating state
    // so a truncated or malformed checkpoint never leaves the session partially overwritten.
    const Status valid = DecodePayload(payload.value(), false);
    return valid.is_ok() ? DecodePayload(payload.value(), true) : valid;
}

} // namespace gbx::apps::ai_assistant
