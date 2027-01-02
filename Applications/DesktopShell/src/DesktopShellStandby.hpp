/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellStandby.hpp
 */
#pragma once

#include "DesktopShellMenuDefs.hpp"
#include "DesktopShellPimLayout.hpp"
#include "gbx/Applications/PocketPim/PimStorageSync.hpp"
#include <algorithm>

namespace gbx::apps::desktop_shell::standby
{
[[nodiscard]] inline e72_ui::AnimRect FocusRect(std::size_t focus) noexcept
{
    if (focus < 6U)
    {
        return {static_cast<std::int16_t>(76 + static_cast<std::int32_t>(focus) * 39), 24, 39, 35};
    }
    return {65, static_cast<std::int16_t>(62 + static_cast<std::int32_t>(focus - 6U) * 23), 254,
            23};
}

[[nodiscard]] inline ActiveAppId ResolveApp(bool business, std::size_t focus) noexcept
{
    using namespace menu_defs;
    const auto& shortcuts = business ? kBizShortcutApps : kPersShortcutApps;
    if (focus < shortcuts.size())
        return shortcuts[focus];
    const auto& rows = business ? kBizRows : kPersRows;
    return rows[std::min(focus - shortcuts.size(), rows.size() - 1U)].app;
}

// Reuse the idle application arena, never the MCU stack, for the calendar decoder.
struct CalendarScratch
{
    pocket_pim::PimNotebookModel model{};
    std::array<char, pocket_pim::PimStorageSync::kCalendarBufferBytes> bytes{};
};

inline void NextEvent(LiveAgenda& agenda, const LiveWallClockSnapshot& clock,
                      const pocket_pim::PimNotebookModel& model) noexcept
{
    const views::pim_layout::Week week{clock};
    const int today = (clock.weekday + 6) % 7;
    int earliest = INT32_MAX;
    pocket_pim::CalendarEvent best{};
    for (std::size_t i = 0; i < model.GetEventCount(); ++i)
    {
        const auto item = model.GetEventAt(i);
        if (!item)
        {
            continue;
        }
        const int day = week.Index(item->dayKey);
        if (day < today || (day == today && item->startMinute < agenda.minute))
        {
            continue;
        }
        if (day < earliest || (day == earliest && item->startMinute < best.startMinute))
        {
            best = *item;
            earliest = day;
        }
    }
    if (earliest == INT32_MAX)
    {
        return;
    }
    std::array<char, 64U> text{};
    foundation::BufferWriter out{text};
    if (earliest != today)
    {
        const auto date =
            views::pim_layout::Week::DateTime::civil_from_days(week.monday + earliest);
        out.write_u64(date.day).write("/").write_u64(date.month).write(" ");
    }
    const auto minute = best.startMinute % 60U;
    out.write_u64(best.startMinute / 60U).write(minute < 10U ? ":0" : ":").write_u64(minute);
    (void)agenda.next.assign(out.write(" ").write(best.title.view()).view());
}

inline void LoadAgenda(LiveAgenda& agenda, const LiveWallClockSnapshot& clock,
                       pocket_pim::IPimStoragePort& port, CalendarScratch& scratch) noexcept
{
    using Sync = pocket_pim::PimStorageSync;
    scratch.model.Clear();
    agenda.available =
        Sync::LoadFile(Sync::kCalendarPath, scratch.model, port, scratch.bytes).is_ok();
    if (agenda.available)
        NextEvent(agenda, clock, scratch.model);
}

inline std::string_view Network(const DesktopShell& sh, foundation::BufferWriter& out) noexcept
{
    const auto& link = sh.LiveContext()->bridgeStatus;
    if (sh.ActiveProfile() == profiles::ProfileId::Airplane)
    {
        return sh.Tr("Wi-Fi off", "Wi-Fi выкл.");
    }
    const auto ssid = sh.Security().m_oobe.m_wifiSsid.view();
    if (link.wifiConnected && !ssid.empty())
    {
        out.write(ssid).write(" · ");
    }
    out.write(link.bridgeConnected ? sh.Tr("Bridge online", "Bridge онлайн")
              : link.wifiConnected ? sh.Tr("Wi-Fi connected", "Wi-Fi подключен")
                                   : sh.Tr("Wi-Fi disconnected", "Wi-Fi отключен"));
    if (link.pendingOutbox)
    {
        out.write(" (").write_u64(link.pendingOutbox).write(")");
    }
    return out.view();
}

inline bool TelegramRow(const LiveIndicators& data, bool business) noexcept
{
    return business && data.telegram && !data.mesh;
}

inline std::string_view Row(const DesktopShell& sh, const LiveIndicators& data,
                            const LiveAgenda& agenda, bool business, std::size_t index,
                            foundation::BufferWriter& out) noexcept
{
    const auto count = [&](std::string_view label, std::uint16_t n)
    { return out.write(label).write(" (").write_u64(n).write(")").view(); };
    switch (index)
    {
    case 0:
        if (!business)
        {
            return sh.Tr("Music library", "Фонотека");
        }
        return data.mailAvailable ? sh.Tr("Inbox", "Входящие")
                                  : sh.Tr("Mail unavailable", "Почта недоступна");
    case 1:
        if (business)
        {
            return data.mail ? count(sh.Tr("Mail", "Почта"), data.mail)
                             : sh.Tr("No unread mail", "Нет новых писем");
        }
        return data.telegram ? count("Telegram", data.telegram)
               : !data.telegramAvailable ? sh.Tr("Telegram unavailable", "Telegram недоступен")
               : data.bridgeOnline ? sh.Tr("Telegram · no unread", "Telegram · нет новых")
                                   : sh.Tr("Telegram offline", "Telegram не в сети");
    case 2:
        if (!agenda.available)
        {
            return sh.Tr("Calendar unavailable", "Календарь недоступен");
        }
        return agenda.next.empty() ? sh.Tr("No more entries today", "Нет событий сегодня")
                                   : agenda.next.view();
    case 3:
        if (data.mesh || TelegramRow(data, business))
        {
            if (data.mesh)
            {
                count("Mesh", data.mesh);
            }
            if (business && data.telegram)
            {
                count(data.mesh ? " · Telegram" : "Telegram", data.telegram);
            }
            return out.view();
        }
        return !data.meshAvailable ? sh.Tr("Mesh unavailable", "Сеть недоступна")
               : data.meshFresh ? sh.Tr("LoRa · signal received", "LoRa · есть сигнал")
               : data.meshReceiving ? sh.Tr("LoRa · listening", "LoRa · приём")
                                    : sh.Tr("LoRa offline", "LoRa не в сети");
    default:
        return Network(sh, out);
    }
}
} // namespace gbx::apps::desktop_shell::standby
