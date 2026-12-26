#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>
#include <span>

#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

using namespace api::graphics::e72;
using namespace api::user_interface::tree;
using foundation::BufferWriter;

constexpr std::int64_t kFix = 100;
constexpr std::int64_t kMaxVal = 999999900;
constexpr std::uint64_t kEpochSec = 18ULL * 3600ULL + 3ULL * 60ULL;
constexpr std::array<std::string_view, 16U> kKeys{"7", "8", "9", "/", "4", "5", "6", "*",
                                                  "1", "2", "3", "-", "C", "0", "=", "+"};
// 10^(r/10) * 100 for r = 0..9 (integer dBm -> mW without <cmath>).
constexpr std::array<std::int64_t, 10U> kDbm10{100, 126, 158, 200, 251, 316, 398, 501, 631, 794};

struct CalcViewState
{
    std::int64_t entryVal{0}, stored{0}, result{0};
    char op{'\0'};
    bool hasStored{false}, freshEntry{true}, divError{false};
    std::uint8_t keypadFocus{0U}, convIndex{0U};
    std::int32_t convValue{10};
};

struct ClockViewState
{
    std::array<std::string_view, 3U> alarmNames{"07:00 Wake", "12:30 Sync", "21:00 Backup"};
    std::array<bool, 3U> alarmOn{true, false, true};
    bool swRunning{false};
    std::uint64_t swStartMs{0ULL}, swAccumMs{0ULL}, lastNowMs{0ULL};
    std::array<std::uint64_t, 4U> laps{};
    std::uint8_t lapCount{0U};
};

std::string_view FmtFix(std::int64_t s, std::span<char, 28U> out) noexcept
{
    BufferWriter w{out};
    const std::int64_t mag = (s < 0) ? (w.write("-"), -s) : s;
    w.write_u64(static_cast<std::uint64_t>(mag / kFix));
    const auto f = static_cast<std::uint64_t>(mag % kFix);
    return f ? w.write(f < 10U ? ".0" : ".").write_u64(f % 10U ? f : f / 10U).view() : w.view();
}

std::string_view FmtTime(std::uint64_t a, std::uint64_t b, std::int64_t c, bool tenths,
                         std::span<char, 20U> out) noexcept
{
    BufferWriter w{out};
    w.write(a < 10U ? "0" : "").write_u64(a).write(b < 10U ? ":0" : ":").write_u64(b);
    return tenths ? w.write(".").write_u64(static_cast<std::uint64_t>(c)).view()
                  : w.write(c < 10 ? ":0" : ":").write_u64(static_cast<std::uint64_t>(c)).view();
}

std::string_view FmtHms(std::uint64_t sec, std::int32_t offH, std::span<char, 20U> out) noexcept
{
    const auto sh = static_cast<std::uint64_t>(
        (static_cast<std::int64_t>(sec % 86400ULL) + offH * 3600 + 86400) % 86400);
    return FmtTime(sh / 3600ULL, (sh % 3600ULL) / 60ULL, static_cast<std::int64_t>(sh % 60ULL),
                   false, out);
}

std::string_view FmtSw(std::uint64_t ms, std::span<char, 20U> out) noexcept
{
    return FmtTime((ms / 60000ULL) % 100ULL, (ms / 1000ULL) % 60ULL,
                   static_cast<std::int64_t>((ms / 100ULL) % 10ULL), true, out);
}

NodeId AddDarkPanel(UiBuilder& b, NodeId p, std::int16_t h, std::uint8_t px, std::uint8_t py,
                    std::uint8_t gap) noexcept
{
    const NodeId n = b.AddNode(p, UiNodeKind::Panel, h, UiSizeMode::Fixed);
    auto& pn = b.Tree().Node(n);
    pn.flags |= kFlagDarkBg, pn.padX = px, pn.padY = py, pn.gap = gap;
    return n;
}

void AddLbl(UiBuilder& b, NodeId p, std::int16_t h, std::string_view t, E72FontFace f,
            E72TextAlign a, std::uint16_t c) noexcept
{
    const NodeId n = b.AddNode(p, UiNodeKind::Label, h, UiSizeMode::Fixed);
    auto& ln = b.Tree().Node(n);
    ln.font = f, ln.align = a, ln.customColor = c;
    b.SetTexts(n, t);
}

void AddSetting(UiBuilder& b, NodeId p, std::int16_t h, std::string_view k, std::string_view v,
                bool sel) noexcept
{
    const NodeId r = b.AddNode(p, UiNodeKind::SettingRow, h, UiSizeMode::Fixed);
    b.Tree().Node(r).flags |=
        (sel ? kFlagSelected : kFlagNone) | api::user_interface::tree::kFlagDarkBg;
    b.SetTexts(r, k, v);
}

