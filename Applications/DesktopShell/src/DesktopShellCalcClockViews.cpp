/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellCalcClockViews.cpp
 * Calculator, unit converter, clock, alarms, world clock, and stopwatch views.
 */
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>
#include <span>

#include "DesktopShellSeeds.hpp"
#include "gbx/Foundation/Format.hpp"
namespace gbx::apps::desktop_shell::views
{
using sv = std::string_view;
using sz = std::size_t;
using i32 = std::int32_t;
using svs = std::span<const sv>;
using A = ActiveAppId;
void BuildCalcTapeNodes(UiBuilder&, NodeId, svs, svs, sv, sz) noexcept;
void BuildClockMainNodes(UiBuilder&, NodeId, i32, i32, sv, sv, sv) noexcept;
namespace
{
using namespace api::graphics::e72;
using namespace api::user_interface::tree;
using BW = foundation::BufferWriter;
using S24 = foundation::StaticString<24U>;
using S16 = foundation::StaticString<16U>;
using K = ShellKey;
using u8 = std::uint8_t;
using u64 = std::uint64_t;
using i64 = std::int64_t;

constexpr i64 kFix = 100, kMax = 999999900;
constexpr auto& kKeys = seeds::kCalcKeys;
constexpr auto& kSrcU = seeds::kSrcUnits;
constexpr auto& kDstU = seeds::kDstUnits;
constexpr auto& kConvO = seeds::kConvOpts;
constexpr auto& kAlarmReps = seeds::kAlarmReps;
using seeds::AlarmEntry;
using seeds::FmtHmAlarm;
std::array<AlarmEntry, 3U> g_alarms{
    {{7U, 0U, 0U, false}, {8U, 30U, 1U, false}, {21U, 0U, 2U, false}}};

using CalcState = seeds::CalcStateData;
struct ClockState
{
    bool swRun{false}, editing{false};
    u8 swFoc{0U}, lapN{0U}, lapSc{0U}, editField{0U};
    std::int8_t ringingIdx{-1};
    std::uint16_t lastTrigMin{0xFFFFU};
    u64 swSt{0ULL}, swAcc{0ULL}, now{0ULL}, laps[4]{0ULL, 0ULL, 0ULL, 0ULL};
};

sv FmtFix(i64 s, std::span<char, 28U> out, bool f2 = false) noexcept
{
    return seeds::FmtFixSeed(s, out, f2);
}
sv FmtT(u64 v, i32 off, bool sw, bool plus, std::span<char, 20U> out) noexcept
{
    return seeds::FmtClockT(v, off, sw, plus, out);
}
void ApplyKey(CalcState& st, char k) noexcept
{
    seeds::ApplyCalcKey(st, k);
}
void CheckAlarmTrigger(DesktopShell& sh, ClockState& st) noexcept
{
    const auto& clk = sh.LiveClock();
    if (const std::int8_t hit =
            seeds::MatchAlarmMinute(g_alarms, clk.hour, clk.minute, st.lastTrigMin);
        hit >= 0)
    {
        st.ringingIdx = hit, sh.MarkDirty();
    }
}

i64 ConvertAmt(u8 type, bool swap, i64 v) noexcept
{
    return seeds::ConvertUnitFixed(type, swap, v);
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
        op ? (st->optO = true, st->oCur = st->cTyp, void())
           : (ud ? (st->cRow = u8((st->cRow + (k == K::Up ? 4U : 1U)) % 5U), void())
                 : (swR ? (st->swap = !st->swap, void()) : (st->amt = nA, void())));
        return;
    }
    if (tab == 1U)
    {
        const i64 d = st->mBtn == 2U ? st->res : -st->res;
        lr ? (st->mBtn = u8((st->mBtn + (k == K::Left ? 3U : 1U)) % 4U), void())
           : (k == K::Enter
                  ? (st->mBtn == 0U
                         ? (st->mem = 0, st->memA = false, void())
                         : (st->mBtn == 1U ? (st->res = st->ent = st->mem, st->fresh = true, void())
                                           : (st->mem = std::clamp(st->mem + d, -kMax, kMax),
                                              st->memA = true, void())))
                  : void());
        return;
    }
    constexpr i32 kD[4]{-4, 4, -1, 1};
    const char fk =
        st->foc == 16U ? 'C' : (st->foc == 17U ? '=' : (st->foc == 14U ? 'n' : kKeys[st->foc][0]));
    (ud || lr)
        ? (st->foc = u8((st->foc + 18 + kD[sz(k) - 1U]) % 18), void())
        : ((k == K::Enter || ch)
               ? ApplyKey(*st, ch ? ch : fk)
               : (k == K::Backspace ? (st->res = st->ent = (st->ent / kFix / 10) * kFix, void())
                                    : void()));
}
void HandleClockIn(DesktopShell& sh, const ShellInputEvent& ev, u64 nowMs) noexcept
{
    auto* st = sh.ActiveStateAs<ClockState>();
    const K k = ev.key;
    const u8 t = sh.ActiveSubTab() % 4U;
    if (!st)
    {
        return;
    }
    st->now = nowMs;
    if (st->ringingIdx >= 0)
    {
        return static_cast<void>(st->ringingIdx = -1);
    }
    if (st->editing && t == 1U)
    {
        auto& al = g_alarms[std::min<sz>(sh.ActiveCursor(), g_alarms.size() - 1U)];
        if (k == K::Enter || k == K::Back)
        {
            return st->editing = false, sh.NotifySettingsChanged();
        }
        const int d = (k == K::Up) ? 1 : -1;
        return (k == K::Left || k == K::Right)
                   ? static_cast<void>(st->editField ^= 1U)
                   : ((k == K::Up || k == K::Down)
                          ? static_cast<void>(st->editField
                                                  ? (al.minute = u8((al.minute + 60 + d) % 60))
                                                  : (al.hour = u8((al.hour + 24 + d) % 24)))
                          : void());
    }
    if (k == K::Back || k == K::Tab)
    {
        return (k == K::Back) ? sh.ReturnHome()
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
            const int tot = (int(g_alarms[i].hour) * 60 + int(g_alarms[i].minute) +
                             (k == K::Right ? 5 : 1435)) %
                            1440;
            g_alarms[i].hour = u8(tot / 60), g_alarms[i].minute = u8(tot % 60);
            return sh.NotifySettingsChanged();
        }
        return (t == 1U && k == K::Enter)
                   ? (g_alarms[i].enabled = !g_alarms[i].enabled, sh.NotifySettingsChanged())
                   : StepCursor(sh, k, n);
    }
    const bool ent = k == K::Enter, lr = k == K::Left || k == K::Right,
               ud = k == K::Up || k == K::Down, tog = (ent && !st->swFoc) || ch == ' ',
               lap = ((ent && st->swFoc == 1U) || ch == 'l' || ch == 'L') && st->lapN < 4U,
               rst = (ent && st->swFoc == 2U) || ch == 'r' || ch == 'R';
    const u64 el = st->swAcc + ((st->swRun && nowMs > st->swSt) ? (nowMs - st->swSt) : 0ULL);
    if (t == 3U && ud)
    {
        const u8 mx = st->lapN > 2U ? u8(st->lapN - 2U) : 0U;
        st->lapSc = (k == K::Down) ? std::min<u8>(u8(st->lapSc + 1U), mx)
                                   : (st->lapSc ? u8(st->lapSc - 1U) : 0U);
        return;
    }
    if (t == 3U)
    {
        lr    ? (st->swFoc = u8((st->swFoc + (k == K::Left ? 2U : 1U)) % 3U), void())
        : tog ? (st->swRun ? (st->swAcc = el, st->swRun = false)
                           : (st->swSt = nowMs, st->swRun = true),
                 void())
        : lap ? (st->laps[st->lapN++] = el, st->lapSc = 0U, void())
        : rst ? (st->swRun = false, st->swAcc = st->swSt = 0ULL, st->lapN = st->lapSc = 0U, void())
              : void();
    }
}
void BuildCalc(const CalcState& st, u8 t, UiBuilder& b, NodeId body) noexcept
{
    auto& sc = SharedScratch();
    auto& tr = b.Tree();
    std::array<char, 28U> rb{}, fb{};
    if (t == 0U)
    {
        (void)sc.labels[0].assign(st.expr.view()),
            (void)sc.labels[1].assign(st.err ? "ERR" : FmtFix(st.res, rb));
        sc.keypad = {kKeys, st.foc, 16U, 0U, st.memA, sc.labels[0].view(), sc.labels[1].view()};
        return static_cast<void>(
            tr.Node(b.AddNode(body, UiNodeKind::KeypadGrid, 0, UiSizeMode::Fill)).userData =
                &sc.keypad);
    }
    AddTabStrip(b, body, {"Calc", "Tape", "Convert"}, t, true);
    if (t == 1U)
    {
        const sv es[4]{st.tE[0].view(), st.tE[1].view(), st.tE[2].view(), st.tE[3].view()};
        const sv rs[4]{st.tR[0].view(), st.tR[1].view(), st.tR[2].view(), st.tR[3].view()};
        std::array<char, 32U> mb{};
        return BuildCalcTapeNodes(
            b, body, es, rs, BW{mb}.write("M = ").write(FmtFix(st.mem, rb, true)).view(), st.mBtn);
    }
    const sv ks[5]{"Type", "Unit", "Amount", "Unit", "Amount"};
    const sv vs[5]{kConvO[st.cTyp], st.swap ? kDstU[st.cTyp] : kSrcU[st.cTyp],
                   FmtFix(st.amt, rb, true), st.swap ? kSrcU[st.cTyp] : kDstU[st.cTyp],
                   FmtFix(ConvertAmt(st.cTyp, st.swap, st.amt), fb, true)};
    for (sz i = 0U; i < 5U; ++i)
    {
        const NodeId r = b.AddNode(body, UiNodeKind::SettingRow, 32, UiSizeMode::Fixed);
        tr.Node(r).flags |= (i == st.cRow) ? kFlagSelected : kFlagNone, b.SetTexts(r, ks[i], vs[i]);
    }
    st.optO ? AddPopupOverlay(b, body, kConvO, st.oCur, 148, 168) : void();
}
void BuildClock(const DesktopShell& sh, const ClockState& st, u8 t, UiBuilder& b,
                NodeId body) noexcept
{
    AddTabStrip(b, body, {"Clock", "Alarms", "World", "Timer"}, t, true);
    auto& tr = b.Tree();
    const auto& clk = sh.LiveClock();
    const u64 sec = u64(clk.hour) * 3600ULL + u64(clk.minute) * 60ULL + u64(clk.second);
    const u64 utcSec = u64((i64(sec) - i64(clk.tzOffsetMinutes) * 60 + 86400) % 86400);
    std::array<char, 20U> sb{}, pb{}, tb{};
    std::array<char, 16U> ab{};
    std::array<char, 36U> vb{};
    if (t == 0U)
    {
        const sz idx =
            g_alarms[0].enabled ? 0U : (g_alarms[1].enabled ? 1U : (g_alarms[2].enabled ? 2U : 3U));
        const bool ring = (st.ringingIdx >= 0 && sz(st.ringingIdx) < g_alarms.size());
        return BuildClockMainNodes(
            b, body, i32(clk.hour), i32(clk.minute), FmtT(sec, 0, false, false, tb),
            ring ? "ALARM RINGING!"
                 : (idx < 3U
                        ? BW{pb}.write("Next alarm: ").write(FmtHmAlarm(g_alarms[idx], ab)).view()
                        : "Next alarm: Off"),
            ring ? "Press any key to dismiss"
                 : (idx < 3U ? kAlarmReps[g_alarms[idx].repeatIdx % 3U] : ""));
    }
    if (t == 1U || t == 2U)
    {
        constexpr i32 kO[4]{3, 0, 9, -5};
        const sz n = t == 1U ? 3U : 4U, cur = std::min(sh.ActiveCursor(), n - 1U);
        for (sz i = 0U; i < n; ++i)
        {
            const NodeId r =
                b.AddNode(body, UiNodeKind::ListRow, t == 1U ? 52 : 42, UiSizeMode::Fixed);
            auto& rn = tr.Node(r);
            rn.icon = E72IconId::Clock, rn.iconSize = E72IconSize::S24,
            rn.font = E72FontFace::Row17, rn.i0 = rn.i1 = 1,
            rn.flags |= (i == cur) ? kFlagSelected : kFlagNone;
            const bool ed = (t == 1U && st.editing && i == cur);
            t == 1U ? b.SetTexts(r, FmtHmAlarm(g_alarms[i], ab, ed, st.editField),
                                 g_alarms[i].enabled ? "On" : "Off",
                                 ed ? "Up/Dn edit · Enter save"
                                    : kAlarmReps[g_alarms[i].repeatIdx % 3U])
                    : b.SetTexts(r, seeds::kWorldCities[i], FmtT(utcSec, kO[i], false, false, tb),
                                 seeds::kWorldZones[i]);
        }
        return;
    }
    auto& sc = SharedScratch();
    const u64 el = st.swAcc + ((st.swRun && st.now > st.swSt) ? (st.now - st.swSt) : 0ULL);
    (void)sc.labels[0].assign(FmtT(el, 0, true, false, sb));
    sc.keypad = {kKeys, st.swFoc, 3U, 1U, false, {}, sc.labels[0].view()};
    tr.Node(b.AddNode(body, UiNodeKind::KeypadGrid, 92, UiSizeMode::Fixed)).userData = &sc.keypad;
    const sz maxSc = st.lapN > 2U ? sz(st.lapN - 2U) : 0U;
    const sz sc0 = std::min<sz>(st.lapSc, maxSc);
    for (sz r = 0U; r < std::min<sz>(st.lapN - sc0, 3U); ++r)
    {
        const sz i = st.lapN - 1U - (sc0 + r);
        const u64 prev = i ? st.laps[i - 1U] : 0ULL;
        const sv sp = FmtT(st.laps[i] > prev ? st.laps[i] - prev : 0ULL, 0, true, true, pb);
        AddInfoRow(b, body, BW{sb}.write("Lap ").write_u64(i + 1U).view(),
                   BW{vb}.write(sp).write("  ").write(FmtT(st.laps[i], 0, true, false, tb)).view());
    }
    AddAppScrollbar(b, body, 140, 74, 2U, st.lapN, sc0);
}

} // namespace

