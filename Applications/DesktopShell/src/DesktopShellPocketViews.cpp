/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellPocketViews.cpp
 * Shared PIM, Calc tape, Clock main, Arcade, Roguelike, and pocket dispatch.
 */
#include "DesktopShellAppSeeds.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>
#include <span>

#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"
#include "gbx/Applications/NativeGames/ArcadeGameEngine.hpp"
#include "gbx/Applications/Roguelike/DungeonEngine.hpp"
#include "gbx/Applications/Terminal/TerminalLiveSession.hpp"
#include "gbx/Applications/Terminal/Vt100TerminalCore.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{
std::string_view FormatLongClockDate(const LiveWallClockSnapshot& c,
                                     std::span<char, 28U> out) noexcept;
std::string_view FormatClockTzLabel(std::int16_t offMin, std::span<char, 28U> out) noexcept;
namespace
{
using namespace api::graphics::e72;
using namespace api::user_interface::tree;
using A = ActiveAppId;
using BW = foundation::BufferWriter;
using K = ShellKey;
using sv = std::string_view;
using sz = std::size_t;
using i32 = std::int32_t;
using api::graphics::Rgb565Canvas;
using native_games::ArcadeGameEngine;
using native_games::ArcadeMode;
using native_games::Direction;
using roguelike::DungeonEngine;
using roguelike::MoveAction;

void AddCRow(UiBuilder& b, NodeId p, std::int16_t h, E72IconId ic, E72IconSize isz, E72FontFace f,
             i32 div, bool sel, sv t0, sv t1 = {}, sv t2 = {}) noexcept
{
    const NodeId row = b.AddNode(p, UiNodeKind::ListRow, h, UiSizeMode::Fixed);
    auto& rn = b.Tree().Node(row);
    rn.icon = ic, rn.iconSize = isz, rn.font = f, rn.i0 = div, rn.i1 = 1;
    rn.flags |= sel ? kFlagSelected : kFlagNone, b.SetTexts(row, t0, t1, t2);
}

void DrawArcadeViewport(const void* ctx, Rgb565Canvas& canvas, i32 x, i32 y, i32 w, i32 h) noexcept
{
    const auto* g = static_cast<const ArcadeGameEngine*>(ctx);
    const i32 dstH = (g && y >= 0 && y < canvas.Height() && w > 0 && h > 0)
                         ? std::min(h, canvas.Height() - y)
                         : 0;
    if (dstH < ArcadeGameEngine::kGridHeight || x != 0 || w != canvas.Width() ||
        canvas.Stride() != canvas.Width() || canvas.Width() < ArcadeGameEngine::kGridWidth)
    {
        return;
    }
    const i32 gH = (dstH / ArcadeGameEngine::kGridHeight) * ArcadeGameEngine::kGridHeight;
    E72Renderer::FillRect(canvas, x, y, w, dstH, E72Renderer::C565(0x0841U));
    std::span<std::uint16_t> dst{canvas.MutableRowPixels(std::uint16_t(y + (dstH - gH) / 2)).data(),
                                 sz(canvas.Width()) * sz(gH)};
    (void)g->DrawToBuffer(dst, canvas.Width(), std::uint16_t(gH));
}

PixelViewportCallback g_arcadeCb{DrawArcadeViewport, nullptr};
LiveWallClockSnapshot g_clockSnap{};

void BuildGamesNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* g = shell.ActiveStateAs<ArcadeGameEngine>();
    const bool brk = g && g->Mode() == ArcadeMode::Breakout;
    AddTabStrip(b, body, {"Snake", "Breakout"}, brk ? 1U : 0U);
    const NodeId hdr = b.AddNode(body, UiNodeKind::ChatHeader, 24, UiSizeMode::Fixed);
    b.Tree().Node(hdr).icon = E72IconId::Games;
    std::array<char, 40U> buf{};
    BW w{buf};
    if (g)
    {
        w.write("S:").write_u64(g->Score()).write(" B:").write_u64(g->HighScore());
        w.write(" T:")
            .write_u64(g->Ticks())
            .write(" ")
            .write(app_seeds::kPlayStates[std::min<sz>(sz(g->State()), 4U)]);
    }
    b.SetTexts(hdr, g ? (brk ? "Breakout" : "Snake") : "Arcade", g ? w.view() : "READY");
    auto& vn = b.Tree().Node(b.AddNode(body, UiNodeKind::PixelViewport, 0, UiSizeMode::Fill));
    g ? (g_arcadeCb.ctx = g, vn.flags |= kFlagAccent, vn.userData = &g_arcadeCb, void()) : void();
}

void BuildRoguelikeNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* d = shell.ActiveStateAs<DungeonEngine>();
    auto& sc = SharedScratch();
    const NodeId hdr = b.AddNode(body, UiNodeKind::ChatHeader, 24, UiSizeMode::Fixed);
    b.Tree().Node(hdr).icon = E72IconId::Games;
    if (!d)
    {
        return b.SetTexts(hdr, "Roguelike", "");
    }
    std::array<char, 40U> lb{}, rb{};
    BW lw{lb}, rw{rb};
    lw.write("LVL:").write_u64(d->PlayerLevel()).write(" D:").write_u64(d->Depth());
    rw.write("XP:").write_u64(d->PlayerXp()).write(" G:").write_u64(d->Gold());
    rw.write(" E:").write_u64(d->LivingEnemyCount());
    b.SetTexts(hdr, lw.view(), rw.view());
    auto& hn = b.Tree().Node(b.AddNode(body, UiNodeKind::ProgressBar, 6, UiSizeMode::Fixed));
    hn.i0 = std::max<i32>(d->PlayerHp(), 0), hn.i1 = std::max<i32>(d->PlayerMaxHp(), 1);
    const NodeId pane = b.AddNode(body, UiNodeKind::TerminalPane, 0, UiSizeMode::Fill);
    constexpr sz kW = DungeonEngine::kMapWidth, kH = DungeonEngine::kMapHeight, kR = 9U;
    std::array<char, kW * kH> ascii{};
    const bool ok = d->RenderAscii(ascii, std::uint16_t(kW)).is_ok();
    const sz sy = std::min<sz>(d->PlayerY() > kR / 2U ? d->PlayerY() - kR / 2U : 0U, kH - kR);
    for (sz i = 0U; i < kR; ++i)
    {
        ok ? (void)sc.lines[i].assign({ascii.data() + (sy + i) * kW, kW}) : sc.lines[i].clear();
        sc.lineViews[i] = sc.lines[i].view();
    }
    (void)sc.lines[kR].assign(d->LogCount() ? d->LogEntry(d->LogCount() - 1U) : "Arrows:Move");
    sc.lineViews[kR] = sc.lines[kR].view();
    auto& pn = b.Tree().Node(pane);
    pn.userData = sc.lineViews.data(), pn.i0 = i32(kR + 1U), pn.i1 = 1;
}