std::int64_t EvalOp(std::int64_t a, std::int64_t b, char op, bool& err) noexcept
{
    if (op == '/' && b == 0)
    {
        return (err = true, 0);
    }
    const std::int64_t r =
        (op == '+') ? (a + b)
                    : ((op == '-') ? (a - b) : ((op == '*') ? ((a * b) / kFix) : ((a * kFix) / b)));
    return std::clamp(r, -kMaxVal, kMaxVal);
}

void ApplyCalcKey(CalcViewState& st, char k) noexcept
{
    if (k == 'C' || k == 'c')
    {
        st = {.keypadFocus = st.keypadFocus, .convIndex = st.convIndex, .convValue = st.convValue};
    }
    else if (k >= '0' && k <= '9')
    {
        st.divError ? (st.divError = st.hasStored = false, st.op = '\0') : '\0';
        st.entryVal = st.freshEntry ? 0 : st.entryVal, st.freshEntry = false;
        st.entryVal = st.entryVal < 999999 ? st.entryVal * 10 + (k - '0') : st.entryVal;
        st.result = st.entryVal * kFix;
    }
    else if (k == '+' || k == '-' || k == '*' || k == '/' || (k == '=' && st.hasStored && st.op))
    {
        const std::int64_t cur = st.freshEntry ? st.result : (st.entryVal * kFix);
        const bool chain = (st.hasStored && st.op && (k == '=' || !st.freshEntry));
        st.stored = st.result = chain ? EvalOp(st.stored, cur, st.op, st.divError) : cur;
        st.op = (k == '=') ? '\0' : k;
        st.hasStored = (k != '='), st.freshEntry = true;
    }
}

std::int64_t DbmToMw(std::int32_t dbm) noexcept
{
    const std::int32_t c = std::clamp<std::int32_t>(dbm, -20, 40);
    const std::int32_t rem = c % 10;
    const std::int32_t idx = (rem < 0) ? (rem + 10) : rem;
    std::int32_t q = c / 10 - (rem < 0 ? 1 : 0);
    std::int64_t v = kDbm10[static_cast<std::size_t>(idx)];
    for (; q != 0; q += (q > 0 ? -1 : 1))
    {
        v = (q > 0) ? (v < 100000000 ? v * 10 : v) : (v / 10);
    }
    return v;
}

std::uint64_t SwElapsed(const ClockViewState& st) noexcept
{
    return st.swAccumMs +
           ((st.swRunning && st.lastNowMs > st.swStartMs) ? (st.lastNowMs - st.swStartMs) : 0ULL);
}

void HandleCalcInput(DesktopShell& sh, const ShellInputEvent& ev) noexcept
{
    auto* st = sh.ActiveStateAs<CalcViewState>();
    if (st == nullptr || ev.key == ShellKey::Tab)
    {
        st ? sh.SetActiveSubTab(static_cast<std::uint8_t>((sh.ActiveSubTab() + 1U) % 2U)) : void();
        return;
    }
    if ((sh.ActiveSubTab() % 2U) == 1U)
    {
        const bool ud = ev.key == ShellKey::Up || ev.key == ShellKey::Down;
        const bool step =
            ev.key == ShellKey::Left || ev.key == ShellKey::Right || ev.key == ShellKey::Enter;
        const std::uint8_t di = ev.key == ShellKey::Up ? 4U : 1U;
        const int dv = ev.key == ShellKey::Enter ? 10 : (ev.key == ShellKey::Left ? -1 : 1);
        st->convIndex = ud ? static_cast<std::uint8_t>((st->convIndex + di) % 5U) : st->convIndex;
        st->convValue =
            step ? std::clamp<std::int32_t>(st->convValue + dv, -30, 999) : st->convValue;
        return;
    }
    constexpr std::array<std::uint8_t, 4U> kNav{12U, 4U, 15U, 1U};
    if (ev.key >= ShellKey::Up && ev.key <= ShellKey::Right)
    {
        st->keypadFocus = static_cast<std::uint8_t>(
            (st->keypadFocus + kNav[static_cast<std::size_t>(ev.key) - 1U]) % 16U);
    }
    else if (ev.key == ShellKey::Enter || ev.key == ShellKey::Char)
    {
        ApplyCalcKey(*st, ev.key == ShellKey::Enter ? kKeys[st->keypadFocus][0] : ev.ascii);
    }
    else if (ev.key == ShellKey::Backspace)
    {
        st->result = (st->entryVal /= 10) * kFix;
    }
}

