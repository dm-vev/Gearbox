/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Operating System Environment (World1)
 * Module: GbxEnvironment (InputMethodService)
 * File:   KeyboardBacklightController.cpp
 *
 * Implementation of idle dimming, ambient cutoff, and lock gating for keyboard LEDs.
 */

#include "gbx/Environment/InputMethodService/KeyboardBacklightController.hpp"

#include <algorithm>

namespace gbx::environment::input_method_service
{

KeyboardBacklightController::KeyboardBacklightController(
    const KeyboardBacklightConfig& cfg) noexcept
    : m_config(cfg)
    , m_manualPermille(std::min<std::uint16_t>(cfg.activePermille, 1000U))
{
}

void KeyboardBacklightController::SetPolicy(BacklightPolicyMode mode, std::uint64_t nowMs) noexcept
{
    m_policy = mode;
    Recompute(nowMs);
}

void KeyboardBacklightController::SetManualPermille(std::uint16_t permille,
                                                    std::uint64_t nowMs) noexcept
{
    m_manualPermille = std::min<std::uint16_t>(permille, 1000U);
    m_policy = BacklightPolicyMode::Manual;
    m_hasActivity = true;
    m_lastActivityMs = nowMs;
    Recompute(nowMs);
}

void KeyboardBacklightController::OnKeyActivity(std::uint64_t nowMs) noexcept
{
    m_hasActivity = true;
    m_lastActivityMs = nowMs;
    Recompute(nowMs);
}

void KeyboardBacklightController::OnAmbientLux(std::uint16_t lux, std::uint64_t nowMs) noexcept
{
    m_ambientLux = lux;
    Recompute(nowMs);
}

void KeyboardBacklightController::OnDaylightTheme(bool daylight, std::uint64_t nowMs) noexcept
{
    m_daylightTheme = daylight;
    Recompute(nowMs);
}

void KeyboardBacklightController::OnScreenLocked(bool locked, std::uint64_t nowMs) noexcept
{
    m_screenLocked = locked;
    if (locked)
    {
        m_currentPermille = 0U;
        return;
    }
    Recompute(nowMs);
}

void KeyboardBacklightController::Tick(std::uint64_t nowMs) noexcept
{
    Recompute(nowMs);
}

std::uint16_t KeyboardBacklightController::ComputeActiveTarget() const noexcept
{
    if (m_policy == BacklightPolicyMode::AlwaysOff)
    {
        return 0U;
    }
    if (m_policy == BacklightPolicyMode::Manual)
    {
        return m_manualPermille;
    }
    if (m_daylightTheme || m_ambientLux >= m_config.brightAmbientCutoffLux)
    {
        return 0U;
    }
    if (m_ambientLux <= m_config.darkAmbientLux)
    {
        return std::min<std::uint16_t>(m_config.activePermille, 1000U);
    }
    const std::uint32_t span =
        std::max<std::uint32_t>(m_config.brightAmbientCutoffLux - m_config.darkAmbientLux, 1U);
    const std::uint32_t dist = m_config.brightAmbientCutoffLux - m_ambientLux;
    const std::uint32_t scaled =
        (static_cast<std::uint32_t>(m_config.activePermille) * dist) / span;
    return static_cast<std::uint16_t>(std::max<std::uint32_t>(scaled, m_config.dimPermille));
}

void KeyboardBacklightController::Recompute(std::uint64_t nowMs) noexcept
{
    if (m_screenLocked || !m_hasActivity || m_policy == BacklightPolicyMode::AlwaysOff)
    {
        m_currentPermille = 0U;
        return;
    }
    const std::uint64_t idleMs = (nowMs >= m_lastActivityMs) ? (nowMs - m_lastActivityMs) : 0ULL;
    if (idleMs >= m_config.offAfterMs)
    {
        m_currentPermille = 0U;
        return;
    }
    const std::uint16_t activeTarget = ComputeActiveTarget();
    if (activeTarget == 0U)
    {
        m_currentPermille = 0U;
        return;
    }
    m_currentPermille = (idleMs >= m_config.dimAfterMs)
                            ? std::min(activeTarget, m_config.dimPermille)
                            : activeTarget;
}

} // namespace gbx::environment::input_method_service
