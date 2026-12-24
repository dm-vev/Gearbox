#include "gbx/Applications/AiAssistant/AiSessionModel.hpp"

#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"

namespace gbx::apps::ai_assistant
{
namespace
{
using namespace gbx::foundation;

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
        return false;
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
        return false;
    if (apply)
    {
        out.promptId = id.value();
        out.queuedAtMs = ts.value();
    }
    return ReadStr(r, out.text, apply);
}
} // namespace

std::string_view AiSessionModel::ModelPresetTag(AiModelPreset preset) noexcept
{
    if (preset == AiModelPreset::FastLocal)
        return "local-fast";
    if (preset == AiModelPreset::BalancedCloud)
        return "cloud-balanced";
    return (preset == AiModelPreset::ReasoningCloud) ? "cloud-reasoning" : "unknown";
}

std::uint16_t AiSessionModel::EstimateTokens(std::string_view text) noexcept
{
    const std::size_t est = text.empty() ? 0U : ((text.size() + 3U) / 4U);
    return (est > 0xFFFFU) ? static_cast<std::uint16_t>(0xFFFFU) : static_cast<std::uint16_t>(est);
}

Status AiSessionModel::SetModelPreset(AiModelPreset preset) noexcept
{
    if (!IsValidPreset(static_cast<std::uint8_t>(preset)))
        return StatusCode::InvalidArgument;
    m_modelPreset = preset;
    return Status::ok();
}

Status AiSessionModel::SetSystemPromptTag(std::string_view tag) noexcept
{
    const std::string_view t = AsciiText::TrimWhitespace(tag);
    return (t.size() <= 63U && m_systemPromptTag.assign(t)) ? Status::ok()
                                                            : StatusCode::BufferTooSmall;
}

Status AiSessionModel::SetTokenBudget(std::uint32_t maxTokens) noexcept
{
    if (maxTokens == 0U)
        return StatusCode::InvalidArgument;
    m_tokenBudget = maxTokens;
    return Status::ok();
}

Expected<PromptSubmitResult> AiSessionModel::SubmitUserPrompt(std::string_view prompt,
                                                              std::uint64_t timestampMs) noexcept
{
    const std::string_view t = AsciiText::TrimWhitespace(prompt);
    if (t.empty())
        return unexpected(Status{StatusCode::InvalidArgument});
    if (!m_online)
    {
        if (t.size() > 159U)
            return unexpected(Status{StatusCode::BufferTooSmall});
        if (m_queueCount >= kMaxQueuedPrompts)
            return unexpected(Status{StatusCode::QueueFull});
        QueuedPrompt item{m_nextPromptId++, timestampMs, {}};
        if (!item.text.assign(t))
            return unexpected(Status{StatusCode::BufferTooSmall});
        m_promptQueue[m_queueCount++] = item;
        return PromptSubmitResult{item.promptId, true};
    }
    if (m_streaming)
        return unexpected(Status{StatusCode::Busy});
    if (t.size() > 191U)
        return unexpected(Status{StatusCode::BufferTooSmall});
    const std::uint16_t tokens = EstimateTokens(t);
    if (tokens > RemainingTokens())
        return unexpected(Status{StatusCode::QuotaExceeded});
    AiTurn turn{0U, AiRole::User, AiTurnState::Complete, tokens, timestampMs, {}};
    if (!turn.text.assign(t))
        return unexpected(Status{StatusCode::BufferTooSmall});
    m_usedTokens += tokens;
    return PromptSubmitResult{PushTurn(turn), false};
}

Expected<std::uint32_t> AiSessionModel::BeginAssistantStream(std::uint64_t timestampMs) noexcept
{
    if (m_streaming)
        return unexpected(Status{StatusCode::Busy});
    const std::uint32_t id =
        PushTurn(AiTurn{0U, AiRole::Assistant, AiTurnState::Streaming, 0U, timestampMs, {}});
    m_activeStreamSlot = (m_turnHead + m_turnCount - 1U) % kMaxTurns;
    m_streaming = true;
    return id;
}

Status AiSessionModel::AppendStreamChunk(std::string_view chunk, std::uint16_t chunkTokens) noexcept
{
    if (!m_streaming)
        return StatusCode::InvalidState;
    if (chunkTokens > RemainingTokens())
        return StatusCode::QuotaExceeded;
    AiTurn& turn = m_turns[m_activeStreamSlot];
    if (chunk.size() > (191U - turn.text.size()) || (!chunk.empty() && !turn.text.append(chunk)))
        return StatusCode::BufferTooSmall;
    const std::uint32_t nextTokens = static_cast<std::uint32_t>(turn.tokenEstimate) + chunkTokens;
    turn.tokenEstimate =
        (nextTokens > 0xFFFFU) ? static_cast<std::uint16_t>(0xFFFFU) : static_cast<std::uint16_t>(nextTokens);
    m_usedTokens += chunkTokens;
    return Status::ok();
}

