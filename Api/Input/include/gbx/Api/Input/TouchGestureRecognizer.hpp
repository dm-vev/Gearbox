#pragma once

#include <cstdint>

namespace gbx::api::input
{

struct TouchPointSample
{
    bool touched{false};
    std::int16_t x{0};
    std::int16_t y{0};
    std::uint64_t timestampMs{0ULL};
};

enum class TouchGestureKind : std::uint8_t
{
    None = 0U,
    Tap = 1U,
    DoubleTap = 2U,
    LongPress = 3U,
    EdgeSwipeRight = 4U,
    EdgeSwipeUp = 5U,
    SwipeLeft = 6U,
    SwipeRight = 7U,
    SwipeUp = 8U,
    SwipeDown = 9U,
    DragStep = 10U,
};

struct TouchGestureEvent
{
    TouchGestureKind kind{TouchGestureKind::None};
    std::int16_t x{0};
    std::int16_t y{0};
    std::int16_t startX{0};
    std::int16_t startY{0};
    std::int16_t deltaX{0};
    std::int16_t deltaY{0};
};

class TouchGestureRecognizer
{
public:
    static constexpr std::int32_t kTapSlopPx = 14;
    static constexpr std::uint64_t kDoubleTapWindowMs = 320ULL;
    static constexpr std::int32_t kDoubleTapRadiusPx = 22;
    static constexpr std::uint64_t kLongPressMs = 420ULL;
    static constexpr std::int32_t kSwipeThresholdPx = 32;
    static constexpr std::int32_t kEdgeRightStartMaxX = 24;
    static constexpr std::int32_t kEdgeRightMinDx = 40;
    static constexpr std::int32_t kEdgeUpStartMinY = 210;
    static constexpr std::int32_t kEdgeUpMinDy = -32;
    static constexpr std::int32_t kDragStepPx = 18;

    constexpr TouchGestureRecognizer() noexcept = default;

    void Reset() noexcept;
    [[nodiscard]] TouchGestureEvent Update(const TouchPointSample& sample) noexcept;
    [[nodiscard]] bool IsPressed() const noexcept { return m_active; }

private:
    [[nodiscard]] TouchGestureEvent ClassifyRelease(const TouchPointSample& sample) noexcept;

    bool m_active{false};
    bool m_longPressFired{false};
    bool m_dragged{false};
    bool m_draggedVertical{false};
    bool m_hasLastTap{false};
    std::int16_t m_startX{0};
    std::int16_t m_startY{0};
    std::int16_t m_dragAnchorX{0};
    std::int16_t m_dragAnchorY{0};
    std::int16_t m_lastTapX{0};
    std::int16_t m_lastTapY{0};
    std::int32_t m_maxDriftPx{0};
    std::uint64_t m_downMs{0ULL};
    std::uint64_t m_lastTapMs{0ULL};
};

} // namespace gbx::api::input
