/*
 * Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
 * Layer: Layer 4 — World1 Applications | Module: GbxApplications (DesktopShell)
 * File: DesktopShellEmulatorBrowser.cpp
 */
#include "DesktopShellAppSeeds.hpp"
#include "DesktopShellEmulatorSession.hpp"
#include "gbx/Applications/Emulators/Chip8Vm.hpp"
#include "gbx/Applications/Emulators/GameBoyVm.hpp"
#include "gbx/Applications/Emulators/ZMachineVm.hpp"
#include "gbx/Foundation/AsciiText.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{
using namespace emulators;
using Key = ShellKey;
constexpr std::size_t kVisible = 6;

std::string_view SystemName(EmulatorSystemKind system) noexcept
{
    switch (system)
    {
    case EmulatorSystemKind::Root:
        return "SD";
    case EmulatorSystemKind::Chip8:
        return "CHIP-8";
    case EmulatorSystemKind::GameBoy:
        return "Game Boy";
    case EmulatorSystemKind::GameBoyColor:
        return "GB Color";
    case EmulatorSystemKind::Nes:
        return "NES";
    case EmulatorSystemKind::InteractiveFiction:
        return "Z-Machine";
    }
    return {};
}

void SelectRow(DesktopShell& sh, Key key, std::uint64_t nowMs) noexcept
{
    auto* lib = sh.LiveContext()->emulators;
    const auto count = lib ? lib->RomCount() : 0U;
    const auto rows = 2U + count + (lib && lib->HasNextPage() ? 1U : 0U);
    if (key == Key::Back)
    {
        return sh.ReturnHome();
    }
    if (key == Key::Tab)
    {
        return InitLiveBrowser(sh, lib && lib->HasNextPage());
    }
    if (key != Key::Enter && key != Key::Menu)
    {
        return StepCursor(sh, key, rows);
    }
    const auto cursor = sh.ActiveCursor();
    if (cursor < 2)
    {
        return sh.OpenApp(cursor ? ActiveAppId::Roguelike : ActiveAppId::NativeGames, nowMs);
    }
    if (!lib || cursor >= rows)
    {
        return;
    }
    if (cursor == 2 + count)
    {
        return InitLiveBrowser(sh, true);
    }
    if (MountLiveRom(sh, *lib, cursor - 2))
    {
        sh.SetActiveSubTab(0);
    }
}

void SetButton(DesktopShell& sh, std::uint8_t key, bool down) noexcept
{
    constexpr GameBoyButton gb[]{GameBoyButton::Up,     GameBoyButton::Down, GameBoyButton::Left,
                                 GameBoyButton::Right,  GameBoyButton::A,    GameBoyButton::B,
                                 GameBoyButton::Select, GameBoyButton::Start};
    if (sh.ActiveEmulatorCore() == 0)
    {
        sh.ActiveStateAs<Chip8Vm>()->SetKeyState(key < 4 ? app_seeds::kChip8Arrows[key] : key,
                                                 down);
    }
    if (sh.ActiveEmulatorCore() == 1)
    {
        sh.ActiveStateAs<GameBoyVm>()->SetButton(gb[key], down);
    }
    if (sh.ActiveEmulatorCore() == 2)
    {
        sh.ActiveStateAs<NesVm>()->SetButton(static_cast<NesButton>((key + 4U) % 8U), down);
    }
}
} // namespace

std::size_t BrowserStart(std::size_t cursor) noexcept
{
    return cursor < kVisible ? 0U : cursor - kVisible + 1U;
}

void InitLiveBrowser(DesktopShell& sh, bool next) noexcept
{
    sh.SetActiveCursor(0);
    sh.SetActiveSubTab(1);
    auto* lib = sh.LiveContext()->emulators;
    if (!lib)
    {
        return;
    }
    const auto st = lib->ScanAll(next);
    lib->Session().message = st ? "" : "SD read failed";
}

void BuildLiveBrowser(const DesktopShell& sh, UiBuilder& b, NodeId body) noexcept
{
    using namespace api::user_interface::tree;
    using namespace api::graphics::e72;
    auto* lib = sh.LiveContext()->emulators;
    const std::size_t count = lib ? lib->RomCount() : 0U;
    const auto rows = 2U + count + (lib && lib->HasNextPage() ? 1U : 0U);
    const auto cursor = std::min(sh.ActiveCursor(), rows - 1U);
    const auto start = BrowserStart(cursor);
    const auto header = b.AddNode(body, UiNodeKind::InfoRow, 22, UiSizeMode::Fixed);
    std::string_view status = lib ? lib->Session().message : "SD unavailable";
    if (status.empty())
    {
        status = count ? "/sd/roms" : "No ROMs in /sd/roms";
    }
    b.SetTexts(header, status, lib && lib->HasNextPage() ? "Tab: More" : "Tab: Refresh");
    const auto list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    for (auto i = start; i < std::min(rows, start + kVisible); ++i)
    {
        const auto* rom = lib && i >= 2 ? lib->RomAt(i - 2) : nullptr;
        const auto id = b.AddNode(list, UiNodeKind::ListRow, 28, UiSizeMode::Fixed);
        auto& node = b.Tree().Node(id);
        node.i1 = 1;
        node.icon = E72IconId::Games;
        node.iconSize = E72IconSize::S24;
        node.font = E72FontFace::Row17;
        if (i == cursor)
        {
            node.flags |= kFlagSelected;
        }
        if (rom)
        {
            b.SetTexts(id, rom->filename.view(), SystemName(rom->system));
        }
        else if (i == 2 + count)
        {
            b.SetTexts(id, "More ROMs", "Tab");
        }
        else
        {
            b.SetTexts(id, i ? "Roguelike" : "Arcade", "Built-in");
        }
    }
    AddAppScrollbar(b, body, 46, 168, kVisible, rows, start);
}

