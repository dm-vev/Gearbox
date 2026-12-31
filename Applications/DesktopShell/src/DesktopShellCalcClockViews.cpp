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
constexpr u64 kEpoch = 10ULL * 3600ULL + 7ULL * 60ULL;
constexpr auto& kKeys = seeds::kCalcKeys;
constexpr auto& kSrcU = seeds::kSrcUnits;
constexpr auto& kDstU = seeds::kDstUnits;
constexpr auto& kConvO = seeds::kConvOpts;

struct CalcState
{
    i64 ent{320}, sto{12450}, res{39840}, mem{4820}, amt{1250};
    char op{'*'};
    bool hasS{false}, fresh{true}, err{false}, memA{true}, dec{false}, swap{false}, optO{false};
    u8 dSc{10U}, foc{17U}, mBtn{0U}, cTyp{0U}, cRow{2U}, oCur{0U};
    S24 expr{"124.5 * 3.2"};
    std::array<S24, 4U> tE{S24{"96.4 / 2"}, S24{"48.2 + 76.3"}, S24{"16 / 5"}, S24{"124.5 * 3.2"}};
    std::array<S16, 4U> tR{S16{"48.20"}, S16{"124.5"}, S16{"3.2"}, S16{"398.4"}};
};
struct ClockState
{
    sv aTm[3]{"07:00", "08:30", "21:00"}, aRp[3]{"Mon-Fri", "Weekends", "Once"};
    bool aOn[3]{true, false, false}, swRun{false};
    u8 swFoc{0U}, lapN{3U}, lapSc{0U};
    u64 swSt{0ULL}, swAcc{42870ULL}, now{0ULL}, laps[4]{15230ULL, 30430ULL, 42870ULL, 0ULL};
};

sv FmtFix(i64 s, std::span<char, 28U> out, bool f2 = false) noexcept
{
    BW w{out};
    const i64 m = s < 0 ? (w.write("-"), -s) : s;
    const u64 f = u64(m % kFix), g = (f2 || f % 10U) ? f : f / 10U;
    return w.write_u64(u64(m / kFix)),
           (f2 || f) ? w.write(f < 10U ? ".0" : ".").write_u64(g).view() : w.view();
}

