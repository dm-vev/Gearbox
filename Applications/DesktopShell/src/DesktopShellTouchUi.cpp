/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellTouchUi.cpp
 *
 * UiTree-accurate touch hit-testing, inertial scroll routing, and touch support
 * for Lock Screen, Power Menu, OOBE Wizard, and app-level popups/lists.
 */

#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

#include "gbx/Api/UserInterface/UiGestureRouter.hpp"

namespace gbx::apps::desktop_shell
{
namespace
{

using namespace api::user_interface::tree;

UiGestureRouter g_gestureRouter{};
std::int32_t g_scrollAccumPx{0};

[[nodiscard]] bool IsSelectableRowKind(UiNodeKind kind) noexcept
{
    return kind == UiNodeKind::ListRow || kind == UiNodeKind::SettingRow ||
           kind == UiNodeKind::MailItemRow;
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

void StepActivateRowHit(DesktopShell& shell, const UiTree& tree, NodeId target,
                        std::uint64_t nowMs) noexcept
{
    std::int32_t targetIdx = -1;
    std::int32_t selectedIdx = -1;
    std::int32_t rowIdx = 0;
    for (std::size_t i = 0U; i < tree.NodeCount(); ++i)
    {
        const auto nid = static_cast<NodeId>(i);
        const UiNode& n = tree.Node(nid);
        if (!IsSelectableRowKind(n.kind))
        {
            continue;
        }
        if (nid == target)
        {
            targetIdx = rowIdx;
        }
        if ((n.flags & kFlagSelected) != 0U)
        {
            selectedIdx = rowIdx;
        }
        ++rowIdx;
    }
    if (targetIdx < 0)
    {
        return;
    }
    if (selectedIdx >= 0)
    {
        const std::int32_t delta = targetIdx - selectedIdx;
        const ShellKey dir = (delta > 0) ? ShellKey::Down : ShellKey::Up;
        const std::int32_t steps = (delta < 0) ? -delta : delta;
        for (std::int32_t s = 0; s < steps; ++s)
        {
            shell.HandleInput(ShellInputEvent{dir, '\0', true}, nowMs);
        }
    }
    shell.HandleInput(ShellInputEvent{ShellKey::Enter, '\0', true}, nowMs);
}

void DispatchTapHit(DesktopShell& shell, const UiHitResult& hit, std::uint64_t nowMs) noexcept
{
    if (!hit.Valid())
    {
        return;
    }
    if (hit.m_kind == UiNodeKind::SoftKeyBar)
    {
        if (hit.m_subIndex == 0)
        {
            const bool confirm = (shell.ActiveModal() != MenuModalKind::None) ||
                                 (shell.ViewMode() == ShellViewMode::TaskSwitcher) ||
                                 (shell.ViewMode() == ShellViewMode::OobeWizard) ||
                                 TreeHasOpenPopup(DesktopShell::LastUiTree());
            shell.HandleInput(
                ShellInputEvent{confirm ? ShellKey::Enter : ShellKey::Menu, '\0', true}, nowMs);
        }
        else if (hit.m_subIndex == 2)
        {
            shell.HandleInput(ShellInputEvent{ShellKey::Back, '\0', true}, nowMs);
        }
        return;
    }
    if (hit.m_kind == UiNodeKind::TabStrip && hit.m_subIndex >= 0)
    {
        shell.HandleInput(ShellInputEvent{ShellKey::Tab, '\0', true}, nowMs);
        return;
    }
    if (IsSelectableRowKind(hit.m_kind))
    {
        StepActivateRowHit(shell, DesktopShell::LastUiTree(), hit.m_nodeId, nowMs);
        return;
    }
    shell.HandleInput(ShellInputEvent{ShellKey::Enter, '\0', true}, nowMs);
}

bool HandleActiveAppTreeTap(DesktopShell& shell, const api::input::TouchGestureEvent& g,
                            std::uint64_t nowMs) noexcept
{
    const UiTree& tree = DesktopShell::LastUiTree();
    const bool hasPopup = TreeHasOpenPopup(tree);
    if (hasPopup && g.y >= 216)
    {
        if (g.x < 106 || g.x > 214)
        {
            const ShellKey key = (g.x > 214) ? ShellKey::Back : ShellKey::Enter;
            shell.HandleInput(ShellInputEvent{key, '\0', true}, nowMs);
            return true;
        }
        return false;
    }
    if (g.y < 24 || g.y >= 216)
    {
        return false;
    }
    const auto hit = UiGestureRouter::HitTestTree(tree, g.x, g.y);
    if (hasPopup)
    {
        if (hit.m_kind == UiNodeKind::PopupMenu && hit.m_subIndex >= 0)
        {
            const auto& pn = tree.Node(hit.m_nodeId);
            const auto sub = static_cast<std::int32_t>(static_cast<std::uint8_t>(hit.m_subIndex));
            const std::int32_t delta = sub - pn.i1;
            const ShellKey dir = (delta > 0) ? ShellKey::Down : ShellKey::Up;
            for (std::int32_t s = 0; s < ((delta < 0) ? -delta : delta); ++s)
            {
                shell.HandleInput(ShellInputEvent{dir, '\0', true}, nowMs);
            }
            shell.HandleInput(ShellInputEvent{ShellKey::Enter, '\0', true}, nowMs);
        }
        else
        {
            shell.HandleInput(ShellInputEvent{ShellKey::Back, '\0', true}, nowMs);
        }
        return true;
    }
    const ActiveAppId app = shell.CurrentApp();
    if (app == ActiveAppId::Calculator || app == ActiveAppId::MediaPlayer ||
        app == ActiveAppId::OfflineMaps)
    {
        return false;
    }
    if (hit.m_kind == UiNodeKind::TabStrip && hit.m_subIndex >= 0)
    {
        const auto& tn = tree.Node(hit.m_nodeId);
        const auto sub = static_cast<std::int32_t>(static_cast<std::uint8_t>(hit.m_subIndex));
        const std::int32_t delta = sub - tn.i0;
        const ShellKey dir = (delta >= 0) ? ShellKey::Right : ShellKey::Left;
        const std::int32_t steps = (delta < 0) ? -delta : delta;
        for (std::int32_t s = 0; s < steps; ++s)
        {
            shell.HandleInput(ShellInputEvent{dir, '\0', true}, nowMs);
        }
        return true;
    }
    if (IsSelectableRowKind(hit.m_kind))
    {
        StepActivateRowHit(shell, tree, hit.m_nodeId, nowMs);
        return true;
    }
    return false;
}

} // namespace

bool DesktopShell::HandleTreeTouchOverlay(const api::input::TouchGestureEvent& g,
                                          std::uint64_t nowMs) noexcept
{
    using K = api::input::TouchGestureKind;
    const bool isTap = (g.kind == K::Tap || g.kind == K::DoubleTap);
    if (m_modalKind == MenuModalKind::PowerMenu)
    {
        if (g.kind == K::EdgeSwipeRight)
        {
            HandleInput(ShellInputEvent{ShellKey::Back, '\0', true}, nowMs);
            return true;
        }
        if (isTap)
        {
            const auto hit = UiGestureRouter::HitTestTree(LastUiTree(), g.x, g.y);
            if (hit.m_kind == UiNodeKind::PopupMenu && hit.m_subIndex >= 0)
            {
                m_security.m_powerCursor = static_cast<std::uint8_t>(hit.m_subIndex);
                HandleInput(ShellInputEvent{ShellKey::Enter, '\0', true}, nowMs);
            }
            else
            {
                HandleInput(ShellInputEvent{ShellKey::Back, '\0', true}, nowMs);
            }
        }
        return true;
    }
    if (m_viewMode == ShellViewMode::LockScreen)
    {
        if (m_security.m_lock.m_pocketGuardArmed &&
            (g.kind == K::EdgeSwipeRight || g.kind == K::SwipeRight))
        {
            m_security.m_lock.m_pocketGuardArmed = false;
            m_security.m_lock.m_pocketFirstKeySeen = false;
            m_dirty = true;
            return true;
        }
        if (isTap)
        {
            DispatchTapHit(*this, UiGestureRouter::HitTestTree(LastUiTree(), g.x, g.y), nowMs);
        }
        return true;
    }
    if (m_viewMode == ShellViewMode::OobeWizard)
    {
        if (g.kind == K::EdgeSwipeRight)
        {
            HandleInput(ShellInputEvent{ShellKey::Back, '\0', true}, nowMs);
        }
        else if (isTap)
        {
            DispatchTapHit(*this, UiGestureRouter::HitTestTree(LastUiTree(), g.x, g.y), nowMs);
        }
        return true;
    }
    if (m_viewMode == ShellViewMode::ActiveApp && isTap)
    {
        return HandleActiveAppTreeTap(*this, g, nowMs);
    }
    return false;
}

api::user_interface::tree::UiGestureEvent
DesktopShell::HandleTouch(const api::input::TouchEvent& touch) noexcept
{
    const std::uint64_t nowMs = touch.timestamp.nanoseconds() / 1'000'000ULL;
    const auto gest = g_gestureRouter.FeedTouch(touch, LastUiTree());
    ApplyTouchGesture(gest, nowMs);
    return gest;
}

void DesktopShell::StepTouchGestures(std::uint64_t nowMs) noexcept
{
    const auto gest = g_gestureRouter.Tick(nowMs, LastUiTree());
    ApplyTouchGesture(gest, nowMs);
}

void DesktopShell::ApplyTouchGesture(const api::user_interface::tree::UiGestureEvent& gest,
                                     std::uint64_t nowMs) noexcept
{
    if (gest.m_kind == UiGestureKind::None)
    {
        return;
    }
    if (m_viewMode == ShellViewMode::LockScreen && m_security.m_lock.m_pocketGuardArmed)
    {
        if (gest.m_kind == UiGestureKind::EdgeSwipeBack || gest.m_kind == UiGestureKind::SwipeRight)
        {
            m_security.m_lock.m_pocketGuardArmed = false;
            m_security.m_lock.m_pocketFirstKeySeen = false;
            m_dirty = true;
        }
        return;
    }
    if (gest.m_kind == UiGestureKind::EdgeSwipeBack)
    {
        HandleInput(ShellInputEvent{ShellKey::Back, '\0', true}, nowMs);
        return;
    }
    if (gest.m_kind == UiGestureKind::LongPress)
    {
        HandleInput(ShellInputEvent{ShellKey::Menu, '\0', true}, nowMs);
        return;
    }
    if (gest.m_kind == UiGestureKind::ScrollStep || gest.m_kind == UiGestureKind::InertialScroll)
    {
        g_scrollAccumPx += gest.m_deltaY;
        while (g_scrollAccumPx <= -24)
        {
            g_scrollAccumPx += 24;
            HandleInput(ShellInputEvent{ShellKey::Down, '\0', true}, nowMs);
        }
        while (g_scrollAccumPx >= 24)
        {
            g_scrollAccumPx -= 24;
            HandleInput(ShellInputEvent{ShellKey::Up, '\0', true}, nowMs);
        }
        return;
    }
    if (gest.m_kind == UiGestureKind::SwipeLeft || gest.m_kind == UiGestureKind::SwipeRight ||
        gest.m_kind == UiGestureKind::SwipeUp || gest.m_kind == UiGestureKind::SwipeDown)
    {
        const ShellKey dir =
            (gest.m_kind == UiGestureKind::SwipeLeft)
                ? ShellKey::Right
                : ((gest.m_kind == UiGestureKind::SwipeRight)
                       ? ShellKey::Left
                       : ((gest.m_kind == UiGestureKind::SwipeUp) ? ShellKey::Down : ShellKey::Up));
        HandleInput(ShellInputEvent{dir, '\0', true}, nowMs);
        return;
    }
    if (gest.m_kind == UiGestureKind::Tap || gest.m_kind == UiGestureKind::DoubleTap)
    {
        if (gest.m_hit.m_kind == UiNodeKind::PopupMenu && gest.m_hit.m_subIndex >= 0)
        {
            const auto idx =
                static_cast<std::size_t>(static_cast<std::uint8_t>(gest.m_hit.m_subIndex));
            (m_modalKind == MenuModalKind::PowerMenu)
                ? static_cast<void>(m_security.m_powerCursor = static_cast<std::uint8_t>(idx))
                : static_cast<void>(m_modalCursor = idx);
            HandleInput(ShellInputEvent{ShellKey::Enter, '\0', true}, nowMs);
            return;
        }
        DispatchTapHit(*this, gest.m_hit, nowMs);
    }
}

} // namespace gbx::apps::desktop_shell