void HandleGameInput(DesktopShell& shell, const ShellInputEvent& ev) noexcept
{
    auto* g = shell.ActiveStateAs<ArcadeGameEngine>();
    const K k = ev.key;
    if (!g || (k == K::Char && (ev.ascii == 'p' || ev.ascii == 'P')))
    {
        return g ? g->TogglePause() : void();
    }
    if (k == K::Tab || k == K::Enter)
    {
        const auto alt = g->Mode() == ArcadeMode::Snake ? ArcadeMode::Breakout : ArcadeMode::Snake;
        return g->Reset(k == K::Tab ? alt : g->Mode(), 0x13579BDFU, true), g->Start();
    }
    const bool sn = g->Mode() == ArcadeMode::Snake;
    const bool lr = (k == K::Left || k == K::Right);
    lr ? (sn ? g->SetDirection(k == K::Left ? Direction::Left : Direction::Right)
             : g->MovePaddle(k == K::Left ? -2 : 2))
       : ((sn && (k == K::Up || k == K::Down))
              ? g->SetDirection(k == K::Up ? Direction::Up : Direction::Down)
              : void());
}
void HandleRoguelikeInput(DesktopShell& shell, const ShellInputEvent& ev) noexcept
{
    auto* d = shell.ActiveStateAs<DungeonEngine>();
    constexpr MoveAction kMv[4]{MoveAction::North, MoveAction::South, MoveAction::West,
                                MoveAction::East};
    if (!d)
        return;
    const K k = ev.key;
    if (k == K::Enter)
        (!d->IsGameOver() && d->PlayerX() == d->StairsX() && d->PlayerY() == d->StairsY())
            ? (void)d->DescendStairs()
            : d->NewGame(0x2468ACE1U + d->Turns());
    else if (k >= K::Up && k <= K::Right)
        (void)d->StepTurn(kMv[sz(k) - sz(K::Up)]);
}
void HandleTerminalInput(DesktopShell& shell, const ShellInputEvent& ev) noexcept
{
    auto* t = shell.ActiveStateAs<terminal::Vt100TerminalCore>();
    auto* tl = (shell.LiveContext() != nullptr) ? shell.LiveContext()->terminal : nullptr;
    const K k = ev.key;
    if (!t)
        return;
    if (k == K::Tab)
        tl ? tl->CycleTab(1)
           : t->SetActiveTab(terminal::TerminalTab((std::uint8_t(t->GetActiveTab()) + 1U) % 3U));
    else if (k == K::Up || k == K::Down)
        tl ? (k == K::Up ? tl->ScrollPageUp(1) : tl->ScrollPageDown(1))
           : t->ScrollBy(k == K::Up ? 1 : -1);
    else if (k == K::Char && ev.ascii >= 32 && ev.ascii <= 126)
        (tl && tl->SendInput({&ev.ascii, 1U}).has_value()) ? void() : t->WriteUtf8({&ev.ascii, 1U});
    else if (k == K::Enter)
        (tl && tl->SendInput("\r\n").has_value()) ? void() : t->WriteUtf8("\n$ ");
}

} // namespace

void BuildContactsListNodes(UiBuilder& b, NodeId body, std::span<const sv> names, sz cur,
                            sv search) noexcept
{
    constexpr sz kVis = 5U;
    const NodeId list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    const sz first = cur >= kVis ? cur - kVis + 1U : 0U;
    for (sz r = 0U; r < kVis && first + r < names.size(); ++r)
        AddCRow(b, list, 32, E72IconId::Contacts, E72IconSize::S24, E72FontFace::Row17, 1,
                first + r == cur, names[first + r]);
    if (names.size() > kVis)
    {
        auto& sn = b.Tree().Node(b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, 27, 6, 154));
        sn.i0 = 5, sn.i1 = i32(names.size()), sn.i2 = i32(first);
    }
    b.SetTexts(b.AddNode(body, UiNodeKind::SearchBar, 29, UiSizeMode::Fixed), search,
               "Search contacts...");
}
void BuildContactCardNodes(UiBuilder& b, NodeId body, sv name, sv role, std::span<const sv> vals,
                           sz cur, bool optOpen, sz optCur) noexcept
{
    AddCRow(b, body, 46, E72IconId::Contacts, E72IconSize::S32, E72FontFace::Row17, 0, false, name,
            "", role);
    for (sz i = 0U; i < std::min<sz>(vals.size(), 5U); ++i)
        AddCRow(b, body, 29, app_seeds::kCardIcons[i], E72IconSize::S24, E72FontFace::Title16, 1,
                i == cur, vals[i], app_seeds::kCardLabels[i]);
    optOpen ? AddPopupOverlay(b, body, app_seeds::kContactOpts, optCur, 3, 164) : void();
}
void BuildContactEditNodes(UiBuilder& b, NodeId body, std::span<const sv> vals, sz foc) noexcept
{
    for (sz i = 0U; i < std::min<sz>(vals.size(), 6U); ++i)
        AddFormRow(b, body, app_seeds::kEditLabels[i], vals[i], app_seeds::kEditLabels[i], i == foc,
                   72, false, 30);
}
void BuildEventDetailNodes(UiBuilder& b, NodeId body, std::span<const sv> vals, sz cur) noexcept
{
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    for (sz i = 0U; i < std::min<sz>(vals.size(), 7U); ++i)
        AddFormRow(b, paper, app_seeds::kEventLabels[i], vals[i], "", i == cur, 74, true, 27);
}

