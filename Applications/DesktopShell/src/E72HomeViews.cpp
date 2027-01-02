/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   E72HomeViews.cpp
 * Desktop shell home screen rendering across Business, Personal, and Basic modes.
 */
#include "DesktopShellMenuDefs.hpp"
#include "DesktopShellStandby.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Foundation/Format.hpp"
#include <algorithm>
#include <array>

namespace gbx::apps::desktop_shell
{
namespace
{
using api::graphics::e72::E72IconId;
using api::user_interface::tree::kFlagSelected;
using api::user_interface::tree::kFlagUseLightText;
using api::user_interface::tree::NodeId;
using api::user_interface::tree::UiBuilder;
using api::user_interface::tree::UiNodeKind;
using e72_ui::E72HomeMode;

using namespace menu_defs;
std::array<TaskEntry, 4U> g_taskEntries{};

[[nodiscard]] E72IconId TaskIconForApp(ActiveAppId app) noexcept
{
    using A = ActiveAppId;
    return (app == A::TelegramCommunicator)          ? E72IconId::Telegram
           : (app == A::MeshCommunicator)            ? E72IconId::Mesh
           : (app == A::MailClient)                  ? E72IconId::Email
           : (app == A::OfflineMaps)                 ? E72IconId::Maps
           : (app == A::MediaPlayer)                 ? E72IconId::Music
           : (app == A::PocketPim)                   ? E72IconId::Calendar
           : (app == A::Shell || app == A::Terminal) ? E72IconId::Terminal
           : (app == A::FileManager)                 ? E72IconId::Files
           : (app == A::SecurityVault)               ? E72IconId::Security
           : (app == A::Calculator)                  ? E72IconId::Calc
           : (app == A::Clock)                       ? E72IconId::Clock
           : (app == A::AiAssistant)                 ? E72IconId::Aichat
           : (app == A::RssReader)                   ? E72IconId::Rss
           : (app == A::BookReader)                  ? E72IconId::Reader
           : (app == A::Profiles)                    ? E72IconId::Profiles
                                                     : E72IconId::Games;
}

[[nodiscard]] std::string_view TaskLabelForApp(ActiveAppId app, bool ru) noexcept
{
    using A = ActiveAppId;
    if (app == A::TelegramCommunicator || app == A::MeshCommunicator || app == A::PocketPim ||
        app == A::Calculator || app == A::Clock)
    {
        return (app == A::TelegramCommunicator)
                   ? (ru ? "Телеграм" : "Telegram")
                   : ((app == A::MeshCommunicator)
                          ? (ru ? "Сеть" : "Mesh")
                          : ((app == A::PocketPim)
                                 ? (ru ? "Календарь" : "Calendar")
                                 : ((app == A::Calculator) ? (ru ? "Калькул." : "Calc")
                                                           : (ru ? "Часы" : "Clock"))));
    }
    for (const auto& entry : views::kApps)
    {
        if (entry.app == app)
        {
            return ru ? entry.ru : entry.en;
        }
    }
    return ru ? "Прилож." : "App";
}

[[nodiscard]] e72_ui::AnimRect StandbyFocusRect(std::size_t focus) noexcept
{
    if (focus < 6U)
    {
        return {static_cast<std::int16_t>(76 + static_cast<std::int32_t>(focus) * 39), 24, 39, 35};
    }
    return {65, static_cast<std::int16_t>(62 + static_cast<std::int32_t>(focus - 6U) * 23), 254,
            23};
}

[[nodiscard]] ActiveAppId ResolveStandbyApp(E72HomeMode mode, std::size_t focus) noexcept
{
    if (focus < 6U)
    {
        return (mode == E72HomeMode::Business) ? kBizShortcutApps[focus] : kPersShortcutApps[focus];
    }
    const auto& rows = (mode == E72HomeMode::Business) ? kBizRows : kPersRows;
    return rows[std::min(focus - 6U, rows.size() - 1U)].app;
}
} // namespace

void DesktopShell::SetHomeMode(E72HomeMode mode, std::uint64_t nowMs) noexcept
{
    if (mode != m_homeMode && mode != E72HomeMode::Basic && m_homeMode != E72HomeMode::Basic)
    {
        m_animator.StartModeSlide((mode == E72HomeMode::Personal) ? 1 : -1, nowMs);
    }
    m_homeMode = mode;
}

void DesktopShell::ActivateStandby(E72HomeMode mode, std::uint64_t nowMs) noexcept
{
    const bool business = mode == E72HomeMode::Business;
    if (mode == E72HomeMode::Basic)
        return OpenMainMenu(nowMs);
    if (m_standbyFocus == 10U)
    {
        StartWifiPicker(nowMs);
        return static_cast<void>(m_activeFolder = e72_ui::E72FolderId::Root);
    }
    const auto target = ResolveStandbyApp(mode, m_standbyFocus);
    if (target == ActiveAppId::None)
        return SetHomeMode(business ? E72HomeMode::Personal : E72HomeMode::Business, nowMs);
    if (m_standbyFocus == 9U && standby::TelegramRow(m_indicators, business))
        return OpenApp(ActiveAppId::TelegramCommunicator, nowMs);
    OpenApp(target, nowMs);
    if (target == ActiveAppId::PocketPim)
        m_activeSubTab = m_standbyFocus == 8U ? 3U : 1U;
}

void DesktopShell::HandleHomeInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    const auto prev = StandbyFocusRect(m_standbyFocus);
    if (ev.key == ShellKey::Left || ev.key == ShellKey::Right)
    {
        if (m_homeMode != E72HomeMode::Basic && m_standbyFocus < 6U)
        {
            const std::size_t step = (ev.key == ShellKey::Left) ? 5U : 1U;
            m_standbyFocus = (m_standbyFocus + step) % 6U;
            m_animator.StartFocusGlide(prev, StandbyFocusRect(m_standbyFocus), nowMs);
        }
        return;
    }
    if (m_homeMode != E72HomeMode::Basic && (ev.key == ShellKey::Up || ev.key == ShellKey::Down))
    {
        m_standbyFocus =
            (ev.key == ShellKey::Up)
                ? ((m_standbyFocus >= 7U) ? (m_standbyFocus - 1U)
                                          : ((m_standbyFocus == 6U) ? 0U : 10U))
                : ((m_standbyFocus < 6U) ? 6U
                                         : ((m_standbyFocus < 10U) ? (m_standbyFocus + 1U) : 0U));
        m_animator.StartFocusGlide(prev, StandbyFocusRect(m_standbyFocus), nowMs);
        return;
    }
    if (ev.key == ShellKey::Tab)
    {
        SetHomeMode((m_homeMode == E72HomeMode::Business) ? E72HomeMode::Personal
                                                          : E72HomeMode::Business,
                    nowMs);
        return;
    }
    if (ev.key == ShellKey::Menu ||
        (ev.key == ShellKey::Char && (ev.ascii == 'm' || ev.ascii == 'M')))
    {
        OpenMainMenu(nowMs);
        return;
    }
    if (ev.key == ShellKey::Back ||
        (ev.key == ShellKey::Char && (ev.ascii == 'h' || ev.ascii == 'H')))
    {
        m_taskCursor = 0U;
        m_viewMode = ShellViewMode::TaskSwitcher;
        return;
    }
    if (ev.key == ShellKey::Enter)
        return ActivateStandby(m_homeMode, nowMs);
    if (ev.key == ShellKey::Char && ev.ascii == ' ')
    {
        m_modalKind = MenuModalKind::MainMenu;
        m_modalCursor = 0U;
        m_animator.StartPopup(true, nowMs);
    }
    else if (ev.key == ShellKey::Char && ev.ascii >= 33 && ev.ascii <= 126)
    {
        m_searchQuery.clear();
        static_cast<void>(m_searchQuery.append_char(ev.ascii));
        m_searchCursor = 0U;
        m_viewMode = ShellViewMode::UniversalSearch;
    }
}

