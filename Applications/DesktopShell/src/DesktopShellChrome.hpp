/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellChrome.hpp
 */
#pragma once
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Foundation/Format.hpp"
#include <algorithm>

namespace gbx::apps::desktop_shell::chrome
{
inline void FormatClock(std::uint8_t hour, std::uint8_t minute, bool ru24h,
                        std::span<char, 16U> out) noexcept
{
    const std::uint8_t h =
        ru24h ? hour : ((hour % 12U == 0U) ? 12U : static_cast<std::uint8_t>(hour % 12U));
    foundation::BufferWriter w{out};
    w.write((ru24h && h < 10U) ? "0" : "")
        .write_u64(h)
        .write(minute < 10U ? ":0" : ":")
        .write_u64(minute);
    if (!ru24h)
    {
        w.write(hour >= 12U ? " pm" : " am");
    }
}

inline std::string_view FormatHomeDate(const LiveWallClockSnapshot& clk, bool ru,
                                       std::span<char, 28U> out) noexcept
{
    constexpr std::array<std::string_view, 7U> kEn{"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    constexpr std::array<std::string_view, 7U> kRu{"Вс", "Пн", "Вт", "Ср", "Чт", "Пт", "Сб"};
    const std::uint8_t day = (clk.day >= 1U && clk.day <= 31U) ? clk.day : 1U;
    const std::uint8_t mon = (clk.month >= 1U && clk.month <= 12U) ? clk.month : 1U;
    const std::uint16_t yr = (clk.year >= 2000U) ? clk.year : 2026U;
    const std::string_view sep = ru ? "." : "/";
    foundation::BufferWriter w{out};
    w.write(ru ? kRu[clk.weekday % 7U] : kEn[clk.weekday % 7U]);
    w.write(day < 10U ? " 0" : " ").write_u64(day).write(sep);
    return w.write(mon < 10U ? "0" : "").write_u64(mon).write(sep).write_u64(yr).view();
}

[[nodiscard]] inline std::int32_t BatteryFlags(const DesktopShell& sh) noexcept
{
    using namespace api::user_interface::tree;
    if (!sh.BatteryKnown())
        return kStatusBatteryUnknown;
    const auto& bar = sh.StatusBar();
    return (bar.m_charging ? 0x200 : 0) | (bar.m_lowWarning ? kStatusBatteryLow : 0);
}

inline std::string_view AddHeader(const DesktopShell& sh, DesktopShell::UiBuilder& b,
                                  DesktopShell::NodeId screen, std::span<char, 16U> clock) noexcept
{
    using namespace api::user_interface;
    const auto& bar = sh.StatusBar();
    const bool live = sh.LiveContext() != nullptr;
    const bool flight = sh.ActiveProfile() == profiles::ProfileId::Airplane;
    const bool wifi = bar.m_wifiMode == StatusWifiMode::Connected;
    const bool timed = !live || sh.LiveClock().synced;
    std::array<char, 28U> dateBuf{};
    const auto date = sh.ViewMode() == ShellViewMode::HomeGrid && timed
                          ? FormatHomeDate(sh.LiveClock(), sh.IsRussian(), dateBuf)
                          : "";
    const std::int32_t extras = std::min<int>(bar.m_unreadCount, 255) | (wifi ? 0x100 : 0) |
                                BatteryFlags(sh) |
                                (sh.ViewMode() == ShellViewMode::LockScreen ? 0x400 : 0) |
                                (live ? tree::kStatusSevenBars : 0);
    const auto label = !live                                     ? "LoRa"
                       : wifi                                    ? "Wi-Fi"
                       : bar.m_radioMode == StatusRadioMode::Off ? ""
                                                                 : "LoRa";
    b.AddStatusHeader(screen, sh.ActiveTitle(), date, label, flight,
                      flight ? 0U : (live ? bar.m_rssiBars : 4U), bar.m_batteryPercent, extras);
    if (!timed)
    {
        return "--:--";
    }
    FormatClock(bar.m_hour, bar.m_minute, sh.IsRussian(), clock);
    return clock.data();
}
} // namespace gbx::apps::desktop_shell::chrome
