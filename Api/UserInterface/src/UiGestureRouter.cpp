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

#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"

namespace gbx::api::user_interface::tree
{
namespace
{

[[nodiscard]] std::int32_t AbsI32(std::int32_t v) noexcept
{
    return (v < 0) ? -v : v;
}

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

bool UiGestureRouter::IsInteractiveKind(UiNodeKind kind) noexcept
{
    switch (kind)
    {
    case UiNodeKind::PopupMenu:
    case UiNodeKind::TaskCarousel:
    case UiNodeKind::SoftKeyBar:
    case UiNodeKind::TabStrip:
    case UiNodeKind::ActionStrip:
    case UiNodeKind::StandbyShortcut:
    case UiNodeKind::StandbyRow:
    case UiNodeKind::MenuGridItem:
    case UiNodeKind::ListRow:
    case UiNodeKind::SettingRow:
    case UiNodeKind::MailItemRow:
    case UiNodeKind::ChatMessage:
    case UiNodeKind::SearchBar:
    case UiNodeKind::TextInput:
    case UiNodeKind::InfoRow:
    case UiNodeKind::KeypadGrid:
    case UiNodeKind::MusicDeckCard:
    case UiNodeKind::EqMeter:
        return true;
    default:
        return false;
    }
}

std::int8_t UiGestureRouter::ResolveSubIndex(const UiNode& node, std::int16_t localX,
                                             std::int16_t localY) noexcept
{
    if (node.kind == UiNodeKind::ActionStrip && node.userData != nullptr && node.w > 8)
    {
        const auto* d = static_cast<const ActionStripData*>(node.userData);
        const auto n = std::min<std::size_t>(d->count, d->chips.size());
        return (n > 0U) ? static_cast<std::int8_t>(std::clamp<std::int32_t>(
                              (localX - 4) / std::max<std::int32_t>((node.w - 8) / n, 1), 0, n - 1))
                        : -1;
    }
    if (node.kind == UiNodeKind::SoftKeyBar && node.w > 0)
    {
        return (localX < node.w / 3) ? 0 : ((localX >= (node.w * 2) / 3) ? 2 : 1);
    }
    if (node.kind == UiNodeKind::TabStrip && node.userData != nullptr && node.w > 0)
    {
        const auto n = static_cast<const TabStripData*>(node.userData);
        if (n->count > 0U)
        {
            return static_cast<std::int8_t>(std::clamp<std::int32_t>(
                localX / std::max<std::int32_t>(node.w / n->count, 1), 0, n->count - 1U));
        }
    }
    if (node.kind == UiNodeKind::PopupMenu && node.i0 > 0)
    {
        const std::int32_t row = (localY - 5) / ((node.i0 > 5) ? 21 : 23);
        return (row >= 0 && row < node.i0) ? static_cast<std::int8_t>(row) : -1;
    }
    if (node.kind == UiNodeKind::TaskCarousel && node.i0 > 0 && node.w > 12)
    {
        const std::int32_t slot = (localX - 6) / std::max<std::int32_t>((node.w - 12) / 4, 1);
        return (slot >= 0 && slot < node.i0) ? static_cast<std::int8_t>(slot) : -1;
    }
    if (node.kind == UiNodeKind::KeypadGrid && localY >= 74)
    {
        return (localX >= 256)
                   ? ((localY < 130) ? 16 : 17)
                   : ((localX >= 4 && localX < 256 && localY < 190)
                          ? static_cast<std::int8_t>(((localY - 74) / 29) * 4 + ((localX - 4) / 63))
                          : -1);
    }
    return -1;
}

void UiGestureRouter::HitTestWalk(const UiTree& tree, NodeId id, std::int16_t x, std::int16_t y,
                                  UiHitResult& best) noexcept
{
    if (id == kInvalidNode || id >= tree.NodeCount())
    {
        return;
    }
    const UiNode& node = tree.Node(id);
    const bool inside =
        (x >= node.x) && (y >= node.y) && (x < (node.x + node.w)) && (y < (node.y + node.h));
    if (inside && IsInteractiveKind(node.kind))
    {
        const auto lx = static_cast<std::int16_t>(x - node.x);
        const auto ly = static_cast<std::int16_t>(y - node.y);
        best = UiHitResult{id, node.kind, lx, ly, ResolveSubIndex(node, lx, ly)};
    }
    for (NodeId c = node.firstChild; c != kInvalidNode; c = tree.Node(c).nextSibling)
    {
        HitTestWalk(tree, c, x, y, best);
    }
}

UiHitResult UiGestureRouter::HitTestTree(const UiTree& tree, std::int16_t x,
                                         std::int16_t y) noexcept
{
    UiHitResult best{};
    if (tree.Root() != kInvalidNode)
    {
        HitTestWalk(tree, tree.Root(), x, y, best);
    }
    return best;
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
    m_velX = (m_velX + ivx * 3) / 4;
    m_velY = (m_velY + ivy * 3) / 4;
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
    const std::int32_t adx = AbsI32(dx);
    const std::int32_t ady = AbsI32(dy);

    if (m_state == TouchState::Pressed && adx <= kTapSlopPx && ady <= kTapSlopPx)
    {
        m_state = TouchState::Idle;
        const bool isDouble = m_hasPrevTap && (nowMs >= m_prevTapMs) &&
                              ((nowMs - m_prevTapMs) <= kDoubleTapWindowMs) &&
                              (AbsI32(c.position.x - m_prevTapPos.x) <= kDoubleTapRadiusPx) &&
                              (AbsI32(c.position.y - m_prevTapPos.y) <= kDoubleTapRadiusPx);
        m_hasPrevTap = !isDouble;
        m_prevTapPos = c.position;
        m_prevTapMs = nowMs;
        out.m_kind = isDouble ? UiGestureKind::DoubleTap : UiGestureKind::Tap;
        return out;
    }

    if (m_state == TouchState::Dragging)
    {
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
        if (AbsI32(m_velX) >= kMinInertiaPxPerSec || AbsI32(m_velY) >= kMinInertiaPxPerSec)
        {
            m_coasting = true;
            m_lastInertiaMs = nowMs;
        }
        if (adx >= kSwipeThresholdPx || ady >= kSwipeThresholdPx)
        {
            out.m_kind = (adx >= ady)
                             ? ((dx > 0) ? UiGestureKind::SwipeRight : UiGestureKind::SwipeLeft)
                             : ((dy > 0) ? UiGestureKind::SwipeDown : UiGestureKind::SwipeUp);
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
    if (touch.woke_from_sleep || touch.contact_count == 0U)
    {
        if (touch.woke_from_sleep)
        {
            Reset();
        }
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
    if (c.phase == input::TouchPhase::Cancelled)
    {
        Reset();
        return out;
    }
    if (m_state == TouchState::Idle || c.contact_id != m_contactId)
    {
        return out;
    }
    if (c.phase == input::TouchPhase::Ended)
    {
        return HandleRelease(c, nowMs, tree);
    }

    const std::int32_t totalDx = AbsI32(static_cast<std::int32_t>(c.position.x) - m_origin.x);
    const std::int32_t totalDy = AbsI32(static_cast<std::int32_t>(c.position.y) - m_origin.y);
    if (m_state == TouchState::Pressed && (totalDx > kTapSlopPx || totalDy > kTapSlopPx))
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
            out.m_deltaX = stepX;
            out.m_deltaY = stepY;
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
    const std::int64_t dtMs =
        std::min<std::int64_t>(static_cast<std::int64_t>(nowMs - m_lastInertiaMs), 64LL);
    m_lastInertiaMs = nowMs;

    const auto stepX =
        static_cast<std::int16_t>((static_cast<std::int64_t>(m_velX) * dtMs) / 1000LL);
    const auto stepY =
        static_cast<std::int16_t>((static_cast<std::int64_t>(m_velY) * dtMs) / 1000LL);
    m_velX = (m_velX * 224) / 256;
    m_velY = (m_velY * 224) / 256;

    if (AbsI32(m_velX) < kMinInertiaPxPerSec && AbsI32(m_velY) < kMinInertiaPxPerSec)
    {
        m_coasting = false;
        m_velX = 0;
        m_velY = 0;
    }
    if (stepX != 0 || stepY != 0)
    {
        out.m_kind = UiGestureKind::InertialScroll;
        out.m_origin = m_origin;
        out.m_position = m_lastPos;
        out.m_deltaX = stepX;
        out.m_deltaY = stepY;
        out.m_velocityX = m_velX;
        out.m_velocityY = m_velY;
        out.m_hit = HitTestTree(tree, m_origin.x, m_origin.y);
    }
    return out;
}

} // namespace gbx::api::user_interface::tree
