#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>

#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"
#include "gbx/Applications/NativeGames/ArcadeGameEngine.hpp"
#include "gbx/Applications/Roguelike/DungeonEngine.hpp"
#include "gbx/Applications/Terminal/Vt100TerminalCore.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

using api::graphics::Rgb565Canvas;
using api::graphics::e72::E72IconId;
using api::graphics::e72::E72Renderer;
using api::user_interface::tree::kFlagAccent;
using api::user_interface::tree::kInvalidNode;
using api::user_interface::tree::PixelViewportCallback;
using native_games::ArcadeGameEngine;
using native_games::ArcadeMode;
using native_games::Direction;
using roguelike::DungeonEngine;
using roguelike::MoveAction;

constexpr std::array<std::string_view, 5U> kPlayStates{{"READY", "RUN", "PAUSED", "OVER", "WIN"}};

void DrawArcadeViewport(const void* ctx, Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                        std::int32_t w, std::int32_t h) noexcept
{
    const auto* g = static_cast<const ArcadeGameEngine*>(ctx);
    if (g == nullptr || y < 0 || y >= canvas.Height() || w <= 0 || h <= 0)
    {
        return;
    }
    const std::int32_t dstH = std::min<std::int32_t>(h, canvas.Height() - y);
    if (dstH < ArcadeGameEngine::kGridHeight || x != 0 || w != canvas.Width() ||
        canvas.Stride() != canvas.Width() || canvas.Width() < ArcadeGameEngine::kGridWidth)
    {
        return;
    }
    const std::int32_t gridH =
        (dstH / ArcadeGameEngine::kGridHeight) * ArcadeGameEngine::kGridHeight;
    const std::int32_t padTop = (dstH - gridH) / 2;
    E72Renderer::FillRect(canvas, x, y, w, dstH, E72Renderer::C565(0x0841U));
    std::span<std::uint16_t> dst{
        canvas.MutableRowPixels(static_cast<std::uint16_t>(y + padTop)).data(),
        static_cast<std::size_t>(canvas.Width()) * static_cast<std::size_t>(gridH)};
    (void)g->DrawToBuffer(dst, canvas.Width(), static_cast<std::uint16_t>(gridH));
}

PixelViewportCallback g_arcadeCallback{DrawArcadeViewport, nullptr};

void BuildGamesNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* g = shell.ActiveStateAs<ArcadeGameEngine>();
    const bool breakout = (g != nullptr && g->Mode() == ArcadeMode::Breakout);
    AddTabStrip(b, body, {"Snake", "Breakout"}, breakout ? 1U : 0U);
    const NodeId hdr = b.AddNode(body, UiNodeKind::ChatHeader, 24, UiSizeMode::Fixed);
    if (hdr != kInvalidNode)
    {
        b.Tree().Node(hdr).icon = E72IconId::Games;
        if (g != nullptr)
        {
            auto& sc = SharedScratch();
            const auto stIdx = std::min<std::size_t>(static_cast<std::size_t>(g->State()), 4U);
            std::array<char, 40U> buf{};
            foundation::BufferWriter w{buf};
            w.write("S:").write_u64(g->Score()).write(" B:").write_u64(g->HighScore());
            w.write(" T:").write_u64(g->Ticks()).write(" ").write(kPlayStates[stIdx]);
            (void)sc.labels[0U].assign(w.view());
            b.SetTexts(hdr, breakout ? "Breakout" : "Snake", sc.labels[0U].view());
        }
        else
        {
            b.SetTexts(hdr, "Arcade", "READY");
        }
    }
    const NodeId vp = b.AddNode(body, UiNodeKind::PixelViewport, 0, UiSizeMode::Fill);
    if (vp != kInvalidNode && g != nullptr)
    {
        g_arcadeCallback.ctx = g;
        auto& vn = b.Tree().Node(vp);
        vn.flags |= kFlagAccent;
        vn.userData = &g_arcadeCallback;
    }
    AddActionStrip(b, body, {"Arrows:Move", "p:Pause", "Tab:Mode", "Enter:Rst"});
}

void BuildRoguelikeNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* d = shell.ActiveStateAs<DungeonEngine>();
    auto& sc = SharedScratch();
    const NodeId hdr = b.AddNode(body, UiNodeKind::ChatHeader, 24, UiSizeMode::Fixed);
    if (hdr != kInvalidNode)
    {
        b.Tree().Node(hdr).icon = E72IconId::Games;
        if (d != nullptr)
        {
            std::array<char, 40U> lb{};
            std::array<char, 40U> rb{};
            foundation::BufferWriter lw{lb};
            lw.write("LVL:").write_u64(d->PlayerLevel()).write(" D:").write_u64(d->Depth());
            foundation::BufferWriter rw{rb};
            rw.write("XP:").write_u64(d->PlayerXp()).write(" G:").write_u64(d->Gold());
            rw.write(" E:").write_u64(d->LivingEnemyCount());
            (void)sc.labels[0U].assign(lw.view());
            (void)sc.labels[1U].assign(rw.view());
            b.SetTexts(hdr, sc.labels[0U].view(), sc.labels[1U].view());
        }
        else
        {
            b.SetTexts(hdr, "Roguelike", "");
        }
    }
    const NodeId hp = b.AddNode(body, UiNodeKind::ProgressBar, 6, UiSizeMode::Fixed);
    if (hp != kInvalidNode && d != nullptr)
    {
        b.Tree().Node(hp).i0 = std::max<std::int32_t>(d->PlayerHp(), 0);
        b.Tree().Node(hp).i1 = std::max<std::int32_t>(d->PlayerMaxHp(), 1);
    }
    const NodeId pane = b.AddNode(body, UiNodeKind::TerminalPane, 0, UiSizeMode::Fill);
    if (d != nullptr && pane != kInvalidNode)
    {
        constexpr std::size_t kW = DungeonEngine::kMapWidth;
        constexpr std::size_t kH = DungeonEngine::kMapHeight;
        constexpr std::size_t kRows = 8U;
        std::array<char, kW * kH> ascii{};
        const bool ok = d->RenderAscii(ascii, static_cast<std::uint16_t>(kW)).is_ok();
        const std::size_t maxY = kH - kRows;
        const std::size_t sy = std::min<std::size_t>(
            d->PlayerY() > (kRows / 2U) ? d->PlayerY() - (kRows / 2U) : 0U, maxY);
        for (std::size_t i = 0U; i < kRows; ++i)
        {
            ok ? (void)sc.lines[i].assign({ascii.data() + (sy + i) * kW, kW}) : sc.lines[i].clear();
            sc.lineViews[i] = sc.lines[i].view();
        }
        const std::string_view log = (d->LogCount() > 0U) ? d->LogEntry(d->LogCount() - 1U)
                                                          : "Arrows:Move  Enter:Stairs/New";
        (void)sc.lines[kRows].assign(log);
        sc.lineViews[kRows] = sc.lines[kRows].view();
        auto& pn = b.Tree().Node(pane);
        pn.userData = sc.lineViews.data();
        pn.i0 = static_cast<std::int32_t>(kRows + 1U);
        pn.i1 = 1;
    }
    AddActionStrip(b, body, {"Arrows:Move", "Enter:Stairs/New"});
}

void HandleGameInput(DesktopShell& shell, const ShellInputEvent& ev) noexcept
{
    auto* g = shell.ActiveStateAs<ArcadeGameEngine>();
    if (g == nullptr)
    {
        return;
    }
    if (ev.key == ShellKey::Char && (ev.ascii == 'p' || ev.ascii == 'P'))
    {
        g->TogglePause();
        return;
    }
    if (ev.key == ShellKey::Tab || ev.key == ShellKey::Enter)
    {
        const auto other =
            (g->Mode() == ArcadeMode::Snake) ? ArcadeMode::Breakout : ArcadeMode::Snake;
        g->Reset(ev.key == ShellKey::Tab ? other : g->Mode(), 0x13579BDFU, true);
        g->Start();
        return;
    }
    const bool snake = (g->Mode() == ArcadeMode::Snake);
    if (ev.key == ShellKey::Left || ev.key == ShellKey::Right)
    {
        snake ? g->SetDirection(ev.key == ShellKey::Left ? Direction::Left : Direction::Right)
              : g->MovePaddle(ev.key == ShellKey::Left ? -2 : 2);
    }
    else if (snake && (ev.key == ShellKey::Up || ev.key == ShellKey::Down))
    {
        g->SetDirection(ev.key == ShellKey::Up ? Direction::Up : Direction::Down);
    }
}

void HandleRoguelikeInput(DesktopShell& shell, const ShellInputEvent& ev) noexcept
{
    auto* d = shell.ActiveStateAs<DungeonEngine>();
    if (d == nullptr)
    {
        return;
    }
    if (ev.key == ShellKey::Enter)
    {
        const bool stairs =
            !d->IsGameOver() && d->PlayerX() == d->StairsX() && d->PlayerY() == d->StairsY();
        stairs ? (void)d->DescendStairs() : d->NewGame(0x2468ACE1U + d->Turns());
        return;
    }
    constexpr std::array<MoveAction, 4U> kMoves{MoveAction::North, MoveAction::South,
                                                MoveAction::West, MoveAction::East};
    if (ev.key >= ShellKey::Up && ev.key <= ShellKey::Right)
    {
        (void)d->StepTurn(
            kMoves[static_cast<std::size_t>(ev.key) - static_cast<std::size_t>(ShellKey::Up)]);
    }
}

