#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>

#include "gbx/Api/Graphics/GlyphAtlas.hpp"
#include "gbx/Applications/Emulators/Chip8Vm.hpp"
#include "gbx/Applications/NativeGames/ArcadeGameEngine.hpp"
#include "gbx/Applications/Roguelike/DungeonEngine.hpp"
#include "gbx/Applications/Terminal/Vt100TerminalCore.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

using api::graphics::ColorRgb565;
using api::graphics::GlyphAtlas;
using api::graphics::Rgb565Canvas;
using api::user_interface::ThemePalette;

constexpr std::array<std::uint8_t, 38U> kChip8DemoRom{{
    0x60U, 0x08U, 0x61U, 0x06U, 0x62U, 0x02U, 0x63U, 0x01U, 0xA2U, 0x20U, 0x00U, 0xE0U, 0xD0U,
    0x16U, 0x80U, 0x24U, 0x30U, 0x38U, 0x12U, 0x16U, 0x60U, 0x04U, 0x81U, 0x34U, 0x31U, 0x18U,
    0x12U, 0x1EU, 0x61U, 0x04U, 0x12U, 0x0AU, 0x3CU, 0x7EU, 0xDBU, 0xFFU, 0x66U, 0x3CU,
}};

[[nodiscard]] ColorRgb565 AnsiToColor(terminal::AnsiColor c, const ThemePalette& t) noexcept
{
    const std::array<ColorRgb565, 8U> kPalette{
        t.m_textPrimary, ColorRgb565::from_raw(0xF9A6U), t.m_readyOk,    t.m_pendingAmber,
        t.m_focusTop,    ColorRgb565::from_raw(0xD39FU), t.m_accentLink, t.m_textMuted};
    return kPalette[std::min<std::size_t>(static_cast<std::size_t>(c), 7U)];
}

void DrawGames(const DesktopShell& shell, Rgb565Canvas& canvas) noexcept
{
    const auto* g = shell.ActiveStateAs<native_games::ArcadeGameEngine>();
    const ThemePalette& t = shell.Theme();
    if (g != nullptr)
    {
        std::span<std::uint16_t> dst{canvas.MutableRowPixels(44U).data(), 320U * 174U};
        (void)g->DrawToBuffer(dst, 320U, 174U);
        std::array<char, 40U> hud{};
        foundation::BufferWriter w{hud};
        w.write(g->Mode() == native_games::ArcadeMode::Snake ? "SNAKE" : "BRICK");
        w.write(" S:").write_u64(g->Score()).write(" T:").write_u64(g->Ticks());
        DrawClippedText(canvas, {6, 46, 200U, 10U}, w.view(), t.m_accentLink);
    }
    DrawSoftKeys(canvas, "Back:Home", "Enter:Start/Rst", "Tab:Mode", t);
}

void DrawRoguelike(const DesktopShell& shell, Rgb565Canvas& canvas) noexcept
{
    const auto* d = shell.ActiveStateAs<roguelike::DungeonEngine>();
    const ThemePalette& t = shell.Theme();
    if (d == nullptr)
    {
        return;
    }
    for (std::uint8_t y = 0U; y < roguelike::DungeonEngine::kMapHeight; ++y)
    {
        for (std::uint8_t x = 0U; x < roguelike::DungeonEngine::kMapWidth; ++x)
        {
            const std::int32_t px = 6 + static_cast<std::int32_t>(x) * 6;
            const std::int32_t py = 46 + static_cast<std::int32_t>(y) * 7;
            if (x == d->PlayerX() && y == d->PlayerY())
            {
                (void)GlyphAtlas::DrawGlyph(canvas, px, py, U'@', t.m_readyOk);
            }
            else if (d->IsExplored(x, y))
            {
                const bool stairs = (x == d->StairsX() && y == d->StairsY());
                const bool wall = (d->TileAt(x, y) == roguelike::TileKind::Wall);
                const char32_t ch = stairs ? U'>' : (wall ? U'#' : U'.');
                const auto col =
                    stairs ? t.m_accentLink
                           : (wall ? t.m_textMuted
                                   : (d->IsVisible(x, y) ? t.m_textPrimary : t.m_divider));
                (void)GlyphAtlas::DrawGlyph(canvas, px, py, ch, col);
            }
        }
    }
    std::array<char, 40U> hud{};
    foundation::BufferWriter hw{hud};
    hw.write("HP:").write_i64(d->PlayerHp()).write("/").write_i64(d->PlayerMaxHp());
    DrawClippedText(canvas, {204, 48, 110U, 10U}, hw.view(), t.m_readyOk);
    hud.fill('\0');
    foundation::BufferWriter gw{hud};
    gw.write("D:").write_u64(d->Depth()).write(" G:").write_u64(d->Gold());
    DrawClippedText(canvas, {204, 62, 110U, 10U}, gw.view(), t.m_pendingAmber);
    if (d->LogCount() > 0U)
    {
        DrawClippedText(canvas, {6, 196, 308U, 12U}, d->LogEntry(d->LogCount() - 1U),
                        t.m_accentLink);
    }
    DrawSoftKeys(canvas, "Back:Home", "Arrows:Move", "Enter:New", t);
}

