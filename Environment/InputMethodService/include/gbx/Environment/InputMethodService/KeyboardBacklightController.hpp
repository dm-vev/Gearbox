/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Operating System Environment (World1)
 * Module: GbxEnvironment (InputMethodService)
 * File:   KeyboardBacklightController.hpp
 *
 * Smart hardware keyboard backlight controller combining activity idle timeouts,
 * ambient lux / daylight theme awareness, and screen-lock power gating.
 *
 * Invariants:
 *   - Output permille is always clamped to [0, 1000] and PWM to [0, 255].
 *   - Locked screens or AlwaysOff policy strictly force backlight output to 0.
 */

#pragma once

#include <cstdint>

namespace gbx::environment::input_method_service
{

enum class BacklightPolicyMode : std::uint8_t
{
    AutoAmbient = 0U,
    Manual = 1U,
    AlwaysOff = 2U,
};

struct KeyboardBacklightConfig
{
    std::uint32_t dimAfterMs{15000U};
    std::uint32_t offAfterMs{30000U};
    std::uint16_t activePermille{500U};
    std::uint16_t dimPermille{140U};
    std::uint16_t brightAmbientCutoffLux{350U};
    std::uint16_t darkAmbientLux{60U};
};

/// @brief Activity- and ambient-aware hardware keyboard backlight state machine.
class KeyboardBacklightController
{
public:
    explicit KeyboardBacklightController(const KeyboardBacklightConfig& cfg = {}) noexcept;

    void SetPolicy(BacklightPolicyMode mode, std::uint64_t nowMs) noexcept;
    void SetManualPermille(std::uint16_t permille, std::uint64_t nowMs) noexcept;
    void OnKeyActivity(std::uint64_t nowMs) noexcept;
    void OnAmbientLux(std::uint16_t lux, std::uint64_t nowMs) noexcept;
    void OnDaylightTheme(bool daylight, std::uint64_t nowMs) noexcept;
    void OnScreenLocked(bool locked, std::uint64_t nowMs) noexcept;
    void Tick(std::uint64_t nowMs) noexcept;

    [[nodiscard]] std::uint16_t CurrentPermille() const noexcept { return m_currentPermille; }
    [[nodiscard]] std::uint8_t CurrentPwmLevel() const noexcept
    {
        return static_cast<std::uint8_t>(
            (static_cast<std::uint32_t>(m_currentPermille) * 255U + 500U) / 1000U);
    }
    [[nodiscard]] BacklightPolicyMode Policy() const noexcept { return m_policy; }
    [[nodiscard]] bool IsLit() const noexcept { return m_currentPermille > 0U; }

private:
    void Recompute(std::uint64_t nowMs) noexcept;
    [[nodiscard]] std::uint16_t ComputeActiveTarget() const noexcept;

    KeyboardBacklightConfig m_config{};
    BacklightPolicyMode m_policy{BacklightPolicyMode::AutoAmbient};
    std::uint16_t m_manualPermille{500U};
    std::uint16_t m_ambientLux{40U};
    std::uint16_t m_currentPermille{0U};
    std::uint64_t m_lastActivityMs{0ULL};
    bool m_hasActivity{false};
    bool m_daylightTheme{false};
    bool m_screenLocked{false};
};

} // namespace gbx::environment::input_method_service