void HandleTerminalInput(DesktopShell& shell, const ShellInputEvent& ev) noexcept
{
    auto* term = shell.ActiveStateAs<terminal::Vt100TerminalCore>();
    if (term == nullptr)
    {
        return;
    }
    if (ev.key == ShellKey::Tab)
    {
        const auto next = (static_cast<std::uint8_t>(term->GetActiveTab()) + 1U) % 3U;
        term->SetActiveTab(static_cast<terminal::TerminalTab>(next));
    }
    else if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        term->ScrollBy(ev.key == ShellKey::Up ? 1 : -1);
    }
    else if (ev.key == ShellKey::Char && ev.ascii >= 32 && ev.ascii <= 126)
    {
        term->WriteUtf8({&ev.ascii, 1U});
    }
    else if (ev.key == ShellKey::Enter)
    {
        term->WriteUtf8("\n$ ");
    }
}

} // namespace

void InitPocketView(DesktopShell& shell, ActiveAppId appId, std::uint64_t nowMs) noexcept
{
    switch (appId)
    {
    case ActiveAppId::NativeGames:
    {
        auto* g = shell.EmplaceActiveState<ArcadeGameEngine>();
        g->Reset(ArcadeMode::Snake, 0x13579BDFU, true);
        g->Start();
        return;
    }
    case ActiveAppId::Roguelike:
        return shell.EmplaceActiveState<DungeonEngine>()->NewGame(0x2468ACE1U);
    case ActiveAppId::Emulators:
        return InitEmulatorView(shell, nowMs);
    case ActiveAppId::Terminal:
        return shell.EmplaceActiveState<terminal::Vt100TerminalCore>()->WriteUtf8(
            "\x1b[32mgbx@tdeck\x1b[0m:~$ uname -a\nGearbox6 bare-metal ESP32-S3\n$ ");
    case ActiveAppId::TelegramCommunicator:
        return InitTelegramView(shell, nowMs);
    case ActiveAppId::MeshCommunicator:
        return InitMeshView(shell, nowMs);
    default:
        return InitUtilityView(shell, appId, nowMs);
    }
}

void HandlePocketInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    const ActiveAppId app = shell.CurrentApp();
    if (ev.key == ShellKey::Back && app != ActiveAppId::TelegramCommunicator &&
        app != ActiveAppId::PocketPim)
    {
        shell.ReturnHome();
        return;
    }
    switch (app)
    {
    case ActiveAppId::NativeGames:
        return HandleGameInput(shell, ev);
    case ActiveAppId::Roguelike:
        return HandleRoguelikeInput(shell, ev);
    case ActiveAppId::Emulators:
        return HandleEmulatorInput(shell, ev, nowMs);
    case ActiveAppId::Terminal:
        return HandleTerminalInput(shell, ev);
    case ActiveAppId::TelegramCommunicator:
        return HandleTelegramInput(shell, ev, nowMs);
    case ActiveAppId::MeshCommunicator:
        return HandleMeshInput(shell, ev, nowMs);
    default:
        return HandleUtilityInput(shell, ev, nowMs);
    }
}

void TickPocketView(DesktopShell& shell, std::uint64_t nowMs) noexcept
{
    const std::uint64_t dt = (nowMs > shell.LastTickMs()) ? (nowMs - shell.LastTickMs()) : 0ULL;
    shell.SetLastTickMs(nowMs);
    const auto dt32 = static_cast<std::uint32_t>(std::min<std::uint64_t>(dt, 500ULL));
    if (shell.CurrentApp() == ActiveAppId::NativeGames)
    {
        if (auto* g = shell.ActiveStateAs<ArcadeGameEngine>(); g != nullptr)
        {
            (void)g->AdvanceMs(dt32);
        }
    }
    else if (shell.CurrentApp() == ActiveAppId::Emulators)
    {
        TickEmulatorView(shell, nowMs);
    }
    else
    {
        TickUtilityView(shell, nowMs);
    }
}

void BuildPocketViewNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    switch (shell.CurrentApp())
    {
    case ActiveAppId::NativeGames:
        return BuildGamesNodes(shell, b, body);
    case ActiveAppId::Roguelike:
        return BuildRoguelikeNodes(shell, b, body);
    case ActiveAppId::Emulators:
        return BuildEmulatorViewNodes(shell, b, body);
    case ActiveAppId::Terminal:
        return BuildTerminalNodes(shell, b, body);
    case ActiveAppId::TelegramCommunicator:
        return BuildTelegramNodes(shell, b, body);
    case ActiveAppId::MeshCommunicator:
        return BuildMeshNodes(shell, b, body);
    default:
        return BuildUtilityViewNodes(shell, b, body);
    }
}

} // namespace gbx::apps::desktop_shell::views