void HandleClockInput(DesktopShell& sh, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    auto* st = sh.ActiveStateAs<ClockViewState>();
    if (st == nullptr)
    {
        return;
    }
    st->lastNowMs = nowMs;
    const std::uint8_t t = sh.ActiveSubTab() % 3U;
    if (ev.key == ShellKey::Tab)
    {
        sh.SetActiveSubTab(static_cast<std::uint8_t>((t + 1U) % 3U)), sh.SetActiveCursor(0U);
        return;
    }
    const char ch = (ev.key == ShellKey::Char) ? ev.ascii : '\0';
    if (t == 1U)
    {
        const std::size_t i = std::min(sh.ActiveCursor(), st->alarmOn.size() - 1U);
        return ev.key == ShellKey::Enter ? (st->alarmOn[i] = !st->alarmOn[i], void())
                                         : StepCursor(sh, ev.key, st->alarmOn.size());
    }
    if (t == 2U && ev.key == ShellKey::Enter)
    {
        st->swRunning ? (st->swAccumMs = SwElapsed(*st), st->swRunning = false)
                      : (st->swStartMs = nowMs, st->swRunning = true);
    }
    else if (t == 2U && (ch == 'l' || ch == 'L') && st->lapCount < st->laps.size())
    {
        st->laps[st->lapCount++] = SwElapsed(*st);
    }
    else if (t == 2U && (ch == 'r' || ch == 'R'))
    {
        st->swRunning = false, st->swAccumMs = st->lapCount = 0U, st->swStartMs = nowMs;
    }
}

void BuildCalcTab(const CalcViewState& st, UiBuilder& b, NodeId body) noexcept
{
    const NodeId lcd = AddDarkPanel(b, body, 42, 8, 3, 1);
    std::array<char, 28U> nb{};
    std::array<char, 36U> eb{};
    BufferWriter ew{eb};
    st.hasStored&& st.op ? ew.write(FmtFix(st.stored, nb)).write(" ").write_char(st.op)
                         : ew.write("READY");
    AddLbl(b, lcd, 14, ew.view(), E72FontFace::Small13, E72TextAlign::End, 0xCE79U);
    AddLbl(b, lcd, 21, st.divError ? "ERR" : FmtFix(st.result, nb), E72FontFace::Bold14,
           E72TextAlign::End, st.divError ? 0xF9A6U : 0x87E9U);
    SharedScratch().keypad = {kKeys, st.keypadFocus};
    b.Tree().Node(b.AddNode(body, UiNodeKind::KeypadGrid, 0, UiSizeMode::Fill)).userData =
        &SharedScratch().keypad;
}

void BuildConvertTab(const CalcViewState& st, UiBuilder& b, NodeId body) noexcept
{
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    const std::int64_t v = st.convValue;
    const std::array<std::int64_t, 5U> cv{(v * 62137) / 1000, (v * 900) / 5 + 3200, (v * 2205) / 10,
                                          (v * 3281) / 10, DbmToMw(st.convValue)};
    constexpr std::array<std::string_view, 5U> su{" km", " C", " kg", " m", " dBm"};
    constexpr std::array<std::string_view, 5U> du{" mi", " F", " lb", " ft", " mW"};
    for (std::size_t i = 0U; i < 5U; ++i)
    {
        std::array<char, 28U> fb{}, lb{}, rb{};
        AddSetting(b, paper, 29, BufferWriter{lb}.write_i64(v).write(su[i]).view(),
                   BufferWriter{rb}.write(FmtFix(cv[i], fb)).write(du[i]).view(),
                   i == st.convIndex);
    }
    AddActionStrip(b, body, {"[U/D:Unit]", "[L/R:+/-1]", "[Enter:+10]"});
}