void BuildCalcTapeNodes(UiBuilder& b, NodeId body, std::span<const sv> exprs,
                        std::span<const sv> ress, sv memStr, sz mBtn) noexcept
{
    auto& tr = b.Tree();
    const NodeId p = b.AddNode(body, UiNodeKind::Paper, 108, UiSizeMode::Fixed);
    for (sz i = 0U; i < std::min(exprs.size(), ress.size()); ++i)
    {
        AddInfoRow(b, p, exprs[i], ress[i], false, true);
    }
    AddInfoRow(b, body, "Memory", memStr);
    const NodeId row = b.AddNode(body, UiNodeKind::HStack, 30, UiSizeMode::Fixed);
    tr.Node(row).padX = 4, tr.Node(row).padY = 2, tr.Node(row).gap = 4;
    for (sz i = 0U; i < 4U; ++i)
    {
        const bool sel = i == mBtn;
        const NodeId btn = b.AddNode(row, sel ? UiNodeKind::SelectionCard : UiNodeKind::Panel, 0,
                                     UiSizeMode::Fill);
        sel ? void() : (tr.Node(btn).flags |= kFlagDarkBg, tr.Node(btn).alpha = 180U, void());
        const NodeId l = b.AddNode(btn, UiNodeKind::Label, 0, UiSizeMode::Fill);
        auto& ln = tr.Node(l);
        ln.font = E72FontFace::Bold14, ln.align = E72TextAlign::Center;
        ln.customColor = sel ? 0x1082U : 0xFFFFU, b.SetTexts(l, app_seeds::kMemButtons[i]);
    }
}

void BuildClockMainNodes(UiBuilder& b, NodeId body, i32 hour, i32 min, sv timeStr, sv alarmTitle,
                         sv alarmSub) noexcept
{
    using F = E72FontFace;
    auto& tr = b.Tree();
    auto& an = tr.Node(b.AddAbsolute(body, UiNodeKind::AnalogClock, 10, 54, 92, 92));
    an.i0 = hour, an.i1 = min;
    std::array<char, 28U> db{}, tb{};
    const sv ls[4]{"Current time", timeStr, FormatLongClockDate(g_clockSnap, db),
                   FormatClockTzLabel(g_clockSnap.tzOffsetMinutes, tb)};
    constexpr std::int16_t ly[4]{54, 74, 106, 126}, lh[4]{18, 28, 18, 18};
    constexpr F lf[4]{F::Title16, F::Bold14, F::Title16, F::Small13};
    constexpr std::uint16_t lc[4]{0xDEDBU, 0xFFFFU, 0xFFFFU, 0xCE79U};
    for (sz i = 0U; i < 4U; ++i)
    {
        const NodeId id = b.AddAbsolute(body, UiNodeKind::Label, 114, ly[i], 196, lh[i]);
        tr.Node(id).font = lf[i], tr.Node(id).customColor = lc[i], b.SetTexts(id, ls[i]);
    }
    const NodeId c = b.AddAbsolute(body, UiNodeKind::InfoRow, 6, 162, 308, 44);
    tr.Node(c).flags |= kFlagSelected, b.SetTexts(c, alarmTitle, alarmSub);
}
void InitPocketView(DesktopShell& sh, A app, std::uint64_t nowMs) noexcept
{
    if (app == A::NativeGames)
    {
        auto* g = sh.EmplaceActiveState<ArcadeGameEngine>();
        return g->Reset(ArcadeMode::Snake, 0x13579BDFU, true), g->Start();
    }
    if (app == A::Terminal)
        return sh.EmplaceActiveState<terminal::Vt100TerminalCore>()->WriteUtf8(
            "\x1b[32mgbx@tdeck\x1b[0m:~$ uname -a\nGearbox6 bare-metal ESP32-S3\n$ ");
    app == A::Roguelike
        ? sh.EmplaceActiveState<DungeonEngine>()->NewGame(0x2468ACE1U)
        : (app == A::Emulators
               ? InitEmulatorView(sh, nowMs)
               : (app == A::TelegramCommunicator
                      ? InitTelegramView(sh, nowMs)
                      : (app == A::MeshCommunicator ? InitMeshView(sh, nowMs)
                                                    : InitUtilityView(sh, app, nowMs))));
}

