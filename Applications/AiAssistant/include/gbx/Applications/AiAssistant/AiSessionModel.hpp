/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   AiSessionModel.hpp
 *
 * Declares the zero-heap companion AI proxy session model with a bounded
 * conversation turn ring buffer, streaming chunk accumulation, token-budget
 * accounting, offline prompt queueing, and versioned checkpoint serialization.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::ai_assistant
{

/// Speaker role assigned to each recorded conversation turn.
enum class AiRole : std::uint8_t
{
    System = 0U,
    User = 1U,
    Assistant = 2U,
};

/// Selectable inference tier forwarded to the companion AI bridge.
enum class AiModelPreset : std::uint8_t
{
    FastLocal = 0U,
    BalancedCloud = 1U,
    ReasoningCloud = 2U,
};

/// Lifecycle state of an individual conversation turn.
enum class AiTurnState : std::uint8_t
{
    Complete = 0U,
    Streaming = 1U,
    Canceled = 2U,
};

/// Single bounded conversation turn stored in the session ring buffer.
struct AiTurn
{
    std::uint32_t turnId{0U};                   ///< Monotonic turn identifier (>= 1).
    AiRole role{AiRole::User};                  ///< Speaker role for this turn.
    AiTurnState state{AiTurnState::Complete};   ///< Completion or streaming status.
    std::uint16_t tokenEstimate{0U};            ///< Saturated token count estimate.
    std::uint64_t timestampMs{0ULL};            ///< Monotonic creation timestamp (ms).
    gbx::foundation::StaticString<191U> text{}; ///< UTF-8 turn body text.
};

/// Prompt held locally while the companion link is offline.
struct QueuedPrompt
{
    std::uint32_t promptId{0U};                 ///< Monotonic queued prompt identifier.
    std::uint64_t queuedAtMs{0ULL};             ///< Time the prompt entered the queue (ms).
    gbx::foundation::StaticString<159U> text{}; ///< Trimmed UTF-8 prompt text.
};

/// Outcome returned when submitting a user prompt.
struct PromptSubmitResult
{
    std::uint32_t id{0U};      ///< Turn ID if sent, or queued prompt ID.
    bool queuedOffline{false}; ///< True when buffered in the offline queue.
};

/// Companion AI proxy session model with streaming chunks, token budget, and offline queue.
/// All storage is inline (zero heap); oldest turns are overwritten when kMaxTurns is exceeded.
class AiSessionModel
{
public:
    static constexpr std::size_t kMaxTurns = 16U;
    static constexpr std::size_t kMaxQueuedPrompts = 6U;
    static constexpr std::size_t kMaxPayloadBytes = 5120U;
    static constexpr std::uint32_t kDefaultTokenBudget = 2048U;
    static constexpr std::uint32_t kCheckpointMagic = 0x47414931U;
    static constexpr std::uint32_t kCheckpointSchemaVersion = 1U;

    /// Returns the wire-protocol identifier string for a model preset.
    [[nodiscard]] static std::string_view ModelPresetTag(AiModelPreset preset) noexcept;
    /// Estimates token count using a lightweight ceil(bytes / 4) heuristic.
    [[nodiscard]] static std::uint16_t EstimateTokens(std::string_view text) noexcept;

    /// Selects the active model preset; rejects out-of-range enum values.
    [[nodiscard]] gbx::foundation::Status SetModelPreset(AiModelPreset preset) noexcept;
    /// Returns the currently selected model preset.
    [[nodiscard]] AiModelPreset GetModelPreset() const noexcept { return m_modelPreset; }
    /// Trims and stores the system prompt preset tag (max 63 bytes).
    [[nodiscard]] gbx::foundation::Status SetSystemPromptTag(std::string_view tag) noexcept;
    /// Returns the active system prompt tag.
    [[nodiscard]] std::string_view GetSystemPromptTag() const noexcept
    {
        return m_systemPromptTag.view();
    }

    /// Updates the session token budget; must be non-zero.
    [[nodiscard]] gbx::foundation::Status SetTokenBudget(std::uint32_t maxTokens) noexcept;
    /// Returns the configured session token budget.
    [[nodiscard]] std::uint32_t GetTokenBudget() const noexcept { return m_tokenBudget; }
    /// Returns total tokens consumed across submitted turns and stream chunks.
    [[nodiscard]] std::uint32_t UsedTokens() const noexcept { return m_usedTokens; }
    /// Returns remaining token headroom, clamped to zero if over budget.
    [[nodiscard]] std::uint32_t RemainingTokens() const noexcept
    {
        return (m_usedTokens >= m_tokenBudget) ? 0U : (m_tokenBudget - m_usedTokens);
    }

    /// Sets companion connectivity; offline submissions enter the bounded queue.
    void SetOnline(bool online) noexcept { m_online = online; }
    /// Returns true if the companion bridge is currently marked online.
    [[nodiscard]] bool IsOnline() const noexcept { return m_online; }
    /// Returns true while an assistant streaming turn is open.
    [[nodiscard]] bool IsStreaming() const noexcept { return m_streaming; }

    // Validate without consuming a turn, so a rejected transport cannot create a phantom prompt.
    [[nodiscard]] gbx::foundation::Expected<PromptSubmitResult>
    PreviewPrompt(std::string_view prompt) const noexcept;
    /// Submits a trimmed user prompt directly (online) or queues it (offline).
    [[nodiscard]] gbx::foundation::Expected<PromptSubmitResult>
    SubmitUserPrompt(std::string_view prompt, std::uint64_t timestampMs) noexcept;
    /// Opens a new assistant streaming turn and returns its assigned turn ID.
    [[nodiscard]] gbx::foundation::Expected<std::uint32_t>
    BeginAssistantStream(std::uint64_t timestampMs) noexcept;
    /// Appends a streamed text delta and debits its token count from the budget.
    [[nodiscard]] gbx::foundation::Status AppendStreamChunk(std::string_view chunk,
                                                            std::uint16_t chunkTokens) noexcept;
    /// Marks the active assistant stream turn as Complete.
    [[nodiscard]] gbx::foundation::Status FinishAssistantStream() noexcept;
    /// Marks the active assistant stream turn as Canceled.
    [[nodiscard]] gbx::foundation::Status CancelActiveStream() noexcept;

    /// Pops the oldest offline-queued prompt in FIFO order.
    [[nodiscard]] gbx::foundation::Status DrainNextQueuedPrompt(QueuedPrompt* outPrompt) noexcept;
    /// Returns the number of prompts waiting in the offline queue.
    [[nodiscard]] const QueuedPrompt* PendingPrompt() const noexcept
    {
        return m_queueCount ? &m_promptQueue[0] : nullptr;
    }
    [[nodiscard]] std::size_t QueuedPromptCount() const noexcept { return m_queueCount; }
    /// Returns the number of retained turns in the ring buffer.
    [[nodiscard]] std::size_t TurnCount() const noexcept { return m_turnCount; }
    /// Returns the turn at logical index @p idx (0 = oldest), or nullptr if out of range.
    [[nodiscard]] const AiTurn* GetTurnAt(std::size_t idx) const noexcept
    {
        return (idx < m_turnCount) ? &m_turns[RingSlot(idx)] : nullptr;
    }
    /// Clears conversation turns, offline queue, and token usage while preserving config.
    bool RecoverPrompt(std::uint32_t id, std::string_view text) noexcept
    {
        if (id < m_nextPromptId || id == UINT32_MAX || text.empty() || m_queueCount)
            return false;
        const auto previous = m_nextPromptId;
        const bool online = m_online;
        m_online = text.size() > 159;
        m_nextPromptId = id;
        const auto result = SubmitUserPrompt(text, 0);
        m_online = online;
        if (!result)
            m_nextPromptId = previous;
        return result.has_value();
    }
    bool AwaitingReply() const noexcept { return m_awaiting; }
    void SetAwaitingReply(bool value) noexcept { m_awaiting = value; }
    void ClearSession() noexcept;

    /// Serializes session configuration, turn ring, and offline queue into a CRC-sealed envelope.
    [[nodiscard]] gbx::foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept;
    /// Validates and atomically restores session state from a sealed checkpoint envelope.
    [[nodiscard]] gbx::foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelope) noexcept;

private:
    [[nodiscard]] std::size_t RingSlot(std::size_t idx) const noexcept
    {
        return (m_turnHead + idx) % kMaxTurns;
    }
    [[nodiscard]] gbx::foundation::Status EndActiveStream(AiTurnState state) noexcept;
    [[nodiscard]] std::uint32_t PushTurn(const AiTurn& turn) noexcept;
    [[nodiscard]] gbx::foundation::Status DecodePayload(std::span<const std::uint8_t> payload,
                                                        bool apply) noexcept;

    AiModelPreset m_modelPreset{AiModelPreset::BalancedCloud};
    gbx::foundation::StaticString<63U> m_systemPromptTag{};
    std::uint32_t m_tokenBudget{kDefaultTokenBudget};
    std::uint32_t m_usedTokens{0U};
    bool m_awaiting{};
    bool m_online{false};
    bool m_streaming{false};
    std::size_t m_activeStreamSlot{0U};
    std::array<AiTurn, kMaxTurns> m_turns{};
    std::size_t m_turnHead{0U};
    std::size_t m_turnCount{0U};
    std::uint32_t m_nextTurnId{1U};
    std::array<QueuedPrompt, kMaxQueuedPrompts> m_promptQueue{};
    std::size_t m_queueCount{0U};
    std::uint32_t m_nextPromptId{1U};
};

} // namespace gbx::apps::ai_assistant
