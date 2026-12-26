/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiInput
 * File:   InputNormalizer.hpp
 *
 * Stateless-heap normalizer for physical keyboard and optical trackball events.
 * Applies debounce, sleep-wake event suppression, auto-repeat timing, deadzone
 * filtering, detent accumulation, and post-motion false-click guarding.
 */

#pragma once

#include <cstdint>

#include "gbx/Api/Input/KeyModifiers.hpp"
#include "gbx/Api/Input/PhysicalKeyCode.hpp"
#include "gbx/Api/Input/TrackballEvent.hpp"

namespace gbx::api::input
{

/// @brief Classification of a normalized keyboard or trackball input event.
enum class NormalizedInputKind : std::uint8_t
{
    None = 0U,           ///< No actionable event produced (debounced or filtered).
    KeyPress = 1U,       ///< Debounced physical key press.
    KeyRepeat = 2U,      ///< Synthesized auto-repeat for an eligible held key.
    KeyRelease = 3U,     ///< Debounced physical key release.
    TrackballStep = 4U,  ///< Quantized optical trackball detent step.
    TrackballClick = 5U, ///< Validated trackball center click.
    WakeConsumed = 6U,   ///< Event swallowed because it woke the device from sleep.
};

/// @brief Tuning parameters for InputNormalizer debounce, repeat, and trackball filtering.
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

/// @brief Normalized input event emitted after filtering and detent quantization.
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

/// @brief Normalizes raw keyboard and optical trackball events: debounce, wake guard,
/// auto-repeat (350ms/85ms, movement/text/deletion only), and trackball deadzone/detent
/// scaling with false-click suppression.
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