void DesktopShell::RefreshCalendar() noexcept
{
    if (m_viewMode != ShellViewMode::HomeGrid || m_homeMode == E72HomeMode::Basic)
        return;
    auto* port = m_liveCtx->pimPort;
    if (!port || !m_liveClock.synced)
    {
        m_agenda = {};
        return;
    }
    const auto day = m_liveClock.year * 10000U + m_liveClock.month * 100U + m_liveClock.day;
    const auto minute = static_cast<std::uint16_t>(m_liveClock.hour * 60U + m_liveClock.minute);
    if (m_agenda.source == port && m_agenda.day == day && m_agenda.minute == minute)
    {
        return;
    }
    if (m_activeApp == ActiveAppId::None && !m_activeStorageUsed)
    {
        m_agenda = {port, day, minute};
        auto* scratch = EmplaceActiveState<standby::CalendarScratch>();
        standby::LoadAgenda(m_agenda, m_liveClock, *port, *scratch);
        DestroyActiveState();
    }
}

void DesktopShell::BuildStandbyNodes(UiBuilder& b, NodeId body, E72HomeMode mode,
                                     std::int32_t offsetX) const noexcept
{
    if (mode == E72HomeMode::Basic)
    {
        return;
    }
    const auto add = [&](UiNodeKind kind, int x, int y, int w, int h) -> auto&
    {
        return b.Tree().Node(b.AddAbsolute(
            body, kind, static_cast<std::int16_t>(x + offsetX), static_cast<std::int16_t>(y),
            static_cast<std::int16_t>(w), static_cast<std::int16_t>(h)));
    };
    if (!m_liveCtx || m_liveClock.synced)
    {
        auto& clk = add(UiNodeKind::AnalogClock, 3, 26, 58, 57);
        clk.i0 = m_statusBar.m_hour;
        clk.i1 = m_statusBar.m_minute;
    }
    const auto& shortcuts = mode == E72HomeMode::Business ? kBizShortcuts : kPersShortcuts;
    for (int i = 0; i < 6; ++i)
    {
        auto& slot = add(UiNodeKind::StandbyShortcut, 76 + 39 * i, 24, 39, 35);
        slot.icon = shortcuts[i];
        if (m_standbyFocus == static_cast<std::size_t>(i))
        {
            slot.flags |= kFlagSelected;
        }
    }
    add(UiNodeKind::Panel, 65, 63, 254, 112).alpha =
        m_e72Theme == E72ThemeId::SilverWhite ? 48 : 51;
    const auto focus = m_animator.CurrentFocusRect(StandbyFocusRect(m_standbyFocus));
    add(UiNodeKind::SelectionCard, focus.x, focus.y, focus.w, focus.h);
    for (int i = 0; i < 6; ++i)
    {
        const bool notes = shortcuts[i] == E72IconId::Notes;
        const int side = notes ? 25 : 29;
        auto& icon =
            add(UiNodeKind::Icon, 81 + 39 * i + (notes ? 3 : 0), notes ? 29 : 27, side, side);
        icon.icon = shortcuts[i];
        icon.flags |= api::user_interface::tree::kFlagAccent;
        add(UiNodeKind::DottedDivider, 65, 61 + 23 * i, 255, 1);
    }
    const auto& rows = (mode == E72HomeMode::Business) ? kBizRows : kPersRows;
    for (std::size_t i = 0U; i < rows.size(); ++i)
    {
        const NodeId r = b.AddAbsolute(
            body, UiNodeKind::StandbyRow, static_cast<std::int16_t>(65 + offsetX),
            static_cast<std::int16_t>(62 + static_cast<std::int32_t>(i) * 23), 254, 23);
        auto& rn = b.Tree().Node(r);
        rn.icon = rows[i].icon;
        rn.font = api::graphics::e72::E72FontFace::Standby16Light;
        if (m_standbyFocus == (6U + i))
        {
            rn.flags |= kFlagSelected;
        }
        if (m_liveCtx && i == 4U && ActiveProfile() != ProfileId::Airplane &&
            (m_indicators.bridgeOnline ||
             m_statusBar.m_wifiMode == api::user_interface::StatusWifiMode::Connected))
        {
            rn.icon = E72IconId::Internet;
        }
        std::array<char, 96U> text{};
        foundation::BufferWriter writer{text};
        b.SetTexts(r, m_liveCtx ? standby::Row(*this, m_indicators, m_agenda,
                                               mode == E72HomeMode::Business, i, writer)
                                : Tr(rows[i].en, rows[i].ru));
    }
    if (!m_liveCtx || m_statusBar.m_unreadCount)
    {
        add(UiNodeKind::VoicemailPill, 234, 196, 76, 23);
    }
}
void DesktopShell::BuildHomeNodes(UiBuilder& b, NodeId body) const noexcept
{
    menu_defs::ConfigureHeader(b.Tree());
    const std::int32_t slideX = m_animator.ModeSlideOffsetX();
    if (slideX == 0)
    {
        BuildStandbyNodes(b, body, m_homeMode, 0);
        return;
    }
    const E72HomeMode other =
        (m_homeMode == E72HomeMode::Personal) ? E72HomeMode::Business : E72HomeMode::Personal;
    BuildStandbyNodes(b, body, other, (slideX > 0) ? (slideX - 320) : (slideX + 320));
    BuildStandbyNodes(b, body, m_homeMode, slideX);
}

