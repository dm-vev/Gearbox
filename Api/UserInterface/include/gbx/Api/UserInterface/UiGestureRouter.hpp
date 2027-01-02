/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiUserInterface
 * File:   UiGestureRouter.hpp
 *
 * Direct UiTree touch hit-testing and integer gesture recognition supporting
 * tap, double-tap, long-press, directional swipes, left-edge Back swipe, and
 * inertial scrolling with exponential friction decay.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Hit-testing walks laid-out UiTree coordinates so topmost overlays win.
 */

#pragma once

#include <cstdint>

#include "gbx/Api/Graphics/Point.hpp"
#include "gbx/Api/Input/TouchEvent.hpp"
#include "gbx/Api/UserInterface/UiTree.hpp"

namespace gbx::api::user_interface::tree
{

enum class UiGestureKind : std::uint8_t
{
    None = 0U,
    Tap = 1U,
    DoubleTap = 2U,
    LongPress = 3U,
    SwipeLeft = 4U,
    SwipeRight = 5U,
    SwipeUp = 6U,
    SwipeDown = 7U,
    EdgeSwipeBack = 8U,
    ScrollStep = 9U,
    InertialScroll = 10U,
    EdgeSwipeUp = 11U,
};

struct UiHitResult
{
    NodeId m_nodeId{kInvalidNode};
    UiNodeKind m_kind{UiNodeKind::Screen};
    std::int16_t m_localX{0};
    std::int16_t m_localY{0};
    std::int8_t m_subIndex{-1};

    [[nodiscard]] bool Valid() const noexcept { return m_nodeId != kInvalidNode; }
};

struct UiGestureEvent
{
    UiGestureKind m_kind{UiGestureKind::None};
    graphics::Point m_origin{0, 0};
    graphics::Point m_position{0, 0};
    std::int16_t m_deltaX{0};
    std::int16_t m_deltaY{0};
    std::int32_t m_velocityX{0};
    std::int32_t m_velocityY{0};
    UiHitResult m_hit{};
};

/// @brief Direct UiTree hit-tester and integer gesture/inertia state machine.
class UiGestureRouter
{
public:
    static constexpr std::int16_t kTapSlopPx = 7;
    static constexpr std::int16_t kDoubleTapRadiusPx = 14;
    static constexpr std::uint64_t kDoubleTapWindowMs = 320ULL;
    static constexpr std::uint64_t kLongPressMs = 420ULL;
    static constexpr std::int16_t kSwipeThresholdPx = 24;
    static constexpr std::int16_t kEdgeBackZonePx = 18;
    static constexpr std::int16_t kEdgeBackDistancePx = 36;
    static constexpr std::int32_t kMinInertiaPxPerSec = 40;

    constexpr UiGestureRouter() noexcept = default;
    explicit constexpr UiGestureRouter(std::int16_t tapSlop) noexcept
        : m_tapSlop(tapSlop)
    {
    }
    void Reset() noexcept;

    [[nodiscard]] static UiHitResult HitTestTree(const UiTree& tree, std::int16_t x,
                                                 std::int16_t y) noexcept;
    [[nodiscard]] UiGestureEvent FeedTouch(const input::TouchEvent& touch,
                                           const UiTree& tree) noexcept;
    [[nodiscard]] UiGestureEvent Tick(std::uint64_t nowMs, const UiTree& tree) noexcept;

    [[nodiscard]] bool IsTracking() const noexcept { return m_state != TouchState::Idle; }
    [[nodiscard]] bool IsCoasting() const noexcept { return m_coasting; }
    [[nodiscard]] std::int32_t VelocityY() const noexcept { return m_velY; }

private:
    enum class TouchState : std::uint8_t
    {
        Idle = 0U,
        Pressed = 1U,
        Dragging = 2U,
        LongPressed = 3U,
    };

    [[nodiscard]] static bool IsInteractiveKind(UiNodeKind kind) noexcept;
    [[nodiscard]] static std::int8_t ResolveSubIndex(const UiNode& node, std::int16_t localX,
                                                     std::int16_t localY) noexcept;
    static void HitTestWalk(const UiTree& tree, NodeId id, std::int16_t x, std::int16_t y,
                            UiHitResult& best) noexcept;
    UiGestureKind ClassifyTap(graphics::Point position, std::uint64_t nowMs) noexcept;
    void UpdateVelocity(std::int16_t dx, std::int16_t dy, std::uint64_t nowMs) noexcept;
    [[nodiscard]] UiGestureEvent HandleRelease(const input::TouchContact& c, std::uint64_t nowMs,
                                               const UiTree& tree) noexcept;

    std::int16_t m_tapSlop{kTapSlopPx};
    TouchState m_state{TouchState::Idle};
    std::uint8_t m_contactId{0U};
    graphics::Point m_origin{0, 0};
    graphics::Point m_lastPos{0, 0};
    std::uint64_t m_downMs{0ULL};
    std::uint64_t m_lastMoveMs{0ULL};
    std::int32_t m_velX{0};
    std::int32_t m_velY{0};

    bool m_hasPrevTap{false};
    graphics::Point m_prevTapPos{0, 0};
    std::uint64_t m_prevTapMs{0ULL};

    bool m_coasting{false};
    std::int16_t m_residualX{};
    std::int16_t m_residualY{};
    std::uint64_t m_lastInertiaMs{0ULL};
};

} // namespace gbx::api::user_interface::tree
