/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project | Layer 4: DesktopShellCalcClockViews.cpp
 */
#include "DesktopShellSeeds.hpp"
#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Foundation/Format.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <span>

namespace gbx::apps::desktop_shell::views
{
using sv = std::string_view;
using sz = std::size_t;
using i32 = std::int32_t;
void BuildCalcTapeNodes(UiBuilder&, NodeId, std::span<const sv>, std::span<const sv>, sv,
                        sz) noexcept;
void DrawE72CalcScreen(const void*, api::graphics::Rgb565Canvas&, i32, i32, i32, i32) noexcept;
namespace
{
using namespace api::graphics::e72;
using namespace api::user_interface::tree;
using BW = foundation::BufferWriter;
using K = ShellKey;
using R = E72Renderer;
using F = E72FontFace;
using TA = E72TextAlign;
using u8 = std::uint8_t;
using u64 = std::uint64_t;
using i64 = std::int64_t;
using CalcState = seeds::CalcStateData;
constexpr i64 kFix = 100, kMax = 999999900;
std::array<seeds::AlarmEntry, 3U> g_alarms{
    {{7U, 0U, 0U, false}, {8U, 30U, 1U, false}, {21U, 0U, 2U, false}}};
struct ClockState
{
    bool swRun{false}, editing{false};
    u8 swFoc{0U}, lapN{0U}, lapSc{0U}, editField{0U};
    std::int8_t ringingIdx{-1};
    std::uint16_t lastTrigMin{0xFFFFU};
    u64 swSt{0ULL}, swAcc{0ULL}, now{0ULL}, laps[4]{0ULL, 0ULL, 0ULL, 0ULL};
};
PixelViewportCallback g_calcCb{nullptr, nullptr};

void CheckAlarm(DesktopShell& sh, ClockState& st, u64 nowMs) noexcept
{
    const auto& c = sh.LiveClock();
    st.now = nowMs;
    const auto h = seeds::MatchAlarmMinute(g_alarms, c.hour, c.minute, st.lastTrigMin);
    h >= 0 ? (st.ringingIdx = h, sh.MarkDirty()) : void();
}

void HandleCalcIn(DesktopShell& sh, const ShellInputEvent& ev) noexcept
{
    auto* st = sh.ActiveStateAs<CalcState>();
    const K k = ev.key;
    const u8 tab = sh.ActiveSubTab() % 3U;
    const char ch = k == K::Char ? ev.ascii : '\0';
    const bool ud = k == K::Up || k == K::Down, lr = k == K::Left || k == K::Right;
    if (!st || k == K::Back || k == K::Tab)
    {
        return !st ? void()
                   : (k == K::Tab ? (st->optO = false, sh.SetActiveSubTab(u8((tab + 1U) % 3U)))
                                  : (st->optO ? (st->optO = false, void()) : sh.ReturnHome()));
    }
    if (tab == 2U)
    {
        if (st->optO)
        {
            return k == K::Enter
                       ? ((st->oCur == 6U ? (st->swap = !st->swap) : (st->cTyp = st->oCur)),
                          st->optO = false, void())
                       : (ud ? (st->oCur = u8((st->oCur + (k == K::Up ? 6U : 1U)) % 7U), void())
                             : void());
        }
        const bool op = k == K::Menu || ch == 'o' || ch == 'O' || (k == K::Enter && !st->cRow);
        const bool swR = (st->cRow == 1U || st->cRow == 3U) && (lr || k == K::Enter);
        const i64 nA =
            lr ? std::clamp<i64>(st->amt + (k == K::Left ? -50 : 50), -99900, 999900)
               : (ch >= '0' && ch <= '9'
                      ? std::clamp<i64>((st->amt / kFix) * 1000 + i64(ch - '0') * kFix, 0, 999900)
                      : (k == K::Backspace ? ((st->amt / kFix) / 10) * kFix : st->amt));
        return op    ? (st->optO = true, st->oCur = st->cTyp, void())
               : ud  ? (st->cRow = u8((st->cRow + (k == K::Up ? 4U : 1U)) % 5U), void())
               : swR ? (st->swap = !st->swap, void())
                     : (st->amt = nA, void());
    }
    if (tab == 1U)
    {
        const i64 d = st->mBtn == 2U ? st->res : -st->res;
        return lr ? (st->mBtn = u8((st->mBtn + (k == K::Left ? 3U : 1U)) % 4U), void())
                  : (k == K::Enter ? (st->mBtn == 0U ? (st->mem = 0, st->memA = false, void())
                                      : st->mBtn == 1U
                                          ? (st->res = st->ent = st->mem, st->fresh = true, void())
                                          : (st->mem = std::clamp(st->mem + d, -kMax, kMax),
                                             st->memA = true, void()))
                                   : void());
    }
    constexpr i32 kD[4]{-2, 2, -1, 1};
    constexpr char kOp[10]{'+', '=', '-', 'C', '*', '=', '/', 'C', 'n', '='};
    (ud || lr) ? (st->foc = u8((st->foc % 10U + 10 + kD[sz(k) - 1U]) % 10), void())
               : ((k == K::Enter || ch) ? seeds::ApplyCalcKey(*st, ch ? ch : kOp[st->foc % 10U])
                  : k == K::Backspace ? (st->res = st->ent = (st->ent / kFix / 10) * kFix, void())
                                        : void());
}

void HandleClockIn(DesktopShell& sh, const ShellInputEvent& ev, u64 nowMs) noexcept
{
    auto* st = sh.ActiveStateAs<ClockState>();
    const K k = ev.key;
    const u8 t = sh.ActiveSubTab() % 4U;
    if (!st || st->ringingIdx >= 0)
    {
        return st ? static_cast<void>(st->now = nowMs, st->ringingIdx = -1) : void();
    }
    st->now = nowMs;
    if (st->editing && t == 1U)
    {
        auto& al = g_alarms[std::min<sz>(sh.ActiveCursor(), 2U)];
        const int d = k == K::Up ? 1 : -1;
        return (k == K::Enter || k == K::Back)   ? (st->editing = false, sh.NotifySettingsChanged())
               : (k == K::Left || k == K::Right) ? static_cast<void>(st->editField ^= 1U)
               : (k == K::Up || k == K::Down)
                   ? static_cast<void>(st->editField ? (al.minute = u8((al.minute + 60 + d) % 60))
                                                     : (al.hour = u8((al.hour + 24 + d) % 24)))
                   : void();
    }
    if (k == K::Back || k == K::Tab)
    {
        return k == K::Back ? sh.ReturnHome()
                            : (sh.SetActiveSubTab(u8((t + 1U) % 4U)), sh.SetActiveCursor(0U));
    }
    const char ch = k == K::Char ? ev.ascii : '\0';
    if (t == 1U || t == 2U)
    {
        const sz n = t == 1U ? 3U : 4U, i = std::min(sh.ActiveCursor(), n - 1U);
        if (t == 1U && (k == K::Menu || ch == 'e' || ch == 'E'))
        {
            return static_cast<void>((st->editing = true, st->editField = 0U));
        }
        if (t == 1U && (k == K::Left || k == K::Right))
        {
            const int m = (int(g_alarms[i].hour) * 60 + int(g_alarms[i].minute) +
                           (k == K::Right ? 5 : 1435)) %
                          1440;
            return g_alarms[i].hour = u8(m / 60), g_alarms[i].minute = u8(m % 60),
                   sh.NotifySettingsChanged();
        }
        return (t == 1U && k == K::Enter)
                   ? (g_alarms[i].enabled = !g_alarms[i].enabled, sh.NotifySettingsChanged())
                   : StepCursor(sh, k, n);
    }
    const u64 el = st->swAcc + ((st->swRun && nowMs > st->swSt) ? (nowMs - st->swSt) : 0ULL);
    const bool ent = k == K::Enter, ud = k == K::Up || k == K::Down,
               lr = k == K::Left || k == K::Right;
    const u8 mx = st->lapN > 2U ? u8(st->lapN - 2U) : 0U;
    if (t == 3U)
    {
        ud   ? (st->lapSc = k == K::Down ? std::min<u8>(u8(st->lapSc + 1U), mx)
                                         : (st->lapSc ? u8(st->lapSc - 1U) : 0U),
              void())
        : lr ? (st->swFoc = u8((st->swFoc + (k == K::Left ? 2U : 1U)) % 3U), void())
        : ((ent && !st->swFoc) || ch == ' ') ? (st->swRun ? (st->swAcc = el, st->swRun = false)
                                                          : (st->swSt = nowMs, st->swRun = true),
                                                void())
        : (((ent && st->swFoc == 1U) || ch == 'l' || ch == 'L') && st->lapN < 4U)
            ? (st->laps[st->lapN++] = el, st->lapSc = 0U, void())
        : ((ent && st->swFoc == 2U) || ch == 'r' || ch == 'R')
            ? (st->swRun = false, st->swAcc = st->swSt = 0ULL, st->lapN = st->lapSc = 0U, void())
            : void();
    }
}

void BuildClockHome(const LiveWallClockSnapshot& c, const ClockState& st, UiBuilder& b,
                    NodeId body) noexcept
{
    auto& tr = b.Tree();
    auto& an = tr.Node(b.AddAbsolute(body, UiNodeKind::AnalogClock, 8, 32, 58, 58));
    an.i0 = i32(c.hour), an.i1 = i32(c.minute);
    static constexpr sv kWd[7]{"Sunday",   "Monday", "Tuesday", "Wednesday",
                               "Thursday", "Friday", "Saturday"};
    const sv city = c.tzOffsetMinutes == 0      ? "London"
                    : c.tzOffsetMinutes == 180  ? "Moscow"
                    : c.tzOffsetMinutes == 60   ? "Berlin"
                    : c.tzOffsetMinutes == -300 ? "New York"
                    : c.tzOffsetMinutes == 540  ? "Tokyo"
                                                : "UTC";
    std::array<char, 20U> tb{}, pb{};
    std::array<char, 16U> ab{};
    const int n =
        std::snprintf(tb.data(), tb.size(), "%02u/%02u/%04u", unsigned(c.day ? c.day : 1U),
                      unsigned(c.month ? c.month : 1U), unsigned(c.year >= 2000U ? c.year : 2026U));
    const sz idx = g_alarms[0].enabled   ? 0U
                   : g_alarms[1].enabled ? 1U
                   : g_alarms[2].enabled ? 2U
                                         : 3U;
    const sv al =
        (st.ringingIdx >= 0 && sz(st.ringingIdx) < 3U) ? "ALARM RINGING!"
        : idx < 3U ? BW{pb}.write("Next alarm: ").write(seeds::FmtHmAlarm(g_alarms[idx], ab)).view()
                   : "(no alarms set)";
    const sv ls[5]{"Current time", city, kWd[c.weekday % 7U], sv{tb.data(), n > 0 ? sz(n) : 0U},
                   al};
    constexpr std::int16_t ly[5]{34, 58, 82, 105, 141};
    for (sz i = 0U; i < 5U; ++i)
    {
        const NodeId id = b.AddAbsolute(body, UiNodeKind::Label, 84, ly[i], 226, 20);
        tr.Node(id).font = (i == 0U || i == 4U) ? F::Bold14 : F::Title16;
        tr.Node(id).customColor = (i == 0U || i == 4U) ? 0xFFFFU : 0xEF7DU, b.SetTexts(id, ls[i]);
    }
}

void BuildClock(const DesktopShell& sh, const ClockState& st, u8 t, UiBuilder& b,
                NodeId body) noexcept
{
    const auto& c = sh.LiveClock();
    if (t == 0U)
    {
        return BuildClockHome(c, st, b, body);
    }
    AddTabStrip(b, body, {"Clock", "Alarms", "World", "Timer"}, t, true);
    auto& tr = b.Tree();
    std::array<char, 20U> sb{}, pb{}, tb{};
    std::array<char, 16U> ab{};
    std::array<char, 36U> vb{};
    if (t == 1U || t == 2U)
    {
        const u64 utc = u64((i64(u64(c.hour) * 3600ULL + u64(c.minute) * 60ULL + u64(c.second)) -
                             i64(c.tzOffsetMinutes) * 60 + 86400) %
                            86400);
        constexpr i32 kO[4]{3, 0, 9, -5};
        for (sz i = 0U, n = t == 1U ? 3U : 4U, cur = std::min(sh.ActiveCursor(), n - 1U); i < n;
             ++i)
        {
            const NodeId r =
                b.AddNode(body, UiNodeKind::ListRow, t == 1U ? 52 : 42, UiSizeMode::Fixed);
            auto& rn = tr.Node(r);
            rn.icon = E72IconId::Clock, rn.iconSize = E72IconSize::S24, rn.font = F::Row17,
            rn.i0 = rn.i1 = 1, rn.flags |= (i == cur) ? kFlagSelected : kFlagNone;
            const bool ed = t == 1U && st.editing && i == cur;
            t == 1U
                ? b.SetTexts(r, seeds::FmtHmAlarm(g_alarms[i], ab, ed, st.editField),
                             g_alarms[i].enabled ? "On" : "Off",
                             ed ? "Up/Dn edit · Enter save"
                                : seeds::kAlarmReps[g_alarms[i].repeatIdx % 3U])
                : b.SetTexts(r, seeds::kWorldCities[i],
                             seeds::FmtClockT(utc, kO[i], false, false, tb), seeds::kWorldZones[i]);
        }
        return;
    }
    auto& sc = SharedScratch();
    const u64 el = st.swAcc + ((st.swRun && st.now > st.swSt) ? (st.now - st.swSt) : 0ULL);
    (void)sc.labels[0].assign(seeds::FmtClockT(el, 0, true, false, sb));
    sc.keypad = {seeds::kCalcKeys, st.swFoc, 3U, 1U, false, {}, sc.labels[0].view()};
    tr.Node(b.AddNode(body, UiNodeKind::KeypadGrid, 92, UiSizeMode::Fixed)).userData = &sc.keypad;
    const sz sc0 = std::min<sz>(st.lapSc, st.lapN > 2U ? sz(st.lapN - 2U) : 0U);
    for (sz r = 0U; r < std::min<sz>(st.lapN - sc0, 3U); ++r)
    {
        const sz i = st.lapN - 1U - (sc0 + r), prev = i ? st.laps[i - 1U] : 0ULL;
        const sv sp =
            seeds::FmtClockT(st.laps[i] > prev ? st.laps[i] - prev : 0ULL, 0, true, true, pb);
        AddInfoRow(b, body, BW{sb}.write("Lap ").write_u64(i + 1U).view(),
                   BW{vb}
                       .write(sp)
                       .write("  ")
                       .write(seeds::FmtClockT(st.laps[i], 0, true, false, tb))
                       .view());
    }
    AddAppScrollbar(b, body, 140, 74, 2U, st.lapN, sc0);
}
} // namespace

void InitCalcClockView(DesktopShell& sh, ActiveAppId app, u64 nowMs) noexcept
{
    app == ActiveAppId::Calculator ? static_cast<void>(sh.EmplaceActiveState<CalcState>())
                                   : CheckAlarm(sh, *sh.EmplaceActiveState<ClockState>(), nowMs);
}
void HandleCalcClockInput(DesktopShell& sh, const ShellInputEvent& ev, u64 nowMs) noexcept
{
    sh.CurrentApp() == ActiveAppId::Calculator ? HandleCalcIn(sh, ev)
                                               : HandleClockIn(sh, ev, nowMs);
}
void TickCalcClockView(DesktopShell& sh, u64 nowMs) noexcept
{
    auto* st = sh.CurrentApp() == ActiveAppId::Clock ? sh.ActiveStateAs<ClockState>() : nullptr;
    st ? CheckAlarm(sh, *st, nowMs) : void();
}
void BuildCalcClockNodes(const DesktopShell& sh, UiBuilder& b, NodeId body) noexcept
{
    if (sh.CurrentApp() != ActiveAppId::Calculator)
    {
        const auto* ks = sh.ActiveStateAs<ClockState>();
        return ks ? BuildClock(sh, *ks, u8(sh.ActiveSubTab() % 4U), b, body) : void();
    }
    const auto* st = sh.ActiveStateAs<CalcState>();
    if (!st)
    {
        return;
    }
    const u8 t = u8(sh.ActiveSubTab() % 3U);
    std::array<char, 28U> rb{}, fb{};
    if (t == 0U)
    {
        g_calcCb = {&DrawE72CalcScreen, st};
        auto& n = b.Tree().Node(b.AddNode(body, UiNodeKind::PixelViewport, 0, UiSizeMode::Fill));
        return n.flags |= kFlagAccent, n.userData = &g_calcCb, void();
    }
    if (t == 2U)
    {
        const NodeId id = b.AddNode(body, UiNodeKind::MusicDeckCard, 0, UiSizeMode::Fill);
        b.Tree().Node(id).i0 = 3, b.Tree().Node(id).i1 = i32(st->cRow);
        std::array<char, 112U> cb{};
        b.SetTexts(
            id, BW{cb}
                    .write(seeds::kConvOpts[st->cTyp])
                    .write("|")
                    .write(st->swap ? seeds::kDstUnits[st->cTyp] : seeds::kSrcUnits[st->cTyp])
                    .write("|")
                    .write(seeds::FmtFixSeed(st->amt, rb, false))
                    .write("|")
                    .write(st->swap ? seeds::kSrcUnits[st->cTyp] : seeds::kDstUnits[st->cTyp])
                    .write("|")
                    .write(seeds::FmtFixSeed(seeds::ConvertUnitFixed(st->cTyp, st->swap, st->amt),
                                             fb, true))
                    .view());
        return st->optO ? AddPopupOverlay(b, body, seeds::kConvOpts, st->oCur, 148, 168) : void();
    }
    AddTabStrip(b, body, {"Calc", "Tape", "Convert"}, t, true);
    const sv es[4]{st->tE[0].view(), st->tE[1].view(), st->tE[2].view(), st->tE[3].view()};
    const sv rs[4]{st->tR[0].view(), st->tR[1].view(), st->tR[2].view(), st->tR[3].view()};
    std::array<char, 32U> mb{};
    BuildCalcTapeNodes(b, body, es, rs,
                       BW{mb}.write("M = ").write(seeds::FmtFixSeed(st->mem, rb, true)).view(),
                       st->mBtn);
}
} // namespace gbx::apps::desktop_shell::views
