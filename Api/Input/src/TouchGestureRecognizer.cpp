/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiInput
 * File:   TouchGestureRecognizer.cpp
 *
 * Single-point touch gesture state machine implementation handling slop-bounded
 * taps, double-tap windowing, long-press suppression, edge swipes, and drags.
 */

#include "gbx/Api/Input/TouchGestureRecognizer.hpp"

#include <algorithm>

namespace gbx::api::input
{
namespace
{

[[nodiscard]] constexpr std::int32_t AbsI32(std::int32_t v) noexcept
{
    return (v < 0) ? -v : v;
}

} // namespace

void TouchGestureRecognizer::Reset() noexcept
{
    m_active = false;
    m_longPressFired = false;
    m_dragged = false;
    m_draggedVertical = false;
    m_hasLastTap = false;
    m_startX = 0;
    m_startY = 0;
    m_dragAnchorX = 0;
    m_dragAnchorY = 0;
    m_lastTapX = 0;
    m_lastTapY = 0;
    m_maxDriftPx = 0;
    m_downMs = 0ULL;
    m_lastTapMs = 0ULL;
}

TouchGestureEvent TouchGestureRecognizer::Update(const TouchPointSample& sample) noexcept
{
    if (sample.touched)
    {
        if (!m_active)
        {
            m_active = true;
            m_longPressFired = false;
            m_dragged = false;
            m_draggedVertical = false;
            m_startX = sample.x;
            m_startY = sample.y;
            m_dragAnchorX = sample.x;
            m_dragAnchorY = sample.y;
            m_maxDriftPx = 0;
            m_downMs = sample.timestampMs;
            return TouchGestureEvent{};
        }

        const std::int32_t dxStart =
            static_cast<std::int32_t>(sample.x) - static_cast<std::int32_t>(m_startX);
        const std::int32_t dyStart =
            static_cast<std::int32_t>(sample.y) - static_cast<std::int32_t>(m_startY);
        m_maxDriftPx = std::max(m_maxDriftPx, std::max(AbsI32(dxStart), AbsI32(dyStart)));

        if (!m_longPressFired)
        {
            const std::int32_t adx =
                static_cast<std::int32_t>(sample.x) - static_cast<std::int32_t>(m_dragAnchorX);
            const std::int32_t ady =
                static_cast<std::int32_t>(sample.y) - static_cast<std::int32_t>(m_dragAnchorY);
            if (AbsI32(adx) >= kDragStepPx || AbsI32(ady) >= kDragStepPx)
            {
                m_dragged = true;
                if (AbsI32(ady) >= AbsI32(adx))
                {
                    m_draggedVertical = true;
                }
                m_dragAnchorX = sample.x;
                m_dragAnchorY = sample.y;
                return TouchGestureEvent{TouchGestureKind::DragStep,
                                         sample.x,
                                         sample.y,
                                         m_startX,
                                         m_startY,
                                         static_cast<std::int16_t>(adx),
                                         static_cast<std::int16_t>(ady)};
            }

            if (!m_dragged && m_maxDriftPx < kTapSlopPx && sample.timestampMs >= m_downMs &&
                (sample.timestampMs - m_downMs) >= kLongPressMs)
            {
                m_longPressFired = true;
                m_hasLastTap = false;
                return TouchGestureEvent{TouchGestureKind::LongPress,
                                         sample.x,
                                         sample.y,
                                         m_startX,
                                         m_startY,
                                         static_cast<std::int16_t>(dxStart),
                                         static_cast<std::int16_t>(dyStart)};
            }
        }
        return TouchGestureEvent{};
    }

    if (!m_active)
    {
        return TouchGestureEvent{};
    }
    return ClassifyRelease(sample);
}

TouchGestureEvent TouchGestureRecognizer::ClassifyRelease(const TouchPointSample& sample) noexcept
{
    m_active = false;
    if (m_longPressFired)
    {
        return TouchGestureEvent{};
    }

    const std::int32_t dx =
        static_cast<std::int32_t>(sample.x) - static_cast<std::int32_t>(m_startX);
    const std::int32_t dy =
        static_cast<std::int32_t>(sample.y) - static_cast<std::int32_t>(m_startY);
    const std::int32_t absDx = AbsI32(dx);
    const std::int32_t absDy = AbsI32(dy);
    const auto dxi = static_cast<std::int16_t>(dx);
    const auto dyi = static_cast<std::int16_t>(dy);

    // Edge swipes take priority over generic swipes so system navigation remains reliable.
    if (m_startX <= kEdgeRightStartMaxX && dx >= kEdgeRightMinDx && absDx >= absDy)
    {
        m_hasLastTap = false;
        return TouchGestureEvent{
            TouchGestureKind::EdgeSwipeRight, sample.x, sample.y, m_startX, m_startY, dxi, dyi};
    }
    if (m_startY >= kEdgeUpStartMinY && dy <= kEdgeUpMinDy && absDy >= absDx)
    {
        m_hasLastTap = false;
        return TouchGestureEvent{
            TouchGestureKind::EdgeSwipeUp, sample.x, sample.y, m_startX, m_startY, dxi, dyi};
    }
    if (m_startY >= 216 && absDx < kSwipeThresholdPx && absDy < kSwipeThresholdPx)
    {
        m_hasLastTap = false;
        return TouchGestureEvent{
            TouchGestureKind::Tap, m_startX, m_startY, m_startX, m_startY, 0, 0};
    }
    if (absDx >= kSwipeThresholdPx || absDy >= kSwipeThresholdPx)
    {
        m_hasLastTap = false;
        if (absDy > absDx && m_draggedVertical)
        {
            return TouchGestureEvent{};
        }
        const TouchGestureKind kind =
            (absDx >= absDy)
                ? ((dx > 0) ? TouchGestureKind::SwipeRight : TouchGestureKind::SwipeLeft)
                : ((dy > 0) ? TouchGestureKind::SwipeDown : TouchGestureKind::SwipeUp);
        return TouchGestureEvent{kind, sample.x, sample.y, m_startX, m_startY, dxi, dyi};
    }

    const std::int32_t finalDrift = std::max(m_maxDriftPx, std::max(absDx, absDy));
    if (!m_dragged && finalDrift >= kDragStepPx)
    {
        m_hasLastTap = false;
        return {TouchGestureKind::DragStep, sample.x, sample.y, m_startX, m_startY, dxi, dyi};
    }
    if (!m_dragged && finalDrift < kTapSlopPx)
    {
        return ClassifyTap(sample, dxi, dyi);
    }

    m_hasLastTap = false;
    return TouchGestureEvent{};
}

TouchGestureEvent TouchGestureRecognizer::ClassifyTap(const TouchPointSample& sample,
                                                      std::int16_t dxi, std::int16_t dyi) noexcept
{
    if (sample.timestampMs >= m_downMs && sample.timestampMs - m_downMs >= kLongPressMs)
    {
        m_hasLastTap = false;
        return {TouchGestureKind::LongPress, sample.x, sample.y, m_startX, m_startY, dxi, dyi};
    }
    const bool isDouble =
        m_hasLastTap && sample.timestampMs >= m_lastTapMs &&
        (sample.timestampMs - m_lastTapMs) <= kDoubleTapWindowMs &&
        AbsI32(static_cast<std::int32_t>(sample.x) - static_cast<std::int32_t>(m_lastTapX)) <=
            kDoubleTapRadiusPx &&
        AbsI32(static_cast<std::int32_t>(sample.y) - static_cast<std::int32_t>(m_lastTapY)) <=
            kDoubleTapRadiusPx;
    if (isDouble)
    {
        m_hasLastTap = false;
        return TouchGestureEvent{
            TouchGestureKind::DoubleTap, sample.x, sample.y, m_startX, m_startY, dxi, dyi};
    }
    m_hasLastTap = true;
    m_lastTapMs = sample.timestampMs;
    m_lastTapX = sample.x;
    m_lastTapY = sample.y;
    return TouchGestureEvent{
        TouchGestureKind::Tap, sample.x, sample.y, m_startX, m_startY, dxi, dyi};
}

} // namespace gbx::api::input
