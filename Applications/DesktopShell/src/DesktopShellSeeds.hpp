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
#include <cmath>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Foundation/Format.hpp"
#include "gbx/Foundation/StaticString.hpp"

namespace gbx::apps::desktop_shell::views::seeds
{

using SV = std::string_view;

inline constexpr std::array<SV, 8U> kShellOptions{
    "Next tab",     "Cancel input", "Clear input",    "Font size",
    "Color scheme", "Clear buffer", "Save log to SD", "History",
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
    "Save as Note", "Prompts",        "Token stats",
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
    "Reply", "Folders", "Forward", "New email", "Toggle read", "Archive", "Save locally",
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
    if (swap)
    {
        if (v <= 0)
        {
            return -9900;
        }
        double m = static_cast<double>(v) / 100.0;
        int e2 = 0;
        while (m >= 1.41421356)
        {
            m *= 0.5, ++e2;
        }
        while (m < 0.70710678)
        {
            m *= 2.0, --e2;
        }
        const double z = (m - 1.0) / (m + 1.0), z2 = z * z;
        const double lnM = 2.0 * z * (1.0 + z2 * (1.0 / 3.0 + z2 * (0.2 + z2 / 7.0)));
        const double scaled =
            1000.0 * (lnM + static_cast<double>(e2) * 0.69314718056) * 0.4342944819;
        return static_cast<std::int64_t>(scaled >= 0.0 ? (scaled + 0.5) : (scaled - 0.5));
    }
    const std::int32_t c = std::clamp<std::int32_t>(static_cast<std::int32_t>(v / 100), -20, 40);
    const std::int32_t rem = c % 10;
    std::int64_t mw = kDbmTable[static_cast<std::size_t>(rem < 0 ? rem + 10 : rem)];
    for (std::int32_t q = c / 10 - (rem < 0 ? 1 : 0); q != 0; q += q > 0 ? -1 : 1)
    {
        mw = q > 0 ? (mw < 100000000 ? mw * 10 : mw) : (mw / 10);
    }
    return mw;
}

inline constexpr std::array<SV, 3U> kAlarmReps{"Mon-Fri", "Weekends", "Once"};

struct AlarmEntry
{
    std::uint8_t hour{7U}, minute{0U}, repeatIdx{0U};
    bool enabled{false};
};

[[nodiscard]] inline SV FmtHmAlarm(const AlarmEntry& a, std::span<char, 16U> out, bool edit = false,
                                   std::uint8_t fld = 0U) noexcept
{
    foundation::BufferWriter w{out};
    w.write(edit && !fld ? "[" : "").write(a.hour < 10U ? "0" : "").write_u64(a.hour);
    w.write(edit && !fld ? "]:" : ":").write(edit && fld ? "[" : "");
    w.write(a.minute < 10U ? "0" : "").write_u64(a.minute).write(edit && fld ? "]" : "");
    return w.view();
}

[[nodiscard]] inline SV FmtFixSeed(std::int64_t s, std::span<char, 28U> out,
                                   bool f2 = false) noexcept
{
    foundation::BufferWriter w{out};
    const std::int64_t m = s < 0 ? (w.write("-"), -s) : s;
    const auto f = static_cast<std::uint64_t>(m % 100);
    const std::uint64_t g = (f2 || f % 10U) ? f : f / 10U;
    w.write_u64(static_cast<std::uint64_t>(m / 100));
    return (f2 || f) ? w.write(f < 10U ? ".0" : ".").write_u64(g).view() : w.view();
}

[[nodiscard]] inline SV FmtClockT(std::uint64_t v, std::int32_t off, bool sw, bool plus,
                                  std::span<char, 20U> out) noexcept
{
    const std::uint64_t s = static_cast<std::uint64_t>(
        (static_cast<std::int64_t>(v % 86400ULL) + off * 3600 + 86400) % 86400);
    const std::uint64_t a = sw ? (v / 60000ULL) % 100ULL : s / 3600ULL;
    const std::uint64_t b = sw ? (v / 1000ULL) % 60ULL : (s % 3600ULL) / 60ULL;
    const std::uint64_t c = (v / 10ULL) % 100ULL;
    foundation::BufferWriter w{out};
    w.write(plus ? "+" : "").write(a < 10U ? "0" : "").write_u64(a);
    w.write(b < 10U ? ":0" : ":").write_u64(b);
    return sw ? w.write(c < 10U ? ".0" : ".").write_u64(c).view() : w.view();
}

struct DriveRootSpec
{
    SV name, path;
    bool amber;
};

struct FileRowItem
{
    foundation::StaticString<41U> name{}; // Full VFS basename plus directory slash.
    foundation::StaticString<20U> sizeDate{};
    SV sizeOnly{}, modified{}, typeLabel{};
    bool isDir{false};
};

struct FileSeedSpec
{
    SV name, sizeDate, sizeOnly, modified, typeLabel;
    bool isDir;
};

inline constexpr std::array<DriveRootSpec, 2U> kFileDrives{{
    {"Internal Flash", "/flash", false},
    {"microSD Card", "/sd", true},
}};

inline constexpr std::array<SV, 7U> kFileOptions{"Open",   "Copy",   "Paste",  "Move",
                                                 "Rename", "Delete", "Details"};

inline constexpr std::array<FileSeedSpec, 6U> kDefaultFiles{{
    {"z14/", "26 Dec", "--", "26 Dec 2026", "Folder", true},
    {"books/", "24 Dec", "--", "24 Dec 2026", "Folder", true},
    {"roms/", "21 Dec", "--", "21 Dec 2026", "Folder", true},
    {"relay_log.txt", "18 KB 26 Dec", "18 KB", "26 Dec 2026, 6:04 pm", "Plain text", false},
    {"track_01.gpx", "76 KB 25 Dec", "76 KB", "25 Dec 2026, 4:12 pm", "GPX track", false},
    {"backup.gbx", "1.2 MB 23 Dec", "1.2 MB", "23 Dec 2026, 9:40 am", "GBX package", false},
}};

inline void FillPreviewLines(std::span<foundation::StaticString<46U>> dst, std::size_t& outCount,
                             SV text) noexcept
{
    outCount = 0U;
    for (std::size_t pos = 0U; pos < text.size() && outCount < dst.size();)
    {
        const std::size_t nl = text.find('\n', pos);
        const std::size_t end = (nl == SV::npos) ? text.size() : nl;
        const auto line = text.substr(pos, end - pos);
        const auto take =
            line.empty()
                ? 0U
                : std::max<std::size_t>(1U, foundation::utf8::safe_prefix_length(line, 38U));
        (void)dst[outCount++].assign(text.substr(pos, take));
        pos += take + ((nl != SV::npos && pos + take == nl) ? 1U : 0U);
    }
}

struct CalcStateData
{
    std::int64_t ent{320}, sto{12450}, res{39840}, mem{4820}, amt{1250};
    char op{'*'};
    bool hasS{false}, fresh{true}, err{false}, memA{true}, dec{false}, swap{false}, optO{false};
    std::uint8_t dSc{10U}, foc{1U}, mBtn{0U}, cTyp{0U}, cRow{2U}, oCur{0U};
    foundation::StaticString<24U> expr{"124.5 * 3.2"};
    std::array<foundation::StaticString<24U>, 4U> tE{
        foundation::StaticString<24U>{"96.4 / 2"}, foundation::StaticString<24U>{"48.2 + 76.3"},
        foundation::StaticString<24U>{"16 / 5"}, foundation::StaticString<24U>{"124.5 * 3.2"}};
    std::array<foundation::StaticString<16U>, 4U> tR{
        foundation::StaticString<16U>{"48.20"}, foundation::StaticString<16U>{"124.5"},
        foundation::StaticString<16U>{"3.2"}, foundation::StaticString<16U>{"398.4"}};
};

inline void ApplyCalcKey(CalcStateData& st, char k) noexcept
{
    constexpr std::int64_t kFix = 100, kMax = 999999900;
    std::array<char, 28U> ab{}, bb{}, rb{}, eb{};
    if (k == 'C' || k == 'c' || k == '.' || k == 'n')
    {
        return (k == 'C' || k == 'c')
                   ? (st.ent = st.sto = st.res = 0, st.op = '\0', st.dSc = 10U, st.fresh = true,
                      st.hasS = st.err = st.dec = false, (void)st.expr.assign("0"))
                   : (k == '.' ? (st.ent = st.fresh ? 0 : st.ent, st.fresh = false, st.dec = true,
                                  st.dSc = 10U, void())
                               : (st.res = st.ent = -st.res, void()));
    }
    if (k >= '0' && k <= '9')
    {
        st.err ? (st.err = st.hasS = false, st.op = '\0') : '\0';
        st.fresh ? (st.ent = 0, st.fresh = st.dec = false, st.dSc = 10U) : 0U;
        const std::int64_t d = k - '0';
        st.dec ? (st.dSc ? (st.ent += d * st.dSc, st.dSc /= 10U) : 0U)
               : (st.ent < 99999900 ? (st.ent = (st.ent / kFix * 10 + d) * kFix) : 0);
        return st.res = st.ent, void();
    }
    if (k != '+' && k != '-' && k != '*' && k != '/' && !(k == '=' && st.hasS && st.op))
    {
        return;
    }
    const std::int64_t cur = st.fresh ? st.res : st.ent, a = st.sto;
    foundation::BufferWriter ew{eb};
    if (st.hasS && st.op && (k == '=' || !st.fresh))
    {
        ew.write(FmtFixSeed(a, ab))
            .write(" ")
            .write_char(st.op)
            .write(" ")
            .write(FmtFixSeed(cur, bb));
        std::int64_t r = st.op == '+' ? a + cur : (st.op == '-' ? a - cur : (a * cur) / kFix);
        st.op == '/' ? (r = cur ? (a * kFix) / cur : (st.err = true, 0)) : 0;
        (void)st.expr.assign(ew.view()), st.sto = st.res = std::clamp(r, -kMax, kMax);
        std::shift_left(st.tE.begin(), st.tE.end(), 1),
            std::shift_left(st.tR.begin(), st.tR.end(), 1);
        (void)st.tE[3].assign(st.expr.view()),
            (void)st.tR[3].assign(st.err ? "ERR" : FmtFixSeed(st.res, rb));
    }
    else
    {
        st.sto = st.res = cur,
        (void)st.expr.assign(ew.write(FmtFixSeed(cur, ab)).write(" ").write_char(k).view());
    }
    st.op = k == '=' ? '\0' : k, st.hasS = k != '=', st.fresh = true, st.dec = false;
}

[[nodiscard]] inline std::int8_t MatchAlarmMinute(std::span<const AlarmEntry> alarms,
                                                  std::uint8_t hour, std::uint8_t minute,
                                                  std::uint16_t& lastTrigMin) noexcept
{
    const auto curMin =
        static_cast<std::uint16_t>(static_cast<std::uint64_t>(hour) * 60ULL + minute);
    if (curMin == lastTrigMin)
    {
        return -1;
    }
    for (std::size_t i = 0U; i < alarms.size(); ++i)
    {
        if (alarms[i].enabled && alarms[i].hour == hour && alarms[i].minute == minute)
        {
            return lastTrigMin = curMin, static_cast<std::int8_t>(i);
        }
    }
    return -1;
}

} // namespace gbx::apps::desktop_shell::views::seeds