void InitCalcClockView(DesktopShell& sh, A app, u64 nowMs) noexcept
{
    if (app == A::Calculator)
    {
        return static_cast<void>(sh.EmplaceActiveState<CalcState>());
    }
    auto* st = sh.EmplaceActiveState<ClockState>();
    st->now = nowMs, CheckAlarmTrigger(sh, *st);
}
void HandleCalcClockInput(DesktopShell& sh, const ShellInputEvent& ev, u64 nowMs) noexcept
{
    sh.CurrentApp() == A::Calculator ? HandleCalcIn(sh, ev) : HandleClockIn(sh, ev, nowMs);
}
void TickCalcClockView(DesktopShell& sh, u64 nowMs) noexcept
{
    auto* st = sh.CurrentApp() == A::Clock ? sh.ActiveStateAs<ClockState>() : nullptr;
    st ? (st->now = nowMs, CheckAlarmTrigger(sh, *st)) : void();
}
void BuildCalcClockNodes(const DesktopShell& sh, UiBuilder& b, NodeId body) noexcept
{
    const bool c = sh.CurrentApp() == A::Calculator;
    const auto* cs = c ? sh.ActiveStateAs<CalcState>() : nullptr;
    const auto* ks = c ? nullptr : sh.ActiveStateAs<ClockState>();
    cs ? BuildCalc(*cs, u8(sh.ActiveSubTab() % 3U), b, body)
       : (ks ? BuildClock(sh, *ks, u8(sh.ActiveSubTab() % 4U), b, body) : void());
}

} // namespace gbx::apps::desktop_shell::views
