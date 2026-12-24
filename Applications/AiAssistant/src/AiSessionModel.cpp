#include "gbx/Applications/AiAssistant/AiSessionModel.hpp"

#include "gbx/Foundation/AsciiText.hpp"

namespace gbx::apps::ai_assistant
{
namespace
{
using namespace gbx::foundation;

[[nodiscard]] bool IsValidPreset(std::uint8_t raw) noexcept
{
    return raw <= static_cast<std::uint8_t>(AiModelPreset::ReasoningCloud);
}
} // namespace

std::string_view AiSessionModel::ModelPresetTag(AiModelPreset preset) noexcept
{
    if (preset == AiModelPreset::FastLocal)
    {
        return "local-fast";
    }
    if (preset == AiModelPreset::BalancedCloud)
    {
        return "cloud-balanced";
    }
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
    {
        return StatusCode::InvalidArgument;
    }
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
    {
        return StatusCode::InvalidArgument;
    }
    m_tokenBudget = maxTokens;
    return Status::ok();
}

Expected<PromptSubmitResult> AiSessionModel::SubmitUserPrompt(std::string_view prompt,
                                                              std::uint64_t timestampMs) noexcept
{
    const std::string_view t = AsciiText::TrimWhitespace(prompt);
    if (t.empty())
    {
        return unexpected(Status{StatusCode::InvalidArgument});
    }
    if (!m_online)
    {
        if (t.size() > 159U)
        {
            return unexpected(Status{StatusCode::BufferTooSmall});
        }
        if (m_queueCount >= kMaxQueuedPrompts)
        {
            return unexpected(Status{StatusCode::QueueFull});
        }
        QueuedPrompt item{m_nextPromptId++, timestampMs, {}};
        if (!item.text.assign(t))
        {
            return unexpected(Status{StatusCode::BufferTooSmall});
        }
        m_promptQueue[m_queueCount++] = item;
        return PromptSubmitResult{item.promptId, true};
    }
    if (m_streaming)
    {
        return unexpected(Status{StatusCode::Busy});
    }
    if (t.size() > 191U)
    {
        return unexpected(Status{StatusCode::BufferTooSmall});
    }
    const std::uint16_t tokens = EstimateTokens(t);
    if (tokens > RemainingTokens())
    {
        return unexpected(Status{StatusCode::QuotaExceeded});
    }
    AiTurn turn{0U, AiRole::User, AiTurnState::Complete, tokens, timestampMs, {}};
    if (!turn.text.assign(t))
    {
        return unexpected(Status{StatusCode::BufferTooSmall});
    }
    m_usedTokens += tokens;
    return PromptSubmitResult{PushTurn(turn), false};
}

Expected<std::uint32_t> AiSessionModel::BeginAssistantStream(std::uint64_t timestampMs) noexcept
{
    if (m_streaming)
    {
        return unexpected(Status{StatusCode::Busy});
    }
    const std::uint32_t id =
        PushTurn(AiTurn{0U, AiRole::Assistant, AiTurnState::Streaming, 0U, timestampMs, {}});
    m_activeStreamSlot = (m_turnHead + m_turnCount - 1U) % kMaxTurns;
    m_streaming = true;
    return id;
}

Status AiSessionModel::AppendStreamChunk(std::string_view chunk, std::uint16_t chunkTokens) noexcept
{
    if (!m_streaming)
    {
        return StatusCode::InvalidState;
    }
    if (chunkTokens > RemainingTokens())
    {
        return StatusCode::QuotaExceeded;
    }
    AiTurn& turn = m_turns[m_activeStreamSlot];
    if (chunk.size() > (191U - turn.text.size()) || (!chunk.empty() && !turn.text.append(chunk)))
    {
        return StatusCode::BufferTooSmall;
    }
    const std::uint32_t nextTokens = static_cast<std::uint32_t>(turn.tokenEstimate) + chunkTokens;
    turn.tokenEstimate = (nextTokens > 0xFFFFU) ? static_cast<std::uint16_t>(0xFFFFU)
                                                : static_cast<std::uint16_t>(nextTokens);
    m_usedTokens += chunkTokens;
    return Status::ok();
}

Status AiSessionModel::EndActiveStream(AiTurnState state) noexcept
{
    if (!m_streaming)
    {
        return StatusCode::InvalidState;
    }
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
    {
        return StatusCode::QueueEmpty;
    }
    if (outPrompt != nullptr)
    {
        *outPrompt = m_promptQueue[0U];
    }
    for (std::size_t i = 1U; i < m_queueCount; ++i)
    {
        m_promptQueue[i - 1U] = m_promptQueue[i];
    }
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
    {
        ++m_turnCount;
    }
    else
    {
        m_turnHead = (m_turnHead + 1U) % kMaxTurns;
    }
    return copy.turnId;
}

} // namespace gbx::apps::ai_assistant