void DesktopShell::BuildTaskSwitcherNodes(UiBuilder& b, NodeId screen) const noexcept
{
    const auto count = std::count_if(m_recentApps.begin(), m_recentApps.end(),
                                     [](auto app) { return app != ActiveAppId::None; });
    for (std::size_t i = 0U; i < static_cast<std::size_t>(count); ++i)
    {
        g_taskEntries[i] = {TaskIconForApp(m_recentApps[i]),
                            TaskLabelForApp(m_recentApps[i], IsRussian())};
    }
    const NodeId tc = b.AddAbsolute(screen, UiNodeKind::TaskCarousel, 22, 58, 276, 120);
    auto& tn = b.Tree().Node(tc);
    tn.i0 = static_cast<std::int32_t>(count);
    tn.i1 = static_cast<std::int32_t>(m_taskCursor);
    tn.userData = g_taskEntries.data();
    if (IsRussian())
    {
        tn.flags |= kFlagUseLightText;
    }
}

void DesktopShell::HandleTaskInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    switch (ev.key)
    {
    case ShellKey::Back:
        m_viewMode =
            m_activeApp == ActiveAppId::None ? ShellViewMode::HomeGrid : ShellViewMode::ActiveApp;
        return;
    case ShellKey::Left:
    case ShellKey::Right:
        do
        {
            m_taskCursor = (m_taskCursor + ((ev.key == ShellKey::Left) ? 3U : 1U)) % 4U;
        } while (m_recentApps[0] != ActiveAppId::None &&
                 m_recentApps[m_taskCursor] == ActiveAppId::None);
        return;
    case ShellKey::Enter:
        if (m_recentApps[m_taskCursor] == m_activeApp)
            m_viewMode = m_activeApp == ActiveAppId::None ? ShellViewMode::HomeGrid
                                                          : ShellViewMode::ActiveApp;
        else
            OpenApp(m_recentApps[m_taskCursor], nowMs);
        return;
    default:
        return;
    }
}
} // namespace gbx::apps::desktop_shell
