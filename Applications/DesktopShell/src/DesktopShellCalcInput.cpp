// Gearbox6 OS - calculator controls shared by keyboard and touch.
#include "DesktopShellActions.hpp"
#include "DesktopShellSeeds.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
namespace gbx::apps::desktop_shell::views
{
using K = ShellKey;
using CalcState = seeds::CalcStateData;
using u8 = std::uint8_t;
using i32 = std::int32_t;
using i64 = std::int64_t;
using sz = std::size_t;
constexpr i64 kFix = 100, kMax = 999999900;
static i64 RootHundredths(i64 value) noexcept
{
    if (value <= 0)
        return 0;
    const i64 scaled = value * kFix;
    i64 lower = 0, upper = 1;
    while (upper * upper <= scaled)
        upper *= 2;
    while (upper - lower > 1)
    {
        const auto mid = (upper + lower) / 2;
        if (mid * mid <= scaled)
            lower = mid;
        else
            upper = mid;
    }
    return lower;
}
void HandleCalcIn(DesktopShell& sh, const ShellInputEvent& ev) noexcept
{
    auto* st = sh.ActiveStateAs<CalcState>();
    const u8 tab = sh.ActiveSubTab() % 3U;
    const K k = ev.key == K::Menu && tab != 2 ? K::Tab : ev.key;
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
    constexpr char kOp[10]{'+', '=', '-', 'q', '*', '%', '/', 's', 'n', 'C'};
    const auto action = k == K::Enter ? kOp[st->foc % 10U] : ch;
    if (action == 'q' || action == 's' || action == '%')
    {
        st->err = action == 'q' && st->res < 0;
        const auto value = action == 's'   ? st->res * st->res / kFix
                           : action == '%' ? st->res / kFix
                                           : RootHundredths(st->res);
        st->ent = st->res = std::clamp(value, -kMax, kMax);
        st->fresh = true;
        return;
    }
    (ud || lr) ? (st->foc = u8((st->foc % 10U + 10 + kD[sz(k) - 1U]) % 10), void())
               : ((k == K::Enter || ch) ? seeds::ApplyCalcKey(*st, ch ? ch : kOp[st->foc % 10U])
                  : k == K::Backspace ? (st->res = st->ent = (st->ent / kFix / 10) * kFix, void())
                                        : void());
}

bool CalculatorTap(DesktopShell& sh, const api::input::TouchGestureEvent& g,
                   std::uint64_t ms) noexcept
{
    using G = api::input::TouchGestureKind;
    if (g.kind != G::Tap && g.kind != G::DoubleTap)
        return false;
    auto* st = sh.ActiveStateAs<CalcState>();
    if (!st)
        return true;
    const auto tab = sh.ActiveSubTab();
    const int x = g.x, y = g.y;
    if (tab == 0)
    {
        if (x < 260 || x >= 313 || y < 33 || y >= 153 || (x - 260) % 27 >= 26 ||
            (y - 33) % 24 >= 22)
            return true;
        st->foc = u8((y - 33) / 24 * 2 + (x - 260) / 27);
    }
    else if (tab == 1)
    {
        if (y >= 24 && y < 46)
        {
            sh.SetActiveSubTab(u8(std::min(2, x / 106)));
            return true;
        }
        if (y < 180 || y >= 206 || x < 4 || x >= 316 || (x - 4) % 79 >= 75)
            return true;
        st->mBtn = u8((x - 4) / 79);
    }
    else
    {
        if (x < 1 || x >= 310 || y < 26 || y >= 181)
            return true;
        st->cRow = u8((y - 26) / 31);
        if (st->cRow == 2 || st->cRow == 4)
            return true;
    }
    sh.HandleInput({K::Enter, 0, true}, ms);
    return true;
}
} // namespace gbx::apps::desktop_shell::views