void BuildClockFaceTab(const ClockViewState& st, UiBuilder& b, NodeId body) noexcept
{
    const std::uint64_t sec = (st.lastNowMs / 1000ULL) + kEpochSec;
    const NodeId row =
        b.AddNode(AddDarkPanel(b, body, 68, 12, 5, 0), UiNodeKind::HStack, 58, UiSizeMode::Fixed);
    b.Tree().Node(row).gap = 14;
    auto& an = b.Tree().Node(b.AddNode(row, UiNodeKind::AnalogClock, 57, UiSizeMode::Fixed));
    an.wMode = UiSizeMode::Fixed, an.fixedW = 58;
    an.i0 = static_cast<std::int32_t>((sec / 3600ULL) % 24ULL);
    an.i1 = static_cast<std::int32_t>((sec / 60ULL) % 60ULL);
    const NodeId info = b.AddNode(row, UiNodeKind::VStack, 58, UiSizeMode::Fixed);
    b.Tree().Node(info).gap = 4;
    std::array<char, 20U> cb{};
    AddLbl(b, info, 28, FmtHms(sec, 0, cb), E72FontFace::Bold14, E72TextAlign::Start, 0x87E9U);
    AddLbl(b, info, 20, "Fri 27/11/2009", E72FontFace::Small13, E72TextAlign::Start, 0xCE79U);
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    b.Tree().Node(paper).padY = 4;
    AddInfoRow(b, paper, "UTC", FmtHms(sec, 0, cb), false, true);
    AddInfoRow(b, paper, "MSK +3", FmtHms(sec, 3, cb), false, true);
    AddInfoRow(b, paper, "TYO +9", FmtHms(sec, 9, cb), false, true);
}

void BuildClockAlarmsTimer(const DesktopShell& sh, const ClockViewState& st, UiBuilder& b,
                           NodeId body, bool isTimer) noexcept
{
    const std::uint64_t el = SwElapsed(st);
    std::array<char, 20U> sb{};
    if (isTimer)
    {
        AddLbl(b, AddDarkPanel(b, body, 38, 0, 0, 0), 38, FmtSw(el, sb), E72FontFace::Bold14,
               E72TextAlign::Center, st.swRunning ? 0x87E9U : 0xFFFFU);
        auto& bn = b.Tree().Node(b.AddNode(body, UiNodeKind::ProgressBar, 10, UiSizeMode::Fixed));
        bn.i0 = static_cast<std::int32_t>(el % 60000ULL), bn.i1 = 60000;
    }
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    const std::size_t cur = std::min(sh.ActiveCursor(), st.alarmOn.size() - 1U);
    for (std::size_t i = 0U; !isTimer && i < st.alarmOn.size(); ++i)
    {
        AddSetting(b, paper, 40, st.alarmNames[i], st.alarmOn[i] ? "ON" : "OFF", i == cur);
    }
    for (std::uint8_t i = 0U; isTimer && i < st.lapCount; ++i)
    {
        std::array<char, 12U> kb{};
        AddInfoRow(b, paper, BufferWriter{kb}.write("Lap ").write_u64(i + 1U).view(),
                   FmtSw(st.laps[i], sb), false, true);
    }
    isTimer ? AddActionStrip(b, body, {"[Enter:Start/Stop]", "[l:Lap]", "[r:Reset]"})
            : AddActionStrip(b, body, {"[U/D:Select]", "[Enter:Toggle]"});
}

} // namespace

void InitCalcClockView(DesktopShell& sh, ActiveAppId appId, std::uint64_t nowMs) noexcept
{
    appId == ActiveAppId::Calculator
        ? (void)sh.EmplaceActiveState<CalcViewState>()
        : (sh.EmplaceActiveState<ClockViewState>()->lastNowMs = nowMs, void());
}

void HandleCalcClockInput(DesktopShell& sh, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    sh.CurrentApp() == ActiveAppId::Calculator ? HandleCalcInput(sh, ev)
                                               : HandleClockInput(sh, ev, nowMs);
}

void TickCalcClockView(DesktopShell& sh, std::uint64_t nowMs) noexcept
{
    auto* st = sh.CurrentApp() == ActiveAppId::Clock ? sh.ActiveStateAs<ClockViewState>() : nullptr;
    st ? (st->lastNowMs = nowMs, void()) : void();
}

void BuildCalcClockNodes(const DesktopShell& sh, UiBuilder& b, NodeId body) noexcept
{
    const auto calc = sh.CurrentApp() == ActiveAppId::Calculator;
    const auto t = static_cast<std::uint8_t>(sh.ActiveSubTab() % (calc ? 2U : 3U));
    calc ? AddTabStrip(b, body, {"Calc", "Convert"}, t, true)
         : AddTabStrip(b, body, {"Clock", "Alarms", "Timer"}, t, true);
    const auto* cs = calc ? sh.ActiveStateAs<CalcViewState>() : nullptr;
    const auto* ks = calc ? nullptr : sh.ActiveStateAs<ClockViewState>();
    cs ? (t == 0U ? BuildCalcTab(*cs, b, body) : BuildConvertTab(*cs, b, body)) : void();
    ks ? (t == 0U ? BuildClockFaceTab(*ks, b, body)
                  : BuildClockAlarmsTimer(sh, *ks, b, body, t == 2U))
       : void();
}

} // namespace gbx::apps::desktop_shell::views
