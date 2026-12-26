/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellSeeds.hpp
 *
 * Immutable read-only seed tables shared by Shell, AI Assist, and Converter views.
 */

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>
#include <utility>

namespace gbx::apps::desktop_shell::views::seeds
{

using SV = std::string_view;

inline constexpr std::array<SV, 7U> kShellOptions{
    "New tab",      "Send Ctrl+C",  "Send Esc",       "Font size",
    "Color scheme", "Clear buffer", "Save log to SD",
};

inline constexpr std::array<SV, 7U> kSshSeedLines{
    "ops@bridge:~$ systemctl status relay",
    "* relay.service - Gearbox6 relay",
    "Loaded: loaded (enabled)",
    "Active: active (running) 2h 14min",
    "Main PID: 418 (relay)",
    "15:52:01 bridge relay[418]: started",
    "18:06:01 bridge relay[418]: link up",
};

inline constexpr std::array<SV, 8U> kUartSeedLines{
    "ESP-ROM:esp32s3-20210327", "[INF] Gearbox6 r0.4 boot",  "[INF] PSRAM 8MB ok",
    "[INF] SD mounted 32GB",    "[INF] SX1262 EU868 ok",     "[INF] RX 868.1 MHz  SF7  BW125",
    "[WRN] RSSI -114 dBm",      "[INF] Packet 418 received",
};

inline constexpr std::array<std::pair<SV, SV>, 8U> kAiReplies{{
    {"alex", "Meet at the north gate at 8:30 am. Bring a radio and spare batteries."},
    {"summarize", "Meet at the north gate at 8:30 am. Bring a radio and spare batteries."},
    {"draft", "Copy that, I will be at the north gate at 8:30 am with spare cells."},
    {"lora", "EU868 Ch0: 3 nodes active, avg RSSI -72 dBm, 0 packet drops."},
    {"mesh", "EU868 Ch0: 3 nodes active, avg RSSI -72 dBm, 0 packet drops."},
    {"translate", "RU->EN: Ready for field relay check at 08:30."},
    {"diff", "C++20 diff clean: zero heap, -fno-exceptions, static pools OK."},
    {"brief", "Morning brief: 2 unread emails, 18 RSS items, battery 82%."},
}};

inline constexpr std::array<SV, 7U> kAiOpts{
    "New chat",     "Switch model ▸", "Go offline",  "Clear context",
    "Save as Note", "Copy reply",     "Token stats",
};

inline constexpr std::array<SV, 16U> kCalcKeys{
    "7", "8", "9", "/", "4", "5", "6", "*", "1", "2", "3", "-", "0", ".", "+/-", "+",
};

inline constexpr std::array<SV, 6U> kSrcUnits{
    "Kilometres", "Kilograms", "Celsius", "km/h", "Megabytes", "dBm",
};

inline constexpr std::array<SV, 6U> kDstUnits{
    "Miles", "Pounds", "Fahrenheit", "Knots", "Mebibytes", "mW",
};

inline constexpr std::array<SV, 7U> kConvOpts{
    "Length", "Mass", "Temperature", "Speed", "Data size", "Radio dBm <-> mW", "Swap units",
};

inline constexpr std::array<SV, 7U> kMailOpts{
    "Reply", "Reply all", "Forward", "New email", "Mark unread", "Delete", "Sync now",
};

inline constexpr std::array<std::int64_t, 10U> kDbmTable{
    100, 126, 158, 200, 251, 316, 398, 501, 631, 794,
};

struct MailSeedEntry
{
    std::uint8_t folder;
    std::uint8_t flags;
    std::uint64_t ts;
    SV sender, recipient, subject, snippet;
};

inline constexpr std::uint64_t kSeedDayMs = 86400000ULL;
inline constexpr std::array<MailSeedEntry, 6U> kMailSeeds{{
    {0U, 1U, kSeedDayMs + 592ULL * 60000ULL, "Mira Chen <mira@example.org>", "Alex Morgan",
     "Ridge relay log",
     "Hi Alex, Ridge relay is back online. Attached morning log. Check lookout signal?"},
    {0U, 0U, kSeedDayMs + 511ULL * 60000ULL, "Jon Bell <jon@example.org>", "Alex Morgan",
     "Spare battery for Saturday?", "Bringing two spare 18650 cells for the ridge hike."},
    {0U, 5U, 1166ULL * 60000ULL, "North Loop Club <club@northloop.org>", "Alex Morgan",
     "Winter trail map",
     "Updated offline OSM tiles for the North Loop trail are ready on SD:/maps."},
    {0U, 0U, 968ULL * 60000ULL, "Lena Ortiz <lena@example.org>", "Alex Morgan",
     "Photos from the lookout", "Uploaded six lookout panoramas and relay alignment notes."},
    {2U, 0U, kSeedDayMs + 605ULL * 60000ULL, "Alex Morgan", "team@northloop.org",
     "Daily LoRa Checkin", "T-Deck Plus link nominal, 18h battery left."},
    {1U, 1U, kSeedDayMs + 550ULL * 60000ULL, "Alex Morgan", "Mira Chen <mira@example.org>",
     "Re: Night Watch Schedule", "Confirmed 02:00 UTC relay check. Latency under 180 ms."},
}};

inline constexpr std::array<SV, 4U> kWorldCities{"Moscow", "London", "Tokyo", "New York"};
inline constexpr std::array<SV, 4U> kWorldZones{"UTC+3 · Today", "UTC+0 · Today", "UTC+9 · Today",
                                                "UTC-5 · Today"};

[[nodiscard]] inline std::int64_t ConvertUnitFixed(std::uint8_t type, bool swap,
                                                   std::int64_t v) noexcept
{
    constexpr std::int64_t kF[5]{621371LL, 2204623LL, 0LL, 539957LL, 953674LL};
    constexpr std::int64_t kR[5]{1609344LL, 453592LL, 0LL, 1852000LL, 1048576LL};
    const std::uint8_t t = static_cast<std::uint8_t>(type % 6U);
    if (t < 5U)
    {
        return (t == 2U) ? (swap ? ((v - 3200) * 5) / 9 : (v * 9) / 5 + 3200)
                         : (v * (swap ? kR[t] : kF[t]) + 500000LL) / 1000000LL;
    }
    const std::int32_t c = std::clamp<std::int32_t>(static_cast<std::int32_t>(v / 100), -20, 40);
    const std::int32_t rem = c % 10;
    std::int64_t mw =
        swap ? (v > 0 ? 1000 : 0) : kDbmTable[static_cast<std::size_t>(rem < 0 ? rem + 10 : rem)];
    for (std::int32_t q = swap ? 0 : c / 10 - (rem < 0 ? 1 : 0); q != 0; q += q > 0 ? -1 : 1)
    {
        mw = q > 0 ? (mw < 100000000 ? mw * 10 : mw) : (mw / 10);
    }
    return mw;
}

} // namespace gbx::apps::desktop_shell::views::seeds