void HandlePocketInput(DesktopShell& sh, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    const A app = sh.CurrentApp();
    if (ev.key == K::Back && (app == A::NativeGames || app == A::Roguelike || app == A::Terminal))
    {
        return sh.ReturnHome();
    }
    app == A::NativeGames
        ? HandleGameInput(sh, ev)
        : (app == A::Roguelike
               ? HandleRoguelikeInput(sh, ev)
               : (app == A::Emulators
                      ? HandleEmulatorInput(sh, ev, nowMs)
                      : (app == A::Terminal ? HandleTerminalInput(sh, ev)
                                            : (app == A::TelegramCommunicator
                                                   ? HandleTelegramInput(sh, ev, nowMs)
                                                   : (app == A::MeshCommunicator
                                                          ? HandleMeshInput(sh, ev, nowMs)
                                                          : HandleUtilityInput(sh, ev, nowMs))))));
}

void TickPocketView(DesktopShell& sh, std::uint64_t nowMs) noexcept
{
    const auto dt = std::uint32_t(
        std::min<std::uint64_t>(nowMs > sh.LastTickMs() ? nowMs - sh.LastTickMs() : 0ULL, 500ULL));
    sh.SetLastTickMs(nowMs);
    if (sh.CurrentApp() == A::Terminal && sh.LiveContext() && sh.LiveContext()->terminal)
    {
        std::array<char, 64U> rx{};
        return (void)sh.LiveContext()->terminal->PollReceive(rx);
    }
    auto* g = sh.CurrentApp() == A::NativeGames ? sh.ActiveStateAs<ArcadeGameEngine>() : nullptr;
    g ? (void)g->AdvanceMs(dt)
      : (sh.CurrentApp() == A::Emulators ? TickEmulatorView(sh, nowMs)
                                         : TickUtilityView(sh, nowMs));
}

void BuildPocketViewNodes(const DesktopShell& sh, UiBuilder& b, NodeId body) noexcept
{
    g_clockSnap = sh.LiveClock();
    const A app = sh.CurrentApp();
    app == A::NativeGames
        ? BuildGamesNodes(sh, b, body)
        : (app == A::Roguelike
               ? BuildRoguelikeNodes(sh, b, body)
               : (app == A::Emulators
                      ? BuildEmulatorViewNodes(sh, b, body)
                      : (app == A::Terminal ? BuildTerminalNodes(sh, b, body)
                                            : (app == A::TelegramCommunicator
                                                   ? BuildTelegramNodes(sh, b, body)
                                                   : (app == A::MeshCommunicator
                                                          ? BuildMeshNodes(sh, b, body)
                                                          : BuildUtilityViewNodes(sh, b, body))))));
}

} // namespace gbx::apps::desktop_shell::views
