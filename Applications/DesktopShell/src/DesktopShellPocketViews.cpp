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
using api::user_interface::tree::kFlagAccent;
using api::user_interface::tree::kInvalidNode;
using api::user_interface::tree::PixelViewportCallback;

std::array<foundation::StaticString<54U>, 12U> g_pocketScratch{};
std::array<std::string_view, 12U> g_pocketLines{};
foundation::StaticString<40U> g_pocketHud{};

void DrawArcadeViewport(const void* ctx, Rgb565Canvas& canvas, std::int32_t, std::int32_t y,
                        std::int32_t, std::int32_t h) noexcept
{
    const auto* g = static_cast<const native_games::ArcadeGameEngine*>(ctx);
    if (g == nullptr || y < 0 || y >= canvas.Height())
    {
        return;
    }
    const std::int32_t dstH = std::min<std::int32_t>(std::min<std::int32_t>(h, 160), 216 - y);
    if (dstH <= 0)
    {
        return;
    }
    std::span<std::uint16_t> dst{canvas.MutableRowPixels(static_cast<std::uint16_t>(y)).data(),
                                 static_cast<std::size_t>(320 * dstH)};
    (void)g->DrawToBuffer(dst, 320U, static_cast<std::uint16_t>(dstH));
}

PixelViewportCallback g_arcadeCallback{DrawArcadeViewport, nullptr};

void BuildGamesNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* g = shell.ActiveStateAs<native_games::ArcadeGameEngine>();
    const NodeId hdr = b.AddNode(body, UiNodeKind::ChatHeader, 24, UiSizeMode::Fixed);
    if (hdr != kInvalidNode)
    {
        b.Tree().Node(hdr).icon = E72IconId::Games;
        if (g != nullptr)
        {
            std::array<char, 40U> buf{};
            foundation::BufferWriter w{buf};
            w.write("S:").write_u64(g->Score()).write(" T:").write_u64(g->Ticks());
            (void)g_pocketHud.assign(w.view());
            b.SetTexts(hdr, g->Mode() == native_games::ArcadeMode::Snake ? "Snake" : "Breakout",
                       g_pocketHud.view());
        }
        else
        {
            b.SetTexts(hdr, "Arcade", "Ready");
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
}

void BuildRoguelikeNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* d = shell.ActiveStateAs<roguelike::DungeonEngine>();
    const NodeId hdr = b.AddNode(body, UiNodeKind::ChatHeader, 24, UiSizeMode::Fixed);
    if (hdr != kInvalidNode)
    {
        b.Tree().Node(hdr).icon = E72IconId::Games;
        if (d != nullptr)
        {
            std::array<char, 40U> buf{};
            foundation::BufferWriter w{buf};
            w.write("HP:")
                .write_i64(d->PlayerHp())
                .write("/")
                .write_i64(d->PlayerMaxHp())
                .write(" D:")
                .write_u64(d->Depth())
                .write(" G:")
                .write_u64(d->Gold());
            (void)g_pocketHud.assign(w.view());
            b.SetTexts(hdr, "Roguelike", g_pocketHud.view());
        }
        else
        {
            b.SetTexts(hdr, "Roguelike", "");
        }
    }
    const NodeId pane = b.AddNode(body, UiNodeKind::TerminalPane, 0, UiSizeMode::Fill);
    if (d == nullptr || pane == kInvalidNode)
    {
        return;
    }
    const std::size_t rows = std::min<std::size_t>(roguelike::DungeonEngine::kMapHeight, 9U);
    const std::size_t cols = std::min<std::size_t>(roguelike::DungeonEngine::kMapWidth, 42U);
    for (std::size_t y = 0U; y < rows; ++y)
    {
        std::array<char, 48U> rowBuf{};
        for (std::size_t x = 0U; x < cols; ++x)
        {
            char ch = ' ';
            if (x == d->PlayerX() && y == d->PlayerY())
            {
                ch = '@';
            }
            else if (d->IsExplored(static_cast<std::uint8_t>(x), static_cast<std::uint8_t>(y)))
            {
                const bool stairs = (x == d->StairsX() && y == d->StairsY());
                const bool wall =
                    (d->TileAt(static_cast<std::uint8_t>(x), static_cast<std::uint8_t>(y)) ==
                     roguelike::TileKind::Wall);
                ch = stairs ? '>' : (wall ? '#' : '.');
            }
            rowBuf[x] = ch;
        }
        (void)g_pocketScratch[y].assign({rowBuf.data(), cols});
        g_pocketLines[y] = g_pocketScratch[y].view();
    }
    if (d->LogCount() > 0U)
    {
        (void)g_pocketScratch[rows].assign(d->LogEntry(d->LogCount() - 1U));
        g_pocketLines[rows] = g_pocketScratch[rows].view();
    }
    else
    {
        g_pocketLines[rows] = "Arrows:Move  Enter:New";
    }
    auto& pn = b.Tree().Node(pane);
    pn.userData = g_pocketLines.data();
    pn.i0 = static_cast<std::int32_t>(rows + 1U);
}

