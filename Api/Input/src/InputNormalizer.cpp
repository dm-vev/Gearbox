/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiInput
 * File:   InputNormalizer.cpp
 *
 * Implementation of keyboard debounce, auto-repeat scheduling, and optical
 * trackball detent accumulation with post-motion false-click suppression.
 */

#include "gbx/Api/Input/InputNormalizer.hpp"

namespace gbx::api::input
{

namespace
{

[[nodiscard]] std::int32_t AbsI32(std::int16_t value) noexcept
{
    const auto wide = static_cast<std::int32_t>(value);
    return (wide < 0) ? -wide : wide;
}

[[nodiscard]] std::int16_t ClampStep(std::int16_t step, std::int16_t maxMag) noexcept
{
    if (step > maxMag)
    {
        return maxMag;
    }
    if (step < -maxMag)
    {
        return static_cast<std::int16_t>(-maxMag);
    }
    return step;
}

} // namespace

void InputNormalizer::Reset() noexcept
{
    m_lastKey = PhysicalKeyCode::None;
    m_lastKeyPressed = false;
    m_lastKeyEventMs = 0ULL;
    m_hasKeyEvent = false;
    m_heldKey = PhysicalKeyCode::None;
    m_heldModifiers = KeyModifiers{};
    m_nextRepeatMs = 0ULL;
    m_accumX = 0;
    m_accumY = 0;
    m_lastMotionMs = 0ULL;
    m_hasMotion = false;
}

NormalizedInputEvent InputNormalizer::FeedKey(PhysicalKeyCode key, bool pressed,
                                              KeyModifiers modifiers, std::uint64_t nowMs,
                                              bool wokeFromSleep) noexcept
{
    NormalizedInputEvent ev{};
    ev.timestampMs = nowMs;
    ev.modifiers = modifiers;

    if (wokeFromSleep)
    {
        ev.kind = NormalizedInputKind::WakeConsumed;
        return ev;
    }
    if (key == PhysicalKeyCode::None)
    {
        return ev;
    }

    if (m_hasKeyEvent && key == m_lastKey && pressed == m_lastKeyPressed)
    {
        const std::uint64_t dt = (nowMs >= m_lastKeyEventMs) ? (nowMs - m_lastKeyEventMs) : 0ULL;
        if (dt < m_config.debounceMs)
        {
            return ev;
        }
    }

    m_hasKeyEvent = true;
    m_lastKey = key;
    m_lastKeyPressed = pressed;
    m_lastKeyEventMs = nowMs;

    ev.key = key;
    if (pressed)
    {
        ev.kind = NormalizedInputKind::KeyPress;
        if (allows_key_repeat(key))
        {
            m_heldKey = key;
            m_heldModifiers = modifiers;
            m_nextRepeatMs = nowMs + m_config.repeatDelayMs;
        }
        else
        {
            m_heldKey = PhysicalKeyCode::None;
        }
    }
    else
    {
        ev.kind = NormalizedInputKind::KeyRelease;
        if (m_heldKey == key)
        {
            m_heldKey = PhysicalKeyCode::None;
        }
    }
    return ev;
}

NormalizedInputEvent InputNormalizer::PollRepeat(std::uint64_t nowMs) noexcept
{
    NormalizedInputEvent ev{};
    if (m_heldKey == PhysicalKeyCode::None || !allows_key_repeat(m_heldKey))
    {
        return ev;
    }
    if (nowMs < m_nextRepeatMs)
    {
        return ev;
    }
    ev.kind = NormalizedInputKind::KeyRepeat;
    ev.key = m_heldKey;
    ev.modifiers = m_heldModifiers;
    ev.timestampMs = nowMs;
    m_nextRepeatMs = nowMs + m_config.repeatIntervalMs;
    return ev;
}

NormalizedInputEvent InputNormalizer::FeedTrackball(std::int16_t rawDx, std::int16_t rawDy,
                                                    bool clicked, KeyModifiers modifiers,
                                                    std::uint64_t nowMs,
                                                    bool wokeFromSleep) noexcept
{
    NormalizedInputEvent ev{};
    ev.modifiers = modifiers;
    ev.timestampMs = nowMs;

    if (wokeFromSleep)
    {
        ev.kind = NormalizedInputKind::WakeConsumed;
        return ev;
    }

    const std::int16_t stepX = ConsumeAxisDetents(rawDx, m_accumX);
    const std::int16_t stepY = ConsumeAxisDetents(rawDy, m_accumY);
    if (stepX != 0 || stepY != 0)
    {
        m_hasMotion = true;
        m_lastMotionMs = nowMs;
        ev.kind = NormalizedInputKind::TrackballStep;
        ev.stepX = stepX;
        ev.stepY = stepY;
        ev.direction = ResolveDirection(stepX, stepY);
        return ev;
    }

    if (clicked)
    {
        // Suppress accidental dome clicks triggered while the user's thumb is rolling the ball.
        const bool recentMotion =
            m_hasMotion && (nowMs >= m_lastMotionMs) &&
            ((nowMs - m_lastMotionMs) < static_cast<std::uint64_t>(m_config.falseClickGuardMs));
        if (recentMotion)
        {
            return ev;
        }
        ev.kind = NormalizedInputKind::TrackballClick;
        ev.direction = FocusDirection::Activate;
    }
    return ev;
}

std::int16_t InputNormalizer::ConsumeAxisDetents(std::int16_t rawDelta,
                                                 std::int16_t& accumulator) const noexcept
{
    if (AbsI32(rawDelta) <= m_config.trackballDeadzone)
    {
        return 0;
    }
    const std::int16_t threshold =
        (m_config.trackballDetentThreshold > 0) ? m_config.trackballDetentThreshold : 1;
    // Subtract deadzone before accumulating so small hand jitter never drifts across detents.
    const std::int32_t eff =
        (rawDelta > 0) ? (static_cast<std::int32_t>(rawDelta) - m_config.trackballDeadzone)
                       : (static_cast<std::int32_t>(rawDelta) + m_config.trackballDeadzone);
    std::int32_t nextAccum = static_cast<std::int32_t>(accumulator) + eff;
    if (nextAccum > 32767)
    {
        nextAccum = 32767;
    }
    else if (nextAccum < -32768)
    {
        nextAccum = -32768;
    }
    accumulator = static_cast<std::int16_t>(nextAccum);
    const std::int16_t rawSteps = static_cast<std::int16_t>(accumulator / threshold);
    if (rawSteps == 0)
    {
        return 0;
    }
    accumulator = static_cast<std::int16_t>(accumulator - rawSteps * threshold);
    return ClampStep(rawSteps, m_config.trackballMaxStep);
}

FocusDirection InputNormalizer::ResolveDirection(std::int16_t stepX, std::int16_t stepY) noexcept
{
    if (AbsI32(stepY) >= AbsI32(stepX))
    {
        return (stepY < 0) ? FocusDirection::Up : FocusDirection::Down;
    }
    return (stepX < 0) ? FocusDirection::Left : FocusDirection::Right;
}

} // namespace gbx::api::input