Status AiSessionModel::EndActiveStream(AiTurnState state) noexcept
{
    if (!m_streaming)
        return StatusCode::InvalidState;
    m_turns[m_activeStreamSlot].state = state;
    m_streaming = false;
    return Status::ok();
}

Status AiSessionModel::FinishAssistantStream() noexcept
{
    return EndActiveStream(AiTurnState::Complete);
}

Status AiSessionModel::CancelActiveStream() noexcept
{
    return EndActiveStream(AiTurnState::Canceled);
}

Status AiSessionModel::DrainNextQueuedPrompt(QueuedPrompt* outPrompt) noexcept
{
    if (m_queueCount == 0U)
        return StatusCode::QueueEmpty;
    if (outPrompt != nullptr)
        *outPrompt = m_promptQueue[0U];
    for (std::size_t i = 1U; i < m_queueCount; ++i)
        m_promptQueue[i - 1U] = m_promptQueue[i];
    --m_queueCount;
    return Status::ok();
}

void AiSessionModel::ClearSession() noexcept
{
    m_turnHead = m_turnCount = m_queueCount = m_activeStreamSlot = 0U;
    m_usedTokens = 0U;
    m_streaming = false;
}

std::uint32_t AiSessionModel::PushTurn(const AiTurn& turn) noexcept
{
    AiTurn copy = turn;
    copy.turnId = m_nextTurnId++;
    m_turns[(m_turnHead + m_turnCount) % kMaxTurns] = copy;
    if (m_turnCount < kMaxTurns)
        ++m_turnCount;
    else
        m_turnHead = (m_turnHead + 1U) % kMaxTurns;
    return copy.turnId;
}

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
        ok = WriteTurn(w, m_turns[RingSlot(i)]);
    ok = ok && w.WriteU16(static_cast<std::uint16_t>(m_queueCount)).is_ok();
    for (std::size_t i = 0U; i < m_queueCount && ok; ++i)
        ok = WritePrompt(w, m_promptQueue[i]);
    if (!ok)
        return unexpected(w.GetStatus().is_ok() ? Status{StatusCode::BufferTooSmall}
                                                : w.GetStatus());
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
        return StatusCode::MalformedPayload;
    const auto budget = r.ReadU32();
    const auto used = r.ReadU32();
    const auto online = r.ReadU8();
    const auto streaming = r.ReadU8();
    const auto nextTurn = r.ReadU32();
    const auto nextPrompt = r.ReadU32();
    const auto tCount = r.ReadU16();
    if (!budget.has_value() || !used.has_value() || !online.has_value() || !streaming.has_value() ||
        !nextTurn.has_value() || !nextPrompt.has_value() || !tCount.has_value() ||
        budget.value() == 0U || online.value() > 1U || streaming.value() > 1U ||
        nextTurn.value() == 0U || nextPrompt.value() == 0U || tCount.value() > kMaxTurns ||
        (streaming.value() == 1U && tCount.value() == 0U))
        return StatusCode::MalformedPayload;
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
        if (!ReadTurn(r, apply ? m_turns[i] : sTurn, apply))
            return StatusCode::MalformedPayload;
    const auto qCount = r.ReadU16();
    if (!qCount.has_value() || qCount.value() > kMaxQueuedPrompts)
        return StatusCode::MalformedPayload;
    m_queueCount = apply ? qCount.value() : m_queueCount;
    QueuedPrompt sQ{};
    for (std::size_t i = 0U; i < qCount.value(); ++i)
        if (!ReadPrompt(r, apply ? m_promptQueue[i] : sQ, apply))
            return StatusCode::MalformedPayload;
    return r.IsAtEnd() ? Status::ok() : StatusCode::MalformedPayload;
}

Status AiSessionModel::RestoreCheckpoint(std::span<const std::uint8_t> envelope) noexcept
{
    const auto payload =
        CheckpointEnvelope::Verify(kCheckpointMagic, kCheckpointSchemaVersion, envelope);
    if (!payload.has_value())
        return payload.error();
    const Status valid = DecodePayload(payload.value(), false);
    return valid.is_ok() ? DecodePayload(payload.value(), true) : valid;
}

} // namespace gbx::apps::ai_assistant
