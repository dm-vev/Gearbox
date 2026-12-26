/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   E72HomeViews.cpp
 * Desktop shell home screen rendering across Business, Personal, and Basic modes.
 */
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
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

struct StandbyRowSpec
{
    E72IconId icon;
    std::string_view en;
    std::string_view ru;
    ActiveAppId app;
};

struct TaskEntry
{
    E72IconId icon;
    std::string_view label;
};

constexpr std::array<E72IconId, 6U> kBizShortcuts{
    E72IconId::Messaging, E72IconId::Clock,    E72IconId::Maps,
    E72IconId::Notes,     E72IconId::Internet, E72IconId::Profiles,
};

constexpr std::array<E72IconId, 6U> kPersShortcuts{
    E72IconId::Music, E72IconId::Messaging, E72IconId::Maps,
    E72IconId::Games, E72IconId::Telegram,  E72IconId::Profiles,
};

constexpr std::array<ActiveAppId, 6U> kBizShortcutApps{
    ActiveAppId::MailClient,  ActiveAppId::PocketPim, ActiveAppId::OfflineMaps,
    ActiveAppId::FileManager, ActiveAppId::RssReader, ActiveAppId::None,
};

constexpr std::array<ActiveAppId, 6U> kPersShortcutApps{
    ActiveAppId::MediaPlayer, ActiveAppId::MailClient,           ActiveAppId::OfflineMaps,
    ActiveAppId::Emulators,   ActiveAppId::TelegramCommunicator, ActiveAppId::None,
};

constexpr std::array<StandbyRowSpec, 5U> kBizRows{{
    {E72IconId::Email, "Set up e-mail", "Настроить почту", ActiveAppId::MailClient},
    {E72IconId::Messaging, "Google Mail (2)", "Почта (2 новых)", ActiveAppId::MailClient},
    {E72IconId::Calendar, "No more entries today", "Нет событий сегодня", ActiveAppId::PocketPim},
    {E72IconId::ChatIcon, "LoRa Mesh / Chat", "LoRa Mesh / Чат", ActiveAppId::MeshCommunicator},
    {E72IconId::WifiOff, "WLAN scanning off", "Поиск WLAN выкл.", ActiveAppId::Profiles},
}};

constexpr std::array<StandbyRowSpec, 5U> kPersRows{{
    {E72IconId::Music, "Music library", "Фонотека", ActiveAppId::MediaPlayer},
    {E72IconId::Telegram, "Telegram (2)", "Telegram (2 новых)", ActiveAppId::TelegramCommunicator},
    {E72IconId::Calendar, "No more entries today", "Нет событий сегодня", ActiveAppId::PocketPim},
    {E72IconId::ChatIcon, "LoRa Mesh", "Сеть LoRa Mesh", ActiveAppId::MeshCommunicator},
    {E72IconId::WifiOff, "WLAN scanning off", "Поиск WLAN выкл.", ActiveAppId::Profiles},
}};

std::array<TaskEntry, 4U> g_taskEntries{};

[[nodiscard]] E72IconId TaskIconForApp(ActiveAppId app) noexcept
{
    switch (app)
    {
    case ActiveAppId::TelegramCommunicator:
        return E72IconId::Telegram;
    case ActiveAppId::MeshCommunicator:
        return E72IconId::Mesh;
    case ActiveAppId::MailClient:
        return E72IconId::Email;
    case ActiveAppId::OfflineMaps:
        return E72IconId::Maps;
    case ActiveAppId::MediaPlayer:
        return E72IconId::Music;
    case ActiveAppId::PocketPim:
        return E72IconId::Calendar;
    case ActiveAppId::Shell:
    case ActiveAppId::Terminal:
        return E72IconId::Terminal;
    case ActiveAppId::FileManager:
        return E72IconId::Files;
    case ActiveAppId::SecurityVault:
        return E72IconId::Security;
    case ActiveAppId::Calculator:
        return E72IconId::Calc;
    case ActiveAppId::Clock:
        return E72IconId::Clock;
    default:
        return E72IconId::Games;
    }
}

