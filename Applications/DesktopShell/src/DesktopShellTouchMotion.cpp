// Gearbox6 OS — one gesture classifier per contact, shared by hardware and UI tests.
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include <cstdlib>

namespace gbx::apps::desktop_shell
{
namespace
{
using namespace api::user_interface::tree;
using Kind = api::input::TouchGestureKind;

bool SameTarget(const DesktopShell& shell, const ShellTouchState& state) noexcept
{
    return shell.CurrentApp() == state.app && shell.ViewMode() == state.view &&
           shell.ActiveModal() == state.modal && shell.ActiveSubTab() == state.tab;
}

Kind ToGesture(UiGestureKind kind) noexcept
{
    switch (kind)
    {
    case UiGestureKind::Tap:
        return Kind::Tap;
    case UiGestureKind::DoubleTap:
        return Kind::DoubleTap;
    case UiGestureKind::LongPress:
        return Kind::LongPress;
    case UiGestureKind::SwipeLeft:
        return Kind::SwipeLeft;
    case UiGestureKind::SwipeRight:
        return Kind::SwipeRight;
    case UiGestureKind::SwipeUp:
        return Kind::SwipeUp;
    case UiGestureKind::SwipeDown:
        return Kind::SwipeDown;
    case UiGestureKind::EdgeSwipeBack:
        return Kind::EdgeSwipeRight;
    case UiGestureKind::EdgeSwipeUp:
        return Kind::EdgeSwipeUp;
    case UiGestureKind::ScrollStep:
        return Kind::DragStep;
    default:
        return Kind::None;
    }
}

void ScrollRows(DesktopShell& shell, ShellTouchState& state, std::int16_t delta,
                std::uint64_t nowMs) noexcept
{
    constexpr int kRowPixels = api::input::TouchGestureRecognizer::kDragStepPx;
    state.pixels += delta;
    state.scrolling = true;
    // Limit catch-up after a slow frame. Never send input into a new view.
    for (unsigned i = 0; i < 4U && std::abs(state.pixels) >= kRowPixels; ++i)
    {
        const bool down = state.pixels < 0;
        state.pixels += down ? kRowPixels : -kRowPixels;
        const auto before = shell.ActiveCursor();
        shell.HandleTouchGesture({down ? Kind::SwipeUp : Kind::SwipeDown}, nowMs);
        state.stepped = true;
        if (!SameTarget(shell, state) ||
            (state.router.IsCoasting() && before == shell.ActiveCursor()))
        {
            state.router.Reset();
            state.pixels = 0;
            break;
        }
    }
    state.scrolling = false;
}
} // namespace

UiGestureEvent DesktopShell::HandleTouch(const api::input::TouchEvent& touch) noexcept
{
    if (!SameTarget(*this, m_touch))
        m_touch.router.Reset();
    if (touch.contact_count == 1U && touch.contacts[0].phase == api::input::TouchPhase::Began)
    {
        m_touch.app = m_activeApp;
        m_touch.view = m_viewMode;
        m_touch.modal = m_modalKind;
        m_touch.tab = m_activeSubTab;
        m_touch.pixels = 0;
        m_touch.stepped = false;
    }
    const auto event = m_touch.router.FeedTouch(touch, LastUiTree());
    ApplyTouchGesture(event, touch.timestamp.nanoseconds() / 1'000'000ULL);
    return event;
}

void DesktopShell::StepTouchGestures(std::uint64_t nowMs) noexcept
{
    if (!SameTarget(*this, m_touch))
        m_touch.router.Reset();
    // Active contacts advance only on real samples. Silence and pending lifts
    // must not manufacture a long press. Inertia still needs the frame clock.
    if (m_touch.router.IsCoasting())
        ApplyTouchGesture(m_touch.router.Tick(nowMs, LastUiTree()), nowMs);
}

void DesktopShell::ApplyTouchGesture(const UiGestureEvent& event, std::uint64_t nowMs) noexcept
{
    const auto kind = ToGesture(event.m_kind);
    const bool custom =
        m_viewMode == ShellViewMode::ActiveApp &&
        (m_activeApp == ActiveAppId::OfflineMaps || m_activeApp == ActiveAppId::MediaPlayer);
    if (event.m_kind == UiGestureKind::InertialScroll)
    {
        if (custom || IsLocked() || m_modalKind != MenuModalKind::None)
            m_touch.router.Reset();
        else
            ScrollRows(*this, m_touch, event.m_deltaY, nowMs);
        return;
    }
    if (kind == Kind::None)
        return;
    if (kind == Kind::DragStep && !custom)
    {
        if (event.m_origin.y < api::input::TouchGestureRecognizer::kEdgeUpStartMinY &&
            std::abs(event.m_deltaY) >= std::abs(event.m_deltaX))
            ScrollRows(*this, m_touch, event.m_deltaY, nowMs);
        return;
    }
    if (kind == Kind::SwipeUp || kind == Kind::SwipeDown)
    {
        if (m_touch.stepped)
            return;
        if (custom)
        {
            HandleTouchGesture({kind, event.m_position.x, event.m_position.y, event.m_origin.x,
                                event.m_origin.y, event.m_deltaX, event.m_deltaY},
                               nowMs);
            return;
        }
        m_touch.pixels = 0;
        // A sparse swipe can end without producing any intermediate row step.
        ScrollRows(*this, m_touch, event.m_deltaY, nowMs);
        return;
    }
    HandleTouchGesture({kind, event.m_position.x, event.m_position.y, event.m_origin.x,
                        event.m_origin.y, event.m_deltaX, event.m_deltaY},
                       nowMs);
}
} // namespace gbx::apps::desktop_shell
