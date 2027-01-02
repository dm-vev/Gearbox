/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer: Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File: DesktopShellDamage.cpp
 */
#include "DesktopShellChrome.hpp"
namespace gbx::apps::desktop_shell
{
namespace
{
using namespace api::user_interface::tree;
using api::graphics::Rectangle;

void Damage(UiDirtyTracker& tracker, const UiNode& n, int margin = 0) noexcept
{
    tracker.MarkDirty(
        Rectangle::from_ltrb(n.x - margin, n.y - margin, n.x + n.w + margin, n.y + n.h + margin)
            .intersection(Rectangle::full_tdeck_screen()));
}

// Only positional and selection attributes change during a focus glide.
// Preserve text slices, sibling order, layout and hit-test geometry.
bool MoveFocus(UiTree& tree, UiDirtyTracker& tracker, const e72_ui::E72Animator& animator,
               std::size_t selected) noexcept
{
    std::size_t index{};
    bool found = false;
    for (NodeId i = 0; i < tree.NodeCount(); ++i)
    {
        auto& n = tree.Node(i);
        if (n.kind == UiNodeKind::SelectionCard)
        {
            if (found || n.alpha != 255U)
            {
                return false;
            }
            found = true;
            Damage(tracker, n);
            const auto card = animator.FocusRect();
            n.x = card.x;
            n.y = card.y;
            n.w = n.fixedW = card.w;
            n.h = n.fixedH = card.h;
            Damage(tracker, n);
        }
        const bool grid = n.kind == UiNodeKind::MenuGridItem;
        if (!grid && n.kind != UiNodeKind::StandbyShortcut && n.kind != UiNodeKind::StandbyRow)
        {
            continue;
        }
        const bool active = index++ == selected;
        if (active != ((n.flags & kFlagSelected) != 0U))
        {
            const auto mask = grid ? (kFlagSelected | kFlagAccent) : kFlagSelected;
            n.flags = static_cast<std::uint8_t>(active ? n.flags | mask : n.flags & ~mask);
            Damage(tracker, n, grid ? 6 : 2);
        }
        if (grid && n.angleDeg != animator.SwirlAngleDeg())
        {
            n.angleDeg = animator.SwirlAngleDeg();
            if (n.flags & kFlagActive)
            {
                tracker.MarkDirty({static_cast<std::int16_t>(n.x + 57),
                                   static_cast<std::int16_t>(n.y - 1 + 3 * n.i2), 16, 16});
            }
        }
    }
    return found && selected < index;
}
} // namespace

bool DesktopShell::UpdateRetained(UiTree& tree) noexcept
{
    if (m_dirty || !m_hasFullFrameRendered || !tree.OwnedBy(this) ||
        (m_liveCtx && m_liveCtx->commsDirty) ||
        (m_animator.IsAnimating() && !m_animator.FocusOnly()) ||
        (!m_focusDamage && m_dirtyTracker.Empty()))
    {
        return false;
    }
    bool footer = false;
    for (const auto& r : m_dirtyTracker.Rects())
    {
        if (r.bottom() > 24 && r.top() < 214)
        {
            return false;
        }
        footer |= r.top() >= 214;
    }
    for (auto id = tree.Node(tree.Root()).firstChild; id != kInvalidNode;
         id = tree.Node(id).nextSibling)
    {
        auto& n = tree.Node(id);
        if (n.kind == UiNodeKind::StatusHeader)
        {
            n.i1 = m_statusBar.m_batteryPercent;
            n.i2 = (n.i2 & ~(0x200 | kStatusBatteryLow | kStatusBatteryUnknown)) |
                   chrome::BatteryFlags(*this);
        }
        if (footer && n.kind == UiNodeKind::SoftKeyBar && n.text1.length)
        {
            std::array<char, 16U> clock{};
            chrome::FormatClock(m_statusBar.m_hour, m_statusBar.m_minute, IsRussian(), clock);
            if (!tree.ReplaceText(n.text1,
                                  m_liveCtx && !m_liveClock.synced ? "--:--" : clock.data()))
            {
                return false;
            }
        }
    }
    return !m_focusDamage ||
           MoveFocus(tree, m_dirtyTracker, m_animator,
                     m_viewMode == ShellViewMode::HomeGrid ? m_standbyFocus : m_homeCursor);
}
void DesktopShell::SetLiveWallClock(const LiveWallClockSnapshot& c) noexcept
{
    const bool hmChg = (m_liveClock.synced != c.synced) || (m_liveClock.hour != c.hour) ||
                       (m_liveClock.minute != c.minute);
    const bool dateChg = (m_liveClock.year != c.year) || (m_liveClock.month != c.month) ||
                         (m_liveClock.day != c.day) || (m_liveClock.weekday != c.weekday);
    const bool secChg = (m_viewMode == ShellViewMode::ActiveApp) &&
                        (m_activeApp == ActiveAppId::Clock) && (m_liveClock.second != c.second);
    m_liveClock = c;
    if (!hmChg && !dateChg && !secChg)
    {
        return;
    }
    if (dateChg || secChg || m_viewMode == ShellViewMode::HomeGrid)
    {
        MarkDirty();
        return;
    }
    MarkDirtyRect({0, 0, kDisplayWidth, 24U});
    MarkDirtyRect({0, 214, kDisplayWidth, 26U});
}

void DesktopShell::SetInputLayout(bool russian) noexcept
{
    m_inputLanguage = russian ? 'R' : 'E';
    SyncStatusBar(m_lastNowMs);
    MarkDirty();
}

void DesktopShell::SetBatteryState(std::uint8_t percent, bool charging, bool valid, bool lowWarning,
                                   bool critical) noexcept
{
    const std::uint8_t clamped = valid ? std::min<std::uint8_t>(percent, 100U) : 0U;
    const bool low = valid && (lowWarning || clamped <= 15U);
    critical = valid && critical;
    charging = valid && charging;
    const ShellBatteryState next{clamped, charging, valid, low, critical};
    if (m_battery == next)
        return;
    m_battery = next;
    SyncStatusBar(m_lastNowMs);
    (m_viewMode == ShellViewMode::ActiveApp && m_activeApp == ActiveAppId::Profiles)
        ? MarkDirty()
        : MarkDirtyRect({296, 0, 24U, 24U});
}

void DesktopShell::SetPowerTelemetry(const ShellPowerTelemetry& telemetry) noexcept
{
    if (telemetry != m_powerTelemetry)
    {
        m_powerTelemetry = telemetry;
        if (m_activeApp == ActiveAppId::Profiles)
        {
            MarkDirty();
        }
    }
}

} // namespace gbx::apps::desktop_shell
