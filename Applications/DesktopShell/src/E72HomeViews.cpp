/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project | Layer 4 DesktopShell | E72HomeViews.cpp
 */
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Foundation/Format.hpp"
#include <algorithm>
#include <array>

namespace gbx::apps::desktop_shell
{
namespace
{
using namespace api::user_interface::tree;
using api::graphics::e72::E72IconId;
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
    ActiveAppId::MailClient, ActiveAppId::Clock,     ActiveAppId::OfflineMaps,
    ActiveAppId::PocketPim,  ActiveAppId::RssReader, ActiveAppId::None,
};

constexpr std::array<ActiveAppId, 6U> kPersShortcutApps{
    ActiveAppId::MediaPlayer, ActiveAppId::MailClient,           ActiveAppId::OfflineMaps,
    ActiveAppId::Emulators,   ActiveAppId::TelegramCommunicator, ActiveAppId::None,
};

constexpr std::array<StandbyRowSpec, 5U> kBizRows{{
    {E72IconId::Email, "Set up e-mail", "Настроить почту", ActiveAppId::MailClient},
    {E72IconId::Messaging, "Mail: not configured", "Почта: не настроена", ActiveAppId::MailClient},
    {E72IconId::Calendar, "No more entries today", "Нет событий сегодня", ActiveAppId::PocketPim},
    {E72IconId::ChatIcon, "LoRa Mesh / Chat", "LoRa Mesh / Чат", ActiveAppId::MeshCommunicator},
    {E72IconId::WifiOff, "Wi-Fi: offline", "Wi-Fi: офлайн", ActiveAppId::Profiles},
}};

constexpr std::array<StandbyRowSpec, 5U> kPersRows{{
    {E72IconId::Music, "Music library", "Фонотека", ActiveAppId::MediaPlayer},
    {E72IconId::Telegram, "Telegram: offline", "Telegram: офлайн",
     ActiveAppId::TelegramCommunicator},
    {E72IconId::Calendar, "No more entries today", "Нет событий сегодня", ActiveAppId::PocketPim},
    {E72IconId::ChatIcon, "LoRa Mesh", "Сеть LoRa Mesh", ActiveAppId::MeshCommunicator},
    {E72IconId::WifiOff, "Wi-Fi: offline", "Wi-Fi: офлайн", ActiveAppId::Profiles},
}};

std::array<TaskEntry, 4U> g_taskEntries{};
foundation::StaticString<40U> g_bridgeRowBuf{};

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
            return OpenMainMenu(nowMs);
        if (target == ActiveAppId::None)
            return SetHomeMode(m_homeMode == E72HomeMode::Business ? E72HomeMode::Personal
                                                                   : E72HomeMode::Business,
                               nowMs);
        OpenApp(target, nowMs);
        if (m_standbyFocus == 10U && target == ActiveAppId::Profiles)
            m_activeSubTab = 4U;
        else if (m_standbyFocus == 3U && m_homeMode == E72HomeMode::Business &&
                 target == ActiveAppId::PocketPim)
            m_activeSubTab = 1U;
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
    const bool gliding = (offsetX == 0 && m_animator.FocusActive());
    if (gliding)
    {
        const auto fr = m_animator.CurrentFocusRect(StandbyFocusRect(m_standbyFocus));
        static_cast<void>(b.AddAbsolute(body, UiNodeKind::SelectionCard, fr.x, fr.y, fr.w, fr.h));
    }
    const auto glideFlag = static_cast<std::uint8_t>(
        gliding ? static_cast<std::uint8_t>(api::user_interface::tree::kFlagAccent) : 0U);
    for (std::size_t i = 0U; i < 6U; ++i)
    {
        auto& sn = b.Tree().Node(b.AddAbsolute(
            body, UiNodeKind::StandbyShortcut,
            static_cast<std::int16_t>(76 + static_cast<std::int32_t>(i) * 39 + offsetX), 25, 39,
            36));
        sn.icon = shortcuts[i];
        sn.flags |=
            (m_standbyFocus == i) ? static_cast<std::uint8_t>(kFlagSelected | glideFlag) : 0U;
    }
    b.Tree()
        .Node(b.AddAbsolute(body, UiNodeKind::Panel, static_cast<std::int16_t>(65 + offsetX), 65,
                            254, 114))
        .alpha = 51U;
    const auto& rows = (mode == E72HomeMode::Business) ? kBizRows : kPersRows;
    for (std::size_t i = 0U; i < rows.size(); ++i)
    {
        const NodeId r = b.AddAbsolute(
            body, UiNodeKind::StandbyRow, static_cast<std::int16_t>(65 + offsetX),
            static_cast<std::int16_t>(64 + static_cast<std::int32_t>(i) * 23), 254, 23);
        auto& rn = b.Tree().Node(r);
        rn.icon = rows[i].icon;
        rn.flags |= (m_standbyFocus == (6U + i))
                        ? static_cast<std::uint8_t>(kFlagSelected | glideFlag)
                        : 0U;
        std::string_view rowText = Tr(rows[i].en, rows[i].ru);
        if (m_liveCtx != nullptr && i == 0U && mode == E72HomeMode::Business)
            rowText = m_liveCtx->bridgeStatus.bridgeConnected
                          ? Tr("Mail: Bridge online", "Почта: Bridge онлайн")
                          : Tr("Mail: Connect Bridge", "Почта: подключить Bridge");
        else if (m_liveCtx != nullptr && i == 1U)
            rowText = (mode == E72HomeMode::Business)
                          ? (m_liveCtx->bridgeStatus.bridgeConnected ? Tr("Mail: synced", "Почта: онлайн")
                                                                     : Tr("Mail: offline", "Почта: офлайн"))
                          : (m_liveCtx->bridgeStatus.bridgeConnected ? Tr("Telegram: synced", "Telegram: онлайн")
                                                                     : Tr("Telegram: offline", "Telegram: офлайн"));
        else if (m_liveCtx != nullptr && i == 4U &&
                 (m_liveCtx->bridgeStatus.bridgeConnected || m_liveCtx->bridgeStatus.wifiConnected))
        {
            const auto& bs = m_liveCtx->bridgeStatus;
            rn.icon = E72IconId::Internet;
            std::array<char, 40U> bb{};
            foundation::BufferWriter bw{bb};
            bw.write(bs.bridgeConnected ? Tr("Bridge online", "Bridge онлайн")
                                        : Tr("Wi-Fi connected", "Wi-Fi подключен"));
            if (bs.pendingOutbox > 0U) bw.write(" (").write_u64(bs.pendingOutbox).write(")");
            (void)g_bridgeRowBuf.assign(bw.view()), rowText = g_bridgeRowBuf.view();
        }
        b.SetTexts(r, rowText);
    }
    if (m_liveCtx == nullptr)
        (void)b.AddAbsolute(body, UiNodeKind::VoicemailPill,
                            static_cast<std::int16_t>(234 + offsetX), 190, 76, 22);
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