void HandleGameInput(DesktopShell& shell, const ShellInputEvent& ev) noexcept
{
    auto* g = shell.ActiveStateAs<native_games::ArcadeGameEngine>();
    if (g == nullptr)
    {
        return;
    }
    if (ev.key == ShellKey::Tab || ev.key == ShellKey::Enter)
    {
        const auto mode = (ev.key == ShellKey::Tab) ? (g->Mode() == native_games::ArcadeMode::Snake
                                                           ? native_games::ArcadeMode::Breakout
                                                           : native_games::ArcadeMode::Snake)
                                                    : g->Mode();
        g->Reset(mode, 0x13579BDFU, true);
        g->Start();
        return;
    }
    const bool snake = (g->Mode() == native_games::ArcadeMode::Snake);
    if (ev.key == ShellKey::Left || ev.key == ShellKey::Right)
    {
        snake ? g->SetDirection(ev.key == ShellKey::Left ? native_games::Direction::Left
                                                         : native_games::Direction::Right)
              : g->MovePaddle(ev.key == ShellKey::Left ? -2 : 2);
    }
    else if (snake && (ev.key == ShellKey::Up || ev.key == ShellKey::Down))
    {
        g->SetDirection(ev.key == ShellKey::Up ? native_games::Direction::Up
                                               : native_games::Direction::Down);
    }
}

void HandleRoguelikeInput(DesktopShell& shell, const ShellInputEvent& ev) noexcept
{
    auto* d = shell.ActiveStateAs<roguelike::DungeonEngine>();
    if (d == nullptr)
    {
        return;
    }
    const std::array<roguelike::MoveAction, 4U> kMoves{
        roguelike::MoveAction::North, roguelike::MoveAction::South, roguelike::MoveAction::West,
        roguelike::MoveAction::East};
    (ev.key == ShellKey::Enter)
        ? d->NewGame(0x2468ACE1U + d->Turns())
        : ((ev.key >= ShellKey::Up && ev.key <= ShellKey::Right)
               ? (void)d->StepTurn(kMoves[static_cast<std::size_t>(ev.key) -
                                          static_cast<std::size_t>(ShellKey::Up)])
               : void());
}

} // namespace

void InitPocketView(DesktopShell& shell, ActiveAppId appId, std::uint64_t nowMs) noexcept
{
    if (appId == ActiveAppId::NativeGames)
    {
        auto* g = shell.EmplaceActiveState<native_games::ArcadeGameEngine>();
        g->Reset(native_games::ArcadeMode::Snake, 0x13579BDFU, true);
        g->Start();
    }
    else if (appId == ActiveAppId::Roguelike)
    {
        shell.EmplaceActiveState<roguelike::DungeonEngine>()->NewGame(0x2468ACE1U);
    }
    else if (appId == ActiveAppId::Emulators)
    {
        InitEmulatorView(shell, nowMs);
    }
    else if (appId == ActiveAppId::Terminal)
    {
        auto* term = shell.EmplaceActiveState<terminal::Vt100TerminalCore>();
        term->WriteUtf8("\x1b[32mgbx@tdeck\x1b[0m:~$ uname -a\nGearbox6 bare-metal ESP32-S3\n$ ");
    }
    else if (appId == ActiveAppId::MeshCommunicator || appId == ActiveAppId::TelegramCommunicator)
    {
        InitFeedView(shell, appId, nowMs);
    }
    else
    {
        InitUtilityView(shell, appId, nowMs);
    }
}

void HandlePocketInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    if (ev.key == ShellKey::Back)
    {
        shell.ReturnHome();
        return;
    }
    const ActiveAppId app = shell.CurrentApp();
    if (app == ActiveAppId::NativeGames)
    {
        HandleGameInput(shell, ev);
    }
    else if (app == ActiveAppId::Roguelike)
    {
        HandleRoguelikeInput(shell, ev);
    }
    else if (app == ActiveAppId::Emulators)
    {
        HandleEmulatorInput(shell, ev, nowMs);
    }
    else if (app == ActiveAppId::Terminal)
    {
        auto* term = shell.ActiveStateAs<terminal::Vt100TerminalCore>();
        if (term != nullptr && ev.key == ShellKey::Char && ev.ascii >= 32 && ev.ascii <= 126)
        {
            term->WriteUtf8({&ev.ascii, 1U});
        }
        else if (term != nullptr && ev.key == ShellKey::Enter)
        {
            term->WriteUtf8("\n$ ");
        }
    }
    else if (app == ActiveAppId::MeshCommunicator || app == ActiveAppId::TelegramCommunicator)
    {
        HandleFeedInput(shell, ev, nowMs);
    }
    else
    {
        HandleUtilityInput(shell, ev, nowMs);
    }
}

void TickPocketView(DesktopShell& shell, std::uint64_t nowMs) noexcept
{
    const std::uint64_t dt = (nowMs > shell.LastTickMs()) ? (nowMs - shell.LastTickMs()) : 0ULL;
    shell.SetLastTickMs(nowMs);
    const auto dt32 = static_cast<std::uint32_t>(std::min<std::uint64_t>(dt, 500ULL));
    if (shell.CurrentApp() == ActiveAppId::NativeGames)
    {
        if (auto* g = shell.ActiveStateAs<native_games::ArcadeGameEngine>(); g != nullptr)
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
    const ActiveAppId app = shell.CurrentApp();
    if (app == ActiveAppId::NativeGames)
    {
        BuildGamesNodes(shell, b, body);
        return;
    }
    if (app == ActiveAppId::Roguelike)
    {
        BuildRoguelikeNodes(shell, b, body);
        return;
    }
    if (app == ActiveAppId::Emulators)
    {
        BuildEmulatorViewNodes(shell, b, body);
        return;
    }
    if (app == ActiveAppId::Terminal)
    {
        BuildTerminalNodes(shell, b, body);
        return;
    }
    (app == ActiveAppId::MeshCommunicator || app == ActiveAppId::TelegramCommunicator)
        ? BuildFeedViewNodes(shell, b, body)
        : BuildUtilityViewNodes(shell, b, body);
}

} // namespace gbx::apps::desktop_shell::views