[[nodiscard]] std::string_view TaskLabelForApp(ActiveAppId app, bool ru) noexcept
{
    if (app == ActiveAppId::TelegramCommunicator)
    {
        return ru ? "Телеграм" : "Telegram";
    }
    if (app == ActiveAppId::MeshCommunicator)
    {
        return ru ? "Сеть" : "Mesh";
    }
    if (app == ActiveAppId::PocketPim)
    {
        return ru ? "Календарь" : "Calendar";
    }
    if (app == ActiveAppId::Calculator)
    {
        return ru ? "Калькул." : "Calc";
    }
    if (app == ActiveAppId::Clock)
    {
        return ru ? "Часы" : "Clock";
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
        return {static_cast<std::int16_t>(76 + static_cast<std::int32_t>(focus) * 39), 25, 39, 36};
    }
    return {65, static_cast<std::int16_t>(64 + static_cast<std::int32_t>(focus - 6U) * 23), 254,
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
    if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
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
    {
        const ActiveAppId target = ResolveStandbyApp(m_homeMode, m_standbyFocus);
        if (m_homeMode == E72HomeMode::Basic)
        {
            OpenMainMenu(nowMs);
        }
        else if (target == ActiveAppId::None)
        {
            SetHomeMode((m_homeMode == E72HomeMode::Business) ? E72HomeMode::Personal
                                                              : E72HomeMode::Business,
                        nowMs);
        }
        else
        {
            OpenApp(target, nowMs);
        }
        return;
    }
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

void DesktopShell::BuildStandbyNodes(UiBuilder& b, NodeId body, E72HomeMode mode,
                                     std::int32_t offsetX) const noexcept
{
    if (mode == E72HomeMode::Basic)
    {
        return;
    }
    const NodeId clk = b.AddAbsolute(body, UiNodeKind::AnalogClock,
                                     static_cast<std::int16_t>(3 + offsetX), 28, 58, 57);
    b.Tree().Node(clk).i0 = m_statusBar.m_hour;
    b.Tree().Node(clk).i1 = m_statusBar.m_minute;

    const auto& shortcuts = (mode == E72HomeMode::Business) ? kBizShortcuts : kPersShortcuts;
    for (std::size_t i = 0U; i < 6U; ++i)
    {
        const NodeId sc = b.AddAbsolute(
            body, UiNodeKind::StandbyShortcut,
            static_cast<std::int16_t>(76 + static_cast<std::int32_t>(i) * 39 + offsetX), 25, 39,
            36);
        auto& sn = b.Tree().Node(sc);
        sn.icon = shortcuts[i];
        if (m_standbyFocus == i)
        {
            sn.flags |= kFlagSelected;
        }
    }

    const NodeId tray = b.AddAbsolute(body, UiNodeKind::Panel,
                                      static_cast<std::int16_t>(65 + offsetX), 65, 254, 114);
    b.Tree().Node(tray).alpha = 51U;

    const auto& rows = (mode == E72HomeMode::Business) ? kBizRows : kPersRows;
    for (std::size_t i = 0U; i < rows.size(); ++i)
    {
        const NodeId r = b.AddAbsolute(
            body, UiNodeKind::StandbyRow, static_cast<std::int16_t>(65 + offsetX),
            static_cast<std::int16_t>(64 + static_cast<std::int32_t>(i) * 23), 254, 23);
        auto& rn = b.Tree().Node(r);
        rn.icon = rows[i].icon;
        if (m_standbyFocus == (6U + i))
        {
            rn.flags |= kFlagSelected;
        }
        b.SetTexts(r, Tr(rows[i].en, rows[i].ru));
    }

    static_cast<void>(b.AddAbsolute(body, UiNodeKind::VoicemailPill,
                                    static_cast<std::int16_t>(234 + offsetX), 190, 76, 22));
}

void DesktopShell::BuildHomeNodes(UiBuilder& b, NodeId body) const noexcept
{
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
    for (std::size_t i = 0U; i < 4U; ++i)
    {
        g_taskEntries[i] = {TaskIconForApp(m_recentApps[i]),
                            TaskLabelForApp(m_recentApps[i], IsRussian())};
    }
    const NodeId tc = b.AddAbsolute(screen, UiNodeKind::TaskCarousel, 22, 58, 276, 120);
    auto& tn = b.Tree().Node(tc);
    tn.i0 = 4;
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
        m_viewMode = ShellViewMode::HomeGrid;
        return;
    case ShellKey::Left:
    case ShellKey::Right:
        m_taskCursor = (m_taskCursor + ((ev.key == ShellKey::Left) ? 3U : 1U)) % 4U;
        return;
    case ShellKey::Enter:
        OpenApp(m_recentApps[m_taskCursor], nowMs);
        return;
    default:
        return;
    }
}
} // namespace gbx::apps::desktop_shell
