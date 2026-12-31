/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellPocketViews.cpp
 * Shared PIM, Calc tape, Clock main, Arcade, Roguelike, and pocket dispatch.
 */
#include "DesktopShellAppSeeds.hpp"
#include "DesktopShellArcadeGfx.hpp"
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
using native_games::ArcadeGameEngine;
using native_games::ArcadeMode;
using native_games::Direction;
using roguelike::DungeonEngine;
using roguelike::MoveAction;

PixelViewportCallback g_arcadeCb{arcade_gfx::DrawArcadeViewport, nullptr};
PixelViewportCallback g_dungeonCb{arcade_gfx::DrawRoguelikeViewport, nullptr};
LiveWallClockSnapshot g_clockSnap{};

void AddGameViewport(UiBuilder& b, NodeId body, PixelViewportCallback& cb, const void* ctx) noexcept
{
    auto& node = b.Tree().Node(b.AddNode(body, UiNodeKind::PixelViewport, 0, UiSizeMode::Fill));
    cb.ctx = ctx;
    node.flags |= kFlagAccent;
    node.userData = &cb;
}

void BuildGamesNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* g = shell.ActiveStateAs<ArcadeGameEngine>();
    const bool brk = g && g->Mode() == ArcadeMode::Breakout;
    AddTabStrip(b, body, {"Snake", "Breakout"}, brk ? 1U : 0U);
    const NodeId hdr = b.AddNode(body, UiNodeKind::InfoRow, 22, UiSizeMode::Fixed);
    auto& header = b.Tree().Node(hdr);
    header.flags |= kFlagSelected;
    header.customColor = brk ? 0xC146U : 0x0349U;
    if (!g)
    {
        return b.SetTexts(hdr, "Arcade", "READY");
    }
    std::array<char, 32U> lb{}, rb{};
    BW lw{lb}, rw{rb};
    lw.write("Score ").write_u64(g->Score());
    rw.write("Best ").write_u64(g->HighScore()).write(brk ? "  ·  Lives " : "  ·  Len ");
    rw.write_u64(brk ? g->Lives() : g->SnakeLength());
    b.SetTexts(hdr, lw.view(), rw.view());
    AddGameViewport(b, body, g_arcadeCb, g);
}

void BuildRoguelikeNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* d = shell.ActiveStateAs<DungeonEngine>();
    const NodeId hdr = b.AddNode(body, UiNodeKind::InfoRow, 22, UiSizeMode::Fixed);
    auto& header = b.Tree().Node(hdr);
    header.flags |= kFlagSelected;
    header.customColor = 0x10A4U;
    if (!d)
    {
        return b.SetTexts(hdr, "Roguelike", "");
    }
    const i32 hp = std::max<i32>(d->PlayerHp(), 0), maxHp = std::max<i32>(d->PlayerMaxHp(), 1);
    std::array<char, 40U> lb{}, rb{};
    BW lw{lb}, rw{rb};
    lw.write("LVL ").write_u64(d->PlayerLevel()).write("  Depth ").write_u64(d->Depth());
    rw.write("HP ").write_u64(hp).write("/").write_u64(maxHp);
    rw.write("  Gold ").write_u64(d->Gold()).write("  Enemies ").write_u64(d->LivingEnemyCount());
    b.SetTexts(hdr, lw.view(), rw.view());
    auto& bar = b.Tree().Node(b.AddNode(body, UiNodeKind::ProgressBar, 12, UiSizeMode::Fixed));
    bar.i0 = hp;
    bar.i1 = maxHp;
    if (hp * 4 <= maxHp)
    {
        bar.flags |= kFlagAccent;
    }
    AddGameViewport(b, body, g_dungeonCb, d);
    if (d->LogCount() > 0U)
    {
        const NodeId log = b.AddNode(body, UiNodeKind::Label, 18, UiSizeMode::Fixed);
        b.Tree().Node(log).font = E72FontFace::Small13;
        b.Tree().Node(log).align = E72TextAlign::Center;
        b.SetTexts(log, d->LogEntry(d->LogCount() - 1U));
    }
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
    {
        return;
    }
    const K k = ev.key;
    if (k == K::Enter)
    {
        (!d->IsGameOver() && d->PlayerX() == d->StairsX() && d->PlayerY() == d->StairsY())
            ? (void)d->DescendStairs()
            : d->NewGame(0x2468ACE1U + d->Turns());
    }
    else if (k >= K::Up && k <= K::Right)
    {
        (void)d->StepTurn(kMv[sz(k) - sz(K::Up)]);
    }
}
void HandleTerminalInput(DesktopShell& shell, const ShellInputEvent& ev) noexcept
{
    auto* t = shell.ActiveStateAs<terminal::Vt100TerminalCore>();
    auto* tl = (shell.LiveContext() != nullptr) ? shell.LiveContext()->terminal : nullptr;
    const K k = ev.key;
    if (!t)
    {
        return;
    }
    if (k == K::Tab)
    {
        if (tl != nullptr)
        {
            tl->CycleTab(1);
        }
        t->SetActiveTab(terminal::TerminalTab((std::uint8_t(t->GetActiveTab()) + 1U) % 3U));
    }
    else if (k == K::Up || k == K::Down)
    {
        if (tl != nullptr)
        {
            if (k == K::Up)
            {
                tl->ScrollPageUp(1);
            }
            else
            {
                tl->ScrollPageDown(1);
            }
        }
        t->ScrollBy(k == K::Up ? 1 : -1);
    }
    else if (k == K::Char && ev.ascii >= 32 && ev.ascii <= 126)
    {
        if (!(tl != nullptr && tl->SendInput({&ev.ascii, 1U}).has_value()))
        {
            t->WriteUtf8({&ev.ascii, 1U});
        }
    }
    else if (k == K::Enter)
    {
        if (!(tl != nullptr && tl->SendInput("\r\n").has_value()))
        {
            t->WriteUtf8("\n$ ");
        }
    }
}

} // namespace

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
    constexpr std::int16_t ly[4]{63, 86, 111, 130}, lh[4]{18, 28, 20, 18};
    constexpr F lf[4]{F::Small13, F::Row17, F::Title16, F::Small13};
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
    {
        return sh.EmplaceActiveState<terminal::Vt100TerminalCore>()->WriteUtf8(
            "\x1b[32mgbx@tdeck\x1b[0m:~$ uname -a\nGearbox6 bare-metal ESP32-S3\n$ ");
    }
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
    if ((ev.key == K::Back &&
         (app == A::NativeGames || app == A::Roguelike || app == A::Terminal)) ||
        (ev.key == K::Backspace && (app == A::NativeGames || app == A::Roguelike)))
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
    if (sh.CurrentApp() == A::Terminal && sh.LiveContext() != nullptr &&
        sh.LiveContext()->terminal != nullptr)
    {
        std::array<char, 64U> rx{};
        const auto n = sh.LiveContext()->terminal->PollReceive(rx);
        if (n.has_value() && n.value() > 0U)
        {
            if (auto* t = sh.ActiveStateAs<terminal::Vt100TerminalCore>(); t != nullptr)
            {
                t->WriteUtf8({rx.data(), n.value()});
                sh.MarkDirty();
            }
        }
        return;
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