void HandleLiveInput(DesktopShell& sh, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    const auto key = ev.key;
    if (sh.ActiveSubTab() == 1)
    {
        return SelectRow(sh, key, nowMs);
    }
    auto* lib = sh.LiveContext()->emulators;
    if (!lib || !lib->Session().active)
    {
        return InitLiveBrowser(sh);
    }
    auto& state = lib->Session();
    const auto ch = key == Key::Char ? foundation::AsciiText::ToLower(ev.ascii) : 0;
    state.message = {};
    if (key == Key::Back || key == Key::Menu || key == Key::Tab)
    {
        if (!FlushBattery(*lib))
        {
            state.message = "SRAM save failed";
            return;
        }
        CloseLiveEmulator(sh);
        return sh.SetActiveSubTab(1);
    }
    if (ch == 's' || ch == 'l')
    {
        const bool save = ch == 's';
        const bool ok = TransferState(sh, *lib, save);
        state.message =
            save ? (ok ? "State saved" : "Save failed") : (ok ? "State loaded" : "Load failed");
        return;
    }
    if (ch == 'm' || ch == 'p')
    {
        if (ch == 'p')
        {
            state.paused = !state.paused;
        }
        else
        {
            state.muted = !state.muted;
        }
        BindEmulatorAudio(sh, *lib);
        if (state.paused && !FlushBattery(*lib))
        {
            state.message = "SRAM save failed";
        }
        return;
    }
    if (state.paused || sh.ActiveEmulatorCore() == 3)
    {
        return;
    }
    if (key >= Key::Up && key <= Key::Right)
    {
        SetButton(sh, static_cast<std::uint8_t>(static_cast<int>(key) - 1), true);
    }
    else if (sh.ActiveEmulatorCore() == 0 && ch >= 'a' && ch <= 'f')
    {
        sh.ActiveStateAs<Chip8Vm>()->SetKeyState(static_cast<std::uint8_t>(10 + ch - 'a'), true);
    }
    else if (key == Key::Enter || ch == 'a' || ch == 'b' || ch == ' ')
    {
        SetButton(sh, key == Key::Enter ? 7 : (ch == ' ' ? 6 : (ch == 'a' ? 4 : 5)), true);
    }
    else if (sh.ActiveEmulatorCore() == 0 && ch >= '0' && ch <= '9')
    {
        sh.ActiveStateAs<Chip8Vm>()->SetKeyState(static_cast<std::uint8_t>(ch - '0'), true);
    }
    else
    {
        return;
    }
    state.inputPending = true;
}

void TickLiveEmulator(DesktopShell& sh, std::uint64_t nowMs) noexcept
{
    auto* lib = sh.LiveContext()->emulators;
    if (!lib || !lib->Session().active || sh.ActiveSubTab() != 0)
    {
        return;
    }
    auto& state = lib->Session();
    if (state.paused || nowMs < state.nextFrame)
    {
        return;
    }
    state.nextFrame = nowMs + 16U;
    const auto core = sh.ActiveEmulatorCore();
    if (core == 0)
    {
        auto* vm = sh.ActiveStateAs<Chip8Vm>();
        (void)vm->RunCycles(12U);
        vm->TickTimers();
    }
    else if (core == 1)
    {
        auto* vm = sh.ActiveStateAs<GameBoyVm>();
        if (nowMs >= state.rtcMs + 1000U)
        {
            const auto seconds = (nowMs - state.rtcMs) / 1000U;
            state.gb.TickRtcSeconds(static_cast<std::uint32_t>(seconds));
            state.rtcMs += seconds * 1000U;
        }
        (void)vm->RunSteps(4096U);
        if (!vm->SynthesizeAudioFrame())
        {
            state.message = "Audio busy";
        }
    }
    else if (core == 2)
    {
        auto* vm = sh.ActiveStateAs<NesVm>();
        (void)vm->RunSteps(3200U);
        if (!vm->SynthesizeAudioFrame())
        {
            state.message = "Audio busy";
        }
    }
    else if (auto* vm = sh.ActiveStateAs<ZMachineVm>(); !vm->HasQuit())
    {
        (void)vm->RunSteps(32U);
    }
    if (state.inputPending)
    {
        for (std::uint8_t i = 0; i < 8; ++i)
        {
            SetButton(sh, i, false);
        }
        if (core == 0)
        {
            for (std::uint8_t i = 0; i < 16; ++i)
            {
                sh.ActiveStateAs<Chip8Vm>()->SetKeyState(i, false);
            }
        }
        state.inputPending = false;
    }
}
} // namespace gbx::apps::desktop_shell::views
