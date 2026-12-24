#pragma once

#include <cstdint>

#include "gbx/Api/Input/KeyModifiers.hpp"
#include "gbx/Api/Input/PhysicalKeyCode.hpp"
#include "gbx/Api/Input/TrackballEvent.hpp"

namespace gbx::api::input
{

enum class NormalizedInputKind : std::uint8_t
{
    None = 0U,
    KeyPress = 1U,
    KeyRepeat = 2U,
    KeyRelease = 3U,
    TrackballStep = 4U,
    TrackballClick = 5U,
    WakeConsumed = 6U,
};

struct InputNormalizerConfig
{
    std::uint32_t debounceMs{20U};
    std::uint32_t repeatDelayMs{350U};
    std::uint32_t repeatIntervalMs{85U};
    std::uint32_t falseClickGuardMs{65U};
    std::int16_t trackballDeadzone{1};
    std::int16_t trackballDetentThreshold{2};
    std::int16_t trackballMaxStep{4};
};

struct NormalizedInputEvent
{
    NormalizedInputKind kind{NormalizedInputKind::None};
    PhysicalKeyCode key{PhysicalKeyCode::None};
    KeyModifiers modifiers{};
    FocusDirection direction{FocusDirection::None};
    std::int16_t stepX{0};
    std::int16_t stepY{0};
    std::uint64_t timestampMs{0ULL};
};

// Normalizes raw keyboard and optical trackball events: debounce, wake guard,
// DESIGN_SYSTEM.md §5 auto-repeat (350ms/85ms, movement/text/deletion only),
// and trackball deadzone/detent scaling with false-click suppression.
class InputNormalizer
{
public:
    constexpr InputNormalizer() noexcept = default;
    constexpr explicit InputNormalizer(const InputNormalizerConfig& config) noexcept
        : m_config(config)
    {
    }

    void Reset() noexcept;

    [[nodiscard]] NormalizedInputEvent FeedKey(PhysicalKeyCode key, bool pressed,
                                               KeyModifiers modifiers, std::uint64_t nowMs,
                                               bool wokeFromSleep = false) noexcept;

    [[nodiscard]] NormalizedInputEvent PollRepeat(std::uint64_t nowMs) noexcept;

    [[nodiscard]] NormalizedInputEvent FeedTrackball(std::int16_t rawDx, std::int16_t rawDy,
                                                     bool clicked, KeyModifiers modifiers,
                                                     std::uint64_t nowMs,
                                                     bool wokeFromSleep = false) noexcept;

    [[nodiscard]] const InputNormalizerConfig& Config() const noexcept { return m_config; }
    [[nodiscard]] bool IsKeyHeld() const noexcept { return m_heldKey != PhysicalKeyCode::None; }
    [[nodiscard]] PhysicalKeyCode HeldKey() const noexcept { return m_heldKey; }

private:
    [[nodiscard]] std::int16_t ConsumeAxisDetents(std::int16_t rawDelta,
                                                  std::int16_t& accumulator) const noexcept;
    [[nodiscard]] static FocusDirection ResolveDirection(std::int16_t stepX,
                                                         std::int16_t stepY) noexcept;

    InputNormalizerConfig m_config{};
    PhysicalKeyCode m_lastKey{PhysicalKeyCode::None};
    bool m_lastKeyPressed{false};
    std::uint64_t m_lastKeyEventMs{0ULL};
    bool m_hasKeyEvent{false};

    PhysicalKeyCode m_heldKey{PhysicalKeyCode::None};
    KeyModifiers m_heldModifiers{};
    std::uint64_t m_nextRepeatMs{0ULL};

    std::int16_t m_accumX{0};
    std::int16_t m_accumY{0};
    std::uint64_t m_lastMotionMs{0ULL};
    bool m_hasMotion{false};
};

} // namespace gbx::api::input