void DrawChip8(const DesktopShell& shell, Rgb565Canvas& canvas) noexcept
{
    const auto* vm = shell.ActiveStateAs<emulators::Chip8Vm>();
    const ThemePalette& t = shell.Theme();
    if (vm != nullptr)
    {
        constexpr std::int32_t kScale = 4;
        canvas.FillRect({30, 56, 260U, 132U}, ColorRgb565::from_raw(0x0000U));
        canvas.StrokeRect({30, 56, 260U, 132U}, t.m_accentLink);
        for (std::uint8_t y = 0U; y < emulators::Chip8Vm::kDisplayHeight; ++y)
        {
            for (std::uint8_t x = 0U; x < emulators::Chip8Vm::kDisplayWidth; ++x)
            {
                if (vm->GetPixel(x, y))
                {
                    canvas.FillRect(MakeRect(32 + x * kScale, 58 + y * kScale, kScale, kScale),
                                    t.m_readyOk);
                }
            }
        }
        std::array<char, 32U> info{};
        foundation::BufferWriter w{info};
        w.write("PC:")
            .write_hex(vm->ProgramCounter(), 3U)
            .write(" CYC:")
            .write_u64(vm->CycleCount());
        DrawClippedText(canvas, {32, 194, 256U, 12U}, w.view(), t.m_textMuted);
    }
    DrawSoftKeys(canvas, "Back:Home", "CHIP-8 Demo", "Enter:Reset", t);
}

void DrawTerminal(const DesktopShell& shell, Rgb565Canvas& canvas) noexcept
{
    const auto* term = shell.ActiveStateAs<terminal::Vt100TerminalCore>();
    const ThemePalette& t = shell.Theme();
    if (term != nullptr)
    {
        const std::size_t rows = std::min<std::size_t>(term->GetTotalLines(), 14U);
        for (std::size_t r = 0U; r < rows; ++r)
        {
            const std::size_t back = rows - 1U - r;
            const std::int32_t py = 48 + static_cast<std::int32_t>(r) * 11;
            for (std::size_t c = 0U; c < terminal::Vt100TerminalCore::kColumns; ++c)
            {
                const auto cell = term->GetCell(back, c);
                if (cell.has_value() && cell.value().GetGlyph() != U' ')
                {
                    (void)GlyphAtlas::DrawGlyph(canvas, 6 + static_cast<std::int32_t>(c) * 6, py,
                                                cell.value().GetGlyph(),
                                                AnsiToColor(cell.value().GetColor(), t));
                }
            }
        }
        const std::int32_t cx = 6 + static_cast<std::int32_t>(term->GetCursorColumn()) * 6;
        const std::int32_t cy = 48 + static_cast<std::int32_t>(rows - 1U) * 11 + 8;
        canvas.FillRect(MakeRect(cx, cy, 5, 2), t.m_readyOk);
    }
    DrawSoftKeys(canvas, "Back:Home", "Type:VT100", "Enter:NL", t);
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
        auto* vm = shell.EmplaceActiveState<emulators::Chip8Vm>();
        (void)vm->LoadRom(kChip8DemoRom);
        (void)vm->RunCycles(12U);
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
    else if (app == ActiveAppId::Emulators && ev.key == ShellKey::Enter)
    {
        auto* vm = shell.ActiveStateAs<emulators::Chip8Vm>();
        if (vm != nullptr)
        {
            (void)vm->LoadRom(kChip8DemoRom);
        }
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
        auto* g = shell.ActiveStateAs<native_games::ArcadeGameEngine>();
        if (g != nullptr)
        {
            (void)g->AdvanceMs(dt32);
        }
    }
    else if (shell.CurrentApp() == ActiveAppId::Emulators)
    {
        auto* vm = shell.ActiveStateAs<emulators::Chip8Vm>();
        if (vm != nullptr && dt32 > 0U)
        {
            (void)vm->RunCycles(12U);
            vm->TickTimers();
        }
    }
    else
    {
        TickUtilityView(shell, nowMs);
    }
}

void RenderPocketView(const DesktopShell& shell, Rgb565Canvas& canvas) noexcept
{
    const ActiveAppId app = shell.CurrentApp();
    if (app == ActiveAppId::NativeGames)
    {
        return DrawGames(shell, canvas);
    }
    if (app == ActiveAppId::Roguelike)
    {
        return DrawRoguelike(shell, canvas);
    }
    if (app == ActiveAppId::Emulators)
    {
        return DrawChip8(shell, canvas);
    }
    if (app == ActiveAppId::Terminal)
    {
        return DrawTerminal(shell, canvas);
    }
    (app == ActiveAppId::MeshCommunicator || app == ActiveAppId::TelegramCommunicator)
        ? RenderFeedView(shell, canvas)
        : RenderUtilityView(shell, canvas);
}

} // namespace gbx::apps::desktop_shell::views