sv FmtT(u64 v, i32 off, bool sw, bool plus, std::span<char, 20U> out) noexcept
{
    const u64 s = u64((i64(v % 86400ULL) + off * 3600 + 86400) % 86400),
              a = sw ? (v / 60000ULL) % 100ULL : s / 3600ULL,
              b = sw ? (v / 1000ULL) % 60ULL : (s % 3600ULL) / 60ULL, c = (v / 10ULL) % 100ULL;
    BW w{out};
    w.write(plus ? "+" : "").write(a < 10U ? "0" : "").write_u64(a);
    w.write(b < 10U ? ":0" : ":").write_u64(b);
    return sw ? w.write(c < 10U ? ".0" : ".").write_u64(c).view() : w.view();
}
void ApplyKey(CalcState& st, char k) noexcept
{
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
        const i64 d = k - '0';
        st.dec ? (st.dSc ? (st.ent += d * st.dSc, st.dSc /= 10U) : 0U)
               : (st.ent < 99999900 ? (st.ent = (st.ent / kFix * 10 + d) * kFix) : 0);
        return st.res = st.ent, void();
    }
    if (k != '+' && k != '-' && k != '*' && k != '/' && !(k == '=' && st.hasS && st.op))
    {
        return;
    }
    const i64 cur = st.fresh ? st.res : st.ent, a = st.sto;
    BW ew{eb};
    if (st.hasS && st.op && (k == '=' || !st.fresh))
    {
        ew.write(FmtFix(a, ab)).write(" ").write_char(st.op).write(" ").write(FmtFix(cur, bb));
        i64 r = st.op == '+' ? a + cur : (st.op == '-' ? a - cur : (a * cur) / kFix);
        st.op == '/' ? (r = cur ? (a * kFix) / cur : (st.err = true, 0)) : 0;
        (void)st.expr.assign(ew.view()), st.sto = st.res = std::clamp(r, -kMax, kMax);
        std::shift_left(st.tE.begin(), st.tE.end(), 1),
            std::shift_left(st.tR.begin(), st.tR.end(), 1);
        (void)st.tE[3].assign(st.expr.view()),
            (void)st.tR[3].assign(st.err ? "ERR" : FmtFix(st.res, rb));
    }
    else
    {
        st.sto = st.res = cur,
        (void)st.expr.assign(ew.write(FmtFix(cur, ab)).write(" ").write_char(k).view());
    }
    st.op = k == '=' ? '\0' : k, st.hasS = k != '=', st.fresh = true, st.dec = false;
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
    const bool isBack = (k == K::Back || k == K::Backspace);
    if (!st || isBack)
        return !st ? void() : sh.ReturnHome();
    if (ev.key == K::Tab)
        return st->now = nowMs, sh.SetActiveSubTab(u8((t + 1U) % 4U)), sh.SetActiveCursor(0U);
    st->now = nowMs;
    if (t == 1U || t == 2U)
    {
        const sz n = t == 1U ? 3U : 4U, i = std::min(sh.ActiveCursor(), n - 1U);
        return (t == 1U && k == K::Enter) ? (st->aOn[i] = !st->aOn[i], void()) : StepCursor(sh, k, n);
    }
    const char ch = k == K::Char ? ev.ascii : '\0';
    const bool ent = k == K::Enter, lr = k == K::Left || k == K::Right,
               ud = k == K::Up || k == K::Down, tog = (ent && !st->swFoc) || ch == ' ',
               lap = ((ent && st->swFoc == 1U) || ch == 'l' || ch == 'L') && st->lapN < 4U,
               rst = (ent && st->swFoc == 2U) || ch == 'r' || ch == 'R';
    const u64 el = st->swAcc + ((st->swRun && nowMs > st->swSt) ? (nowMs - st->swSt) : 0ULL);
    if (t == 3U && ud)
        st->lapSc = (k == K::Down) ? std::min<u8>(u8(st->lapSc + 1U), st->lapN > 2U ? u8(st->lapN - 2U) : 0U)
                                   : (st->lapSc ? u8(st->lapSc - 1U) : 0U);
    else if (t == 3U)
        lr    ? (st->swFoc = u8((st->swFoc + (k == K::Left ? 2U : 1U)) % 3U), void())
        : tog ? (st->swRun ? (st->swAcc = el, st->swRun = false) : (st->swSt = nowMs, st->swRun = true), void())
        : lap ? (st->laps[st->lapN++] = el, st->lapSc = 0U, void())
        : rst ? (st->swRun = false, st->swAcc = st->swSt = 0ULL, st->lapN = st->lapSc = 0U, void()) : void();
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
        tr.Node(b.AddNode(body, UiNodeKind::KeypadGrid, 0, UiSizeMode::Fill)).userData = &sc.keypad;
        return;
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
    const auto& wc = sh.LiveClock();
    const u64 sec = wc.synced ? (u64(wc.hour) * 3600ULL + u64(wc.minute) * 60ULL + u64(wc.second))
                              : ((st.now / 1000ULL) + kEpoch);
    std::array<char, 20U> sb{}, pb{}, tb{};
    std::array<char, 36U> vb{};
    if (t == 0U)
    {
        const sz idx = st.aOn[0] ? 0U : (st.aOn[1] ? 1U : (st.aOn[2] ? 2U : 3U));
        const sv aT =
            idx < 3U ? BW{pb}.write("Next alarm: ").write(st.aTm[idx]).view() : "Next alarm: Off";
        return BuildClockMainNodes(b, body, i32((sec / 3600ULL) % 24ULL),
                                   i32((sec / 60ULL) % 60ULL), FmtT(sec, 0, false, false, tb), aT,
                                   idx < 3U ? st.aRp[idx] : "");
    }
    if (t == 1U || t == 2U)
    {
        constexpr auto& kC = seeds::kWorldCities;
        constexpr auto& kZ = seeds::kWorldZones;
        constexpr i32 kO[4]{0, -3, 6, -8};
        const sz n = t == 1U ? 3U : 4U, cur = std::min(sh.ActiveCursor(), n - 1U);
        for (sz i = 0U; i < n; ++i)
        {
            const NodeId r =
                b.AddNode(body, UiNodeKind::ListRow, t == 1U ? 52 : 42, UiSizeMode::Fixed);
            auto& rn = tr.Node(r);
            rn.icon = E72IconId::Clock, rn.iconSize = E72IconSize::S24,
            rn.font = E72FontFace::Row17;
            rn.i0 = rn.i1 = 1, rn.flags |= (i == cur) ? kFlagSelected : kFlagNone;
            t == 1U ? b.SetTexts(r, st.aTm[i], st.aOn[i] ? "On" : "Off", st.aRp[i])
                    : b.SetTexts(r, kC[i], FmtT(sec, kO[i], false, false, tb), kZ[i]);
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
    const bool live = (sh.LiveContext() != nullptr);
    if (app == A::Calculator)
    {
        auto* cs = sh.EmplaceActiveState<CalcState>();
        if (live)
            cs->ent = cs->sto = cs->res = cs->mem = cs->amt = 0, cs->op = '\0', cs->memA = false,
            (void)cs->expr.assign("0"), cs->tE = {}, cs->tR = {};
        return;
    }
    auto* ks = sh.EmplaceActiveState<ClockState>();
    ks->now = nowMs;
    if (live)
        ks->aOn[0] = ks->aOn[1] = ks->aOn[2] = ks->swRun = false, ks->swAcc = ks->swSt = 0ULL,
        ks->lapN = ks->lapSc = 0U, ks->laps[0] = ks->laps[1] = ks->laps[2] = ks->laps[3] = 0ULL;
}
void HandleCalcClockInput(DesktopShell& sh, const ShellInputEvent& ev, u64 nowMs) noexcept
{
    sh.CurrentApp() == A::Calculator ? HandleCalcIn(sh, ev) : HandleClockIn(sh, ev, nowMs);
}
void TickCalcClockView(DesktopShell& sh, u64 nowMs) noexcept
{
    if (auto* st = sh.CurrentApp() == A::Clock ? sh.ActiveStateAs<ClockState>() : nullptr)
        st->now = nowMs;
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
