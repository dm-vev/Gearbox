/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiUserInterface
 * File:   UiGestureRouter.cpp
 *
 * Implementation of UiTree hit-testing, gesture classification, and integer
 * friction-decay inertial scroll coasting.
 */

#include "gbx/Api/UserInterface/UiGestureRouter.hpp"

#include <algorithm>
#include <cstdlib>

namespace gbx::api::user_interface::tree
{
namespace
{

[[nodiscard]] std::uint64_t TimeToMs(foundation::MonotonicTime t) noexcept
{
    return t.nanoseconds() / 1'000'000ULL;
}

} // namespace

void UiGestureRouter::Reset() noexcept
{
    m_state = TouchState::Idle;
    m_velX = 0;
    m_velY = 0;
    m_coasting = false;
    m_hasPrevTap = false;
}

void UiGestureRouter::UpdateVelocity(std::int16_t dx, std::int16_t dy, std::uint64_t nowMs) noexcept
{
    if (nowMs <= m_lastMoveMs)
    {
        return;
    }
    const std::int64_t dtMs = static_cast<std::int64_t>(nowMs - m_lastMoveMs);
    const auto ivx = static_cast<std::int32_t>((static_cast<std::int64_t>(dx) * 1000LL) / dtMs);
    const auto ivy = static_cast<std::int32_t>((static_cast<std::int64_t>(dy) * 1000LL) / dtMs);
    if (dtMs > 100)
        m_velX = m_velY = 0;
    m_velX = (m_velX + ivx * 3) / 4;
    m_velY = (m_velY + ivy * 3) / 4;
}

UiGestureKind UiGestureRouter::ClassifyTap(graphics::Point position, std::uint64_t nowMs) noexcept
{
    const bool isDouble = m_hasPrevTap && (nowMs >= m_prevTapMs) &&
                          ((nowMs - m_prevTapMs) <= kDoubleTapWindowMs) &&
                          (std::abs(position.x - m_prevTapPos.x) <= kDoubleTapRadiusPx) &&
                          (std::abs(position.y - m_prevTapPos.y) <= kDoubleTapRadiusPx);
    m_hasPrevTap = !isDouble;
    m_prevTapPos = position;
    m_prevTapMs = nowMs;
    return isDouble ? UiGestureKind::DoubleTap : UiGestureKind::Tap;
}

UiGestureEvent UiGestureRouter::HandleRelease(const input::TouchContact& c, std::uint64_t nowMs,
                                              const UiTree& tree) noexcept
{
    UiGestureEvent out{};
    out.m_origin = m_origin;
    out.m_position = c.position;
    out.m_hit = HitTestTree(tree, c.position.x, c.position.y);

    const std::int32_t dx = static_cast<std::int32_t>(c.position.x) - m_origin.x;
    const std::int32_t dy = static_cast<std::int32_t>(c.position.y) - m_origin.y;
    const std::int32_t adx = std::abs(dx);
    const std::int32_t ady = std::abs(dy);

    if (m_state == TouchState::Pressed && adx <= m_tapSlop && ady <= m_tapSlop)
    {
        if (nowMs >= m_downMs && nowMs - m_downMs >= kLongPressMs)
        {
            m_state = TouchState::Idle;
            m_hasPrevTap = false;
            out.m_kind = UiGestureKind::LongPress;
            return out;
        }
        m_state = TouchState::Idle;
        out.m_kind = ClassifyTap(c.position, nowMs);
        return out;
    }

    if (m_state == TouchState::Dragging || m_state == TouchState::Pressed)
    {
        // Sparse input may include the entire displacement in Ended.
        const auto lastX = static_cast<std::int16_t>(c.position.x - m_lastPos.x);
        const auto lastY = static_cast<std::int16_t>(c.position.y - m_lastPos.y);
        if (nowMs < m_lastMoveMs || nowMs - m_lastMoveMs > 100ULL)
            m_velX = m_velY = 0;
        else if (lastX || lastY)
            UpdateVelocity(lastX, lastY, nowMs);
        m_lastPos = c.position;
        m_state = TouchState::Idle;
        m_hasPrevTap = false;
        out.m_deltaX = static_cast<std::int16_t>(dx);
        out.m_deltaY = static_cast<std::int16_t>(dy);
        out.m_velocityX = m_velX;
        out.m_velocityY = m_velY;

        if (m_origin.x <= kEdgeBackZonePx && dx >= kEdgeBackDistancePx && adx >= ady * 2)
        {
            out.m_kind = UiGestureKind::EdgeSwipeBack;
            return out;
        }
        if (m_origin.y >= 210 && dy <= -32 && ady >= adx)
        {
            out.m_kind = UiGestureKind::EdgeSwipeUp;
            return out;
        }
        if (ady > adx && std::abs(m_velY) >= kMinInertiaPxPerSec)
        {
            m_residualX = m_residualY = 0;
            m_coasting = true;
            m_lastInertiaMs = nowMs;
        }
        if (adx >= kSwipeThresholdPx || ady >= kSwipeThresholdPx)
        {
            out.m_kind = (adx >= ady)
                             ? ((dx > 0) ? UiGestureKind::SwipeRight : UiGestureKind::SwipeLeft)
                             : ((dy > 0) ? UiGestureKind::SwipeDown : UiGestureKind::SwipeUp);
        }
        else if (lastX || lastY)
        {
            out.m_kind = UiGestureKind::ScrollStep;
            out.m_deltaX = lastX;
            out.m_deltaY = lastY;
        }
        return out;
    }

    m_state = TouchState::Idle;
    return out;
}

UiGestureEvent UiGestureRouter::FeedTouch(const input::TouchEvent& touch,
                                          const UiTree& tree) noexcept
{
    UiGestureEvent out{};
    if (touch.woke_from_sleep || touch.contact_count != 1U)
    {
        Reset();
        return out;
    }
    const input::TouchContact& c = touch.contacts[0U];
    const std::uint64_t nowMs = TimeToMs(touch.timestamp);
    if (c.phase == input::TouchPhase::Began)
    {
        m_coasting = false;
        m_state = TouchState::Pressed;
        m_contactId = c.contact_id;
        m_origin = c.position;
        m_lastPos = c.position;
        m_downMs = nowMs;
        m_lastMoveMs = nowMs;
        m_velX = 0;
        m_velY = 0;
        return out;
    }
    if (c.phase == input::TouchPhase::Cancelled || c.contact_id != m_contactId)
    {
        Reset();
        return out;
    }
    if (m_state == TouchState::Idle)
    {
        return out;
    }
    if (c.phase == input::TouchPhase::Ended)
    {
        return HandleRelease(c, nowMs, tree);
    }

    const std::int32_t totalDx = std::abs(static_cast<std::int32_t>(c.position.x) - m_origin.x);
    const std::int32_t totalDy = std::abs(static_cast<std::int32_t>(c.position.y) - m_origin.y);
    if (m_state == TouchState::Pressed && (totalDx > m_tapSlop || totalDy > m_tapSlop))
    {
        m_state = TouchState::Dragging;
    }
    if (m_state == TouchState::Dragging)
    {
        const auto stepX = static_cast<std::int16_t>(c.position.x - m_lastPos.x);
        const auto stepY = static_cast<std::int16_t>(c.position.y - m_lastPos.y);
        UpdateVelocity(stepX, stepY, nowMs);
        m_lastPos = c.position;
        m_lastMoveMs = nowMs;
        if (stepX != 0 || stepY != 0)
        {
            out.m_kind = UiGestureKind::ScrollStep;
            out.m_origin = m_origin;
            out.m_position = c.position;
            out.m_deltaX = static_cast<std::int16_t>(stepX);
            out.m_deltaY = static_cast<std::int16_t>(stepY);
            out.m_velocityX = m_velX;
            out.m_velocityY = m_velY;
            out.m_hit = HitTestTree(tree, m_origin.x, m_origin.y);
        }
        return out;
    }
    if (m_state == TouchState::Pressed && nowMs >= m_downMs && (nowMs - m_downMs) >= kLongPressMs)
    {
        m_state = TouchState::LongPressed;
        m_hasPrevTap = false;
        out.m_kind = UiGestureKind::LongPress;
        out.m_origin = m_origin;
        out.m_position = c.position;
        out.m_hit = HitTestTree(tree, c.position.x, c.position.y);
    }
    return out;
}

UiGestureEvent UiGestureRouter::Tick(std::uint64_t nowMs, const UiTree& tree) noexcept
{
    UiGestureEvent out{};
    if (m_state == TouchState::Pressed && nowMs >= m_downMs && (nowMs - m_downMs) >= kLongPressMs)
    {
        m_state = TouchState::LongPressed;
        m_hasPrevTap = false;
        out.m_kind = UiGestureKind::LongPress;
        out.m_origin = m_origin;
        out.m_position = m_lastPos;
        out.m_hit = HitTestTree(tree, m_lastPos.x, m_lastPos.y);
        return out;
    }
    if (!m_coasting || nowMs <= m_lastInertiaMs)
    {
        return out;
    }
    // Fixed time quanta make friction independent of how often the UI polls.
    constexpr std::uint64_t kStepMs = 16U;
    if (nowMs - m_lastInertiaMs > 250U)
    {
        Reset();
        return out;
    }
    std::int32_t stepX = 0, stepY = 0;
    while (m_coasting && nowMs - m_lastInertiaMs >= kStepMs)
    {
        m_lastInertiaMs += kStepMs;
        const auto advance = [](std::int32_t& speed, std::int16_t& remainder)
        {
            const auto milliPx = std::clamp<std::int32_t>(speed, -2400, 2400) * 16 + remainder;
            remainder = static_cast<std::int16_t>(milliPx % 1000);
            speed = std::clamp<std::int32_t>(speed, -2400, 2400) * 224 / 256;
            return milliPx / 1000;
        };
        stepX += advance(m_velX, m_residualX);
        stepY += advance(m_velY, m_residualY);
        if (std::abs(m_velY) < kMinInertiaPxPerSec)
        {
            m_coasting = false;
            m_velX = m_velY = 0;
        }
    }
    if (stepX != 0 || stepY != 0)
    {
        out.m_kind = UiGestureKind::InertialScroll;
        out.m_origin = m_origin;
        out.m_position = m_lastPos;
        out.m_deltaX = static_cast<std::int16_t>(stepX);
        out.m_deltaY = static_cast<std::int16_t>(stepY);
        out.m_velocityX = m_velX;
        out.m_velocityY = m_velY;
        out.m_hit = HitTestTree(tree, m_origin.x, m_origin.y);
    }
    return out;
}

} // namespace gbx::api::user_interface::tree
