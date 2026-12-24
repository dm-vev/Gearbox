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

enum class AiRole : std::uint8_t
{
    System = 0U,
    User = 1U,
    Assistant = 2U,
};

enum class AiModelPreset : std::uint8_t
{
    FastLocal = 0U,
    BalancedCloud = 1U,
    ReasoningCloud = 2U,
};

enum class AiTurnState : std::uint8_t
{
    Complete = 0U,
    Streaming = 1U,
    Canceled = 2U,
};

struct AiTurn
{
    std::uint32_t turnId{0U};
    AiRole role{AiRole::User};
    AiTurnState state{AiTurnState::Complete};
    std::uint16_t tokenEstimate{0U};
    std::uint64_t timestampMs{0ULL};
    gbx::foundation::StaticString<191U> text{};
};

struct QueuedPrompt
{
    std::uint32_t promptId{0U};
    std::uint64_t queuedAtMs{0ULL};
    gbx::foundation::StaticString<159U> text{};
};

struct PromptSubmitResult
{
    std::uint32_t id{0U};
    bool queuedOffline{false};
};

// Companion AI proxy session model with streaming chunks, token budget, and offline queue.
class AiSessionModel
{
public:
    static constexpr std::size_t kMaxTurns = 16U;
    static constexpr std::size_t kMaxQueuedPrompts = 6U;
    static constexpr std::size_t kMaxPayloadBytes = 5120U;
    static constexpr std::uint32_t kDefaultTokenBudget = 2048U;
    static constexpr std::uint32_t kCheckpointMagic = 0x47414931U;
    static constexpr std::uint32_t kCheckpointSchemaVersion = 1U;

    [[nodiscard]] static std::string_view ModelPresetTag(AiModelPreset preset) noexcept;
    [[nodiscard]] static std::uint16_t EstimateTokens(std::string_view text) noexcept;

    [[nodiscard]] gbx::foundation::Status SetModelPreset(AiModelPreset preset) noexcept;
    [[nodiscard]] AiModelPreset GetModelPreset() const noexcept { return m_modelPreset; }
    [[nodiscard]] gbx::foundation::Status SetSystemPromptTag(std::string_view tag) noexcept;
    [[nodiscard]] std::string_view GetSystemPromptTag() const noexcept
    {
        return m_systemPromptTag.view();
    }

    [[nodiscard]] gbx::foundation::Status SetTokenBudget(std::uint32_t maxTokens) noexcept;
    [[nodiscard]] std::uint32_t GetTokenBudget() const noexcept { return m_tokenBudget; }
    [[nodiscard]] std::uint32_t UsedTokens() const noexcept { return m_usedTokens; }
    [[nodiscard]] std::uint32_t RemainingTokens() const noexcept
    {
        return (m_usedTokens >= m_tokenBudget) ? 0U : (m_tokenBudget - m_usedTokens);
    }

    void SetOnline(bool online) noexcept { m_online = online; }
    [[nodiscard]] bool IsOnline() const noexcept { return m_online; }
    [[nodiscard]] bool IsStreaming() const noexcept { return m_streaming; }

    [[nodiscard]] gbx::foundation::Expected<PromptSubmitResult>
    SubmitUserPrompt(std::string_view prompt, std::uint64_t timestampMs) noexcept;
    [[nodiscard]] gbx::foundation::Expected<std::uint32_t>
    BeginAssistantStream(std::uint64_t timestampMs) noexcept;
    [[nodiscard]] gbx::foundation::Status AppendStreamChunk(std::string_view chunk,
                                                            std::uint16_t chunkTokens) noexcept;
    [[nodiscard]] gbx::foundation::Status FinishAssistantStream() noexcept;
    [[nodiscard]] gbx::foundation::Status CancelActiveStream() noexcept;

    [[nodiscard]] gbx::foundation::Status DrainNextQueuedPrompt(QueuedPrompt* outPrompt) noexcept;
    [[nodiscard]] std::size_t QueuedPromptCount() const noexcept { return m_queueCount; }
    [[nodiscard]] std::size_t TurnCount() const noexcept { return m_turnCount; }
    [[nodiscard]] const AiTurn* GetTurnAt(std::size_t idx) const noexcept
    {
        return (idx < m_turnCount) ? &m_turns[RingSlot(idx)] : nullptr;
    }
    void ClearSession() noexcept;

    [[nodiscard]] gbx::foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept;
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
