/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project | Layer 4 DesktopShell | DesktopShellTouchUi.cpp
 * UiTree-accurate touch hit-testing, inertial scroll routing, and modal touch support.
 */

#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

#include "gbx/Api/UserInterface/UiGestureRouter.hpp"
#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"

namespace gbx::apps::desktop_shell
{
namespace
{

using namespace api::user_interface::tree;

UiGestureRouter g_gestureRouter{};
std::int32_t g_scrollAccumPx{0};
ActiveAppId g_scrollApp{ActiveAppId::None};
bool g_dragEmittedScroll{false};

void SendKey(DesktopShell& sh, ShellKey key, std::uint64_t nowMs) noexcept
{
    sh.HandleInput(ShellInputEvent{key, '\0', true}, nowMs);
}

[[nodiscard]] bool IsSelectableRow(UiNodeKind k) noexcept
{
    return k == UiNodeKind::ListRow || k == UiNodeKind::SettingRow || k == UiNodeKind::MailItemRow;
}

[[nodiscard]] bool TreeHasOpenPopup(const UiTree& tree) noexcept
{
    for (std::size_t i = 0U; i < tree.NodeCount(); ++i)
    {
        if (tree.Node(static_cast<NodeId>(i)).kind == UiNodeKind::PopupMenu)
        {
            return true;
        }
    }
    return false;
}

void StepActivateRowHit(DesktopShell& sh, const UiTree& tree, NodeId target,
                        std::uint64_t nowMs) noexcept
{
    std::int32_t targetIdx = -1, selectedIdx = -1, rowIdx = 0;
    for (std::size_t i = 0U; i < tree.NodeCount(); ++i)
    {
        const UiNode& n = tree.Node(static_cast<NodeId>(i));
        if (IsSelectableRow(n.kind))
        {
            targetIdx = (static_cast<NodeId>(i) == target) ? rowIdx : targetIdx;
            selectedIdx = ((n.flags & kFlagSelected) != 0U) ? rowIdx : selectedIdx;
            ++rowIdx;
        }
    }
    if (targetIdx < 0)
    {
        return;
    }
    const std::int32_t d = (selectedIdx >= 0) ? (targetIdx - selectedIdx) : 0;
    for (std::int32_t s = 0; s < ((d < 0) ? -d : d); ++s)
    {
        SendKey(sh, (d > 0) ? ShellKey::Down : ShellKey::Up, nowMs);
    }
    SendKey(sh, ShellKey::Enter, nowMs);
}

void SwitchTabStripTarget(DesktopShell& sh, const UiNode& tn, std::int8_t subIdx,
                          std::uint64_t nowMs) noexcept
{
    const auto* data = static_cast<const TabStripData*>(tn.userData);
    if (subIdx < 0 || !data || !data->count)
    {
        return data ? void() : SendKey(sh, ShellKey::Tab, nowMs);
    }
    const auto steps =
        static_cast<std::uint8_t>(((static_cast<std::uint8_t>(subIdx) % data->count) + data->count -
                                   (data->active % data->count)) %
                                  data->count);
    const ShellKey key =
        (sh.CurrentApp() == ActiveAppId::MeshCommunicator) ? ShellKey::Right : ShellKey::Tab;
    for (std::uint8_t s = 0U; s < steps; ++s)
    {
        SendKey(sh, key, nowMs);
    }
}

void DispatchTapHit(DesktopShell& sh, const UiHitResult& hit, std::uint64_t nowMs) noexcept
{
    if (!hit.Valid())
    {
        return;
    }
    if (hit.m_kind == UiNodeKind::SoftKeyBar)
    {
        const bool confirm = (sh.ActiveModal() != MenuModalKind::None) ||
                             (sh.ViewMode() == ShellViewMode::TaskSwitcher) ||
                             (sh.ViewMode() == ShellViewMode::OobeWizard) ||
                             TreeHasOpenPopup(DesktopShell::LastUiTree());
        (hit.m_subIndex == 0)
            ? SendKey(sh, confirm ? ShellKey::Enter : ShellKey::Menu, nowMs)
            : ((hit.m_subIndex == 2) ? SendKey(sh, ShellKey::Back, nowMs) : static_cast<void>(0));
        return;
    }
    (hit.m_kind == UiNodeKind::TabStrip && hit.m_subIndex >= 0)
        ? SwitchTabStripTarget(sh, DesktopShell::LastUiTree().Node(hit.m_nodeId), hit.m_subIndex,
                               nowMs)
        : (IsSelectableRow(hit.m_kind)
               ? StepActivateRowHit(sh, DesktopShell::LastUiTree(), hit.m_nodeId, nowMs)
               : SendKey(sh, ShellKey::Enter, nowMs));
}

bool HandleActiveAppTreeTap(DesktopShell& sh, const api::input::TouchGestureEvent& g,
                            std::uint64_t nowMs) noexcept
{
    const UiTree& tree = DesktopShell::LastUiTree();
    const bool hasPopup = TreeHasOpenPopup(tree);
    if (hasPopup && (g.y >= 212 || g.startY >= 214))
    {
        return (g.x < 116 || g.x > 204)
                   ? (SendKey(sh, (g.x > 204) ? ShellKey::Back : ShellKey::Enter, nowMs), true)
                   : false;
    }
    if (g.y < 24 || g.y >= 212 || g.startY >= 214)
    {
        return false;
    }
    const auto hit = UiGestureRouter::HitTestTree(tree, g.x, g.y);
    if (hasPopup)
    {
        if (hit.m_kind != UiNodeKind::PopupMenu || hit.m_subIndex < 0)
        {
            return SendKey(sh, ShellKey::Back, nowMs), true;
        }
        const std::int32_t d =
            static_cast<std::uint8_t>(hit.m_subIndex) - tree.Node(hit.m_nodeId).i1;
        for (std::int32_t s = 0; s < ((d < 0) ? -d : d); ++s)
        {
            SendKey(sh, (d > 0) ? ShellKey::Down : ShellKey::Up, nowMs);
        }
        return SendKey(sh, ShellKey::Enter, nowMs), true;
    }
    const ActiveAppId app = sh.CurrentApp();
    if (app == ActiveAppId::Calculator || app == ActiveAppId::MediaPlayer ||
        app == ActiveAppId::OfflineMaps)
    {
        return false;
    }
    if (hit.m_kind == UiNodeKind::TabStrip && hit.m_subIndex >= 0)
    {
        SwitchTabStripTarget(sh, tree.Node(hit.m_nodeId), hit.m_subIndex, nowMs);
        return true;
    }
    if (hit.m_kind == UiNodeKind::ActionStrip && hit.m_subIndex >= 0)
    {
        const auto* d = static_cast<const ActionStripData*>(tree.Node(hit.m_nodeId).userData);
        const std::string_view chip = (d && static_cast<std::size_t>(hit.m_subIndex) < d->count)
                                          ? d->chips[hit.m_subIndex]
                                          : "";
        const bool isBack =
            chip.starts_with("Back") || chip.starts_with("Esc") || chip.starts_with("Назад");
        const bool isTab = chip.starts_with("Tab") || chip.starts_with("Вклад");
        const bool isChar = (chip.size() >= 2U && chip[1U] == ':');
        sh.HandleInput(ShellInputEvent{isBack
                                           ? ShellKey::Back
                                           : (isTab ? ShellKey::Tab
                                                    : (isChar ? ShellKey::Char : ShellKey::Enter)),
                                       isChar ? chip[0U] : '\0', true},
                       nowMs);
        return true;
    }
    if (IsSelectableRow(hit.m_kind))
    {
        return StepActivateRowHit(sh, tree, hit.m_nodeId, nowMs), true;
    }
    return hit.Valid() || tree.NodeCount() > 0U;
}

} // namespace

void DesktopShell::HandleLockScreenTap(const api::user_interface::tree::UiHitResult& hit,
                                       std::uint64_t nowMs) noexcept
{
    if (!hit.Valid() || m_security.m_lock.m_pocketGuardArmed)
    {
        return;
    }
    if (hit.m_kind == UiNodeKind::SoftKeyBar)
    {
        (hit.m_subIndex == 0)
            ? static_cast<void>(SubmitLockPin(m_security.m_lock.m_enteredPin.view(), nowMs))
            : ((hit.m_subIndex == 2) ? SendKey(*this, ShellKey::Back, nowMs)
                                     : static_cast<void>(0));
        return;
    }
    if (hit.m_kind == UiNodeKind::ListRow)
    {
        const std::int32_t cellIdx = LastUiTree().Node(hit.m_nodeId).i2;
        if (cellIdx >= 0 && cellIdx < 12)
        {
            m_security.m_lock.m_keypadFocus = static_cast<std::uint8_t>(cellIdx);
            SendKey(*this, ShellKey::Enter, nowMs);
        }
    }
}
bool DesktopShell::HandleTreeTouchOverlay(const api::input::TouchGestureEvent& g,
                                          std::uint64_t nowMs) noexcept
{
    using K = api::input::TouchGestureKind;
    const bool isTap = (g.kind == K::Tap || g.kind == K::DoubleTap);
    if (m_modalKind == MenuModalKind::PowerMenu)
    {
        const auto hit = UiGestureRouter::HitTestTree(LastUiTree(), g.x, g.y);
        const bool sel = isTap && hit.m_kind == UiNodeKind::PopupMenu && hit.m_subIndex >= 0;
        sel ? static_cast<void>(m_security.m_powerCursor =
                                    static_cast<std::uint8_t>(hit.m_subIndex),
                                SendKey(*this, ShellKey::Enter, nowMs))
            : ((g.kind == K::EdgeSwipeRight || isTap) ? SendKey(*this, ShellKey::Back, nowMs)
                                                      : static_cast<void>(0));
        return true;
    }
    if (m_viewMode == ShellViewMode::LockScreen)
    {
        auto& lk = m_security.m_lock;
        (lk.m_pocketGuardArmed && (g.kind == K::EdgeSwipeRight || g.kind == K::SwipeRight))
            ? static_cast<void>(lk.m_pocketGuardArmed = lk.m_pocketFirstKeySeen = false,
                                m_dirty = true)
            : (isTap ? HandleLockScreenTap(UiGestureRouter::HitTestTree(LastUiTree(), g.x, g.y),
                                           nowMs)
                     : static_cast<void>(0));
        return true;
    }
    if (m_viewMode == ShellViewMode::OobeWizard)
    {
        if (isTap && (g.y >= 212 || g.startY >= 214))
        {
            return (g.x < 116 || g.x > 204)
                       ? (SendKey(*this, (g.x > 204) ? ShellKey::Back : ShellKey::Enter, nowMs),
                          true)
                       : true;
        }
        const bool up = (g.kind == K::SwipeDown) || (g.kind == K::DragStep && g.deltaY > 12);
        const bool dn = (g.kind == K::SwipeUp) || (g.kind == K::DragStep && g.deltaY < -12);
        (g.kind == K::EdgeSwipeRight) ? SendKey(*this, ShellKey::Back, nowMs)
        : (up || dn)                  ? SendKey(*this, up ? ShellKey::Up : ShellKey::Down, nowMs)
        : isTap ? DispatchTapHit(*this, UiGestureRouter::HitTestTree(LastUiTree(), g.x, g.y), nowMs)
                : static_cast<void>(0);
        return true;
    }
    return (m_viewMode == ShellViewMode::ActiveApp && isTap &&
            m_activeApp != ActiveAppId::Profiles)
               ? HandleActiveAppTreeTap(*this, g, nowMs)
               : false;
}
api::user_interface::tree::UiGestureEvent
DesktopShell::HandleTouch(const api::input::TouchEvent& touch) noexcept
{
    const auto p =
        (touch.contact_count > 0U) ? touch.contacts[0U].phase : api::input::TouchPhase::Cancelled;
    if (p == api::input::TouchPhase::Began || p == api::input::TouchPhase::Cancelled)
    {
        g_scrollAccumPx = 0;
        g_dragEmittedScroll = false;
    }
    const auto gest = g_gestureRouter.FeedTouch(touch, LastUiTree());
    ApplyTouchGesture(gest, touch.timestamp.nanoseconds() / 1'000'000ULL);
    return gest;
}
bool DesktopShell::IsTouchCoasting() const noexcept
{
    return g_gestureRouter.IsCoasting();
}
void DesktopShell::StepTouchGestures(std::uint64_t nowMs) noexcept
{
    ApplyTouchGesture(g_gestureRouter.Tick(nowMs, LastUiTree()), nowMs);
}
void DesktopShell::ApplyTouchGesture(const api::user_interface::tree::UiGestureEvent& gest,
                                     std::uint64_t nowMs) noexcept
{
    const auto k = gest.m_kind;
    if (k == UiGestureKind::None)
    {
        return;
    }
    m_dirty = true;
    if (m_viewMode == ShellViewMode::LockScreen && m_security.m_lock.m_pocketGuardArmed)
    {
        if (k == UiGestureKind::EdgeSwipeBack || k == UiGestureKind::SwipeRight)
        {
            m_security.m_lock.m_pocketGuardArmed = m_security.m_lock.m_pocketFirstKeySeen = false;
            m_dirty = true;
        }
        return;
    }
    if (k == UiGestureKind::EdgeSwipeBack || k == UiGestureKind::LongPress)
    {
        return SendKey(*this, (k == UiGestureKind::EdgeSwipeBack) ? ShellKey::Back : ShellKey::Menu,
                       nowMs);
    }
    if (k == UiGestureKind::ScrollStep || k == UiGestureKind::InertialScroll)
    {
        g_scrollAccumPx = (m_activeApp != g_scrollApp) ? 0 : g_scrollAccumPx;
        g_scrollApp = m_activeApp;
        g_dragEmittedScroll = g_dragEmittedScroll || (k == UiGestureKind::ScrollStep);
        for (g_scrollAccumPx += gest.m_deltaY; g_scrollAccumPx <= -22; g_scrollAccumPx += 22)
        {
            SendKey(*this, ShellKey::Down, nowMs);
        }
        for (; g_scrollAccumPx >= 22; g_scrollAccumPx -= 22)
        {
            SendKey(*this, ShellKey::Up, nowMs);
        }
        return;
    }
    if (k >= UiGestureKind::SwipeLeft && k <= UiGestureKind::SwipeDown)
    {
        const bool skip =
            g_dragEmittedScroll && (k == UiGestureKind::SwipeUp || k == UiGestureKind::SwipeDown);
        g_dragEmittedScroll = false;
        g_scrollAccumPx = 0;
        static constexpr std::array<ShellKey, 4U> kD{ShellKey::Right, ShellKey::Left,
                                                     ShellKey::Down, ShellKey::Up};
        const auto idx =
            static_cast<std::size_t>(k) - static_cast<std::size_t>(UiGestureKind::SwipeLeft);
        return skip ? void() : SendKey(*this, kD[idx], nowMs);
    }
    if (k == UiGestureKind::Tap || k == UiGestureKind::DoubleTap)
    {
        if (m_viewMode == ShellViewMode::LockScreen)
        {
            return HandleLockScreenTap(gest.m_hit, nowMs);
        }
        const bool isPopup =
            (gest.m_hit.m_kind == UiNodeKind::PopupMenu && gest.m_hit.m_subIndex >= 0);
        if (isPopup)
        {
            const auto i = static_cast<std::uint8_t>(gest.m_hit.m_subIndex);
            (m_modalKind == MenuModalKind::PowerMenu) ? (m_security.m_powerCursor = i, void())
                                                      : (m_modalCursor = i, void());
            return SendKey(*this, ShellKey::Enter, nowMs);
        }
        DispatchTapHit(*this, gest.m_hit, nowMs);
    }
}
} // namespace gbx::apps::desktop_shell
