#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <string_view>

#include "DesktopShellDemoRoms.hpp"
#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"
#include "gbx/Applications/Emulators/Chip8Vm.hpp"
#include "gbx/Applications/Emulators/GameBoyVm.hpp"
#include "gbx/Applications/Emulators/NesVm.hpp"
#include "gbx/Applications/Emulators/ZMachineVm.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

using api::graphics::ColorRgb565;
using api::graphics::Rgb565Canvas;
using api::graphics::e72::E72IconId;
using api::graphics::e72::E72Renderer;
using api::user_interface::tree::kFlagAccent;
using api::user_interface::tree::kInvalidNode;
using api::user_interface::tree::PixelViewportCallback;
using demo_roms::kChip8DemoRom;
using demo_roms::kGameBoyDemoRom;
using demo_roms::kNesDemoChr;
using demo_roms::kNesDemoPrg;
using demo_roms::kZMachineDemoStory;

enum class EmulatorCoreKind : std::uint8_t
{
    Chip8 = 0U,
    GameBoy = 1U,
    Nes = 2U,
    ZMachine = 3U,
};

constexpr std::uint8_t kCoreCount = 4U;
constexpr std::array<std::string_view, kCoreCount> kCoreNames{
    {"CHIP-8", "GB SM83", "NES 6502", "Z-MACH v3"}};

std::array<foundation::StaticString<52U>, 8U> g_zScratch{};
std::array<std::string_view, 8U> g_zLines{};
foundation::StaticString<40U> g_emuMeta{};

[[nodiscard]] EmulatorCoreKind ActiveCore(const DesktopShell& shell) noexcept
{
    return static_cast<EmulatorCoreKind>(shell.ActiveEmulatorCore() % kCoreCount);
}

void DrawChip8Viewport(const void* ctx, Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                       std::int32_t w, std::int32_t h) noexcept
{
    const auto* vm = static_cast<const emulators::Chip8Vm*>(ctx);
    E72Renderer::FillRect(canvas, x, y, w, h, E72Renderer::C565(0x0000U));
    if (vm == nullptr)
    {
        return;
    }
    const std::int32_t ox = x + (w - 256) / 2;
    const std::int32_t oy = y + (h - 128) / 2;
    const ColorRgb565 fg = E72Renderer::C565(0x570DU);
    for (std::uint8_t py = 0U; py < emulators::Chip8Vm::kDisplayHeight; ++py)
    {
        for (std::uint8_t px = 0U; px < emulators::Chip8Vm::kDisplayWidth; ++px)
        {
            if (vm->GetPixel(px, py))
            {
                E72Renderer::FillRect(canvas, ox + px * 4, oy + py * 4, 4, 4, fg);
            }
        }
    }
}

void DrawGameBoyViewport(const void* ctx, Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                         std::int32_t w, std::int32_t h) noexcept
{
    const auto* vm = static_cast<const emulators::GameBoyVm*>(ctx);
    E72Renderer::FillRect(canvas, x, y, w, h, E72Renderer::C565(0x0841U));
    if (vm != nullptr)
    {
        std::span<std::uint16_t> fb{canvas.MutableRowPixels(0U).data(),
                                    DesktopShell::kFramebufferPixels};
        (void)vm->RenderRgb565(fb);
    }
}

void DrawNesViewport(const void* ctx, Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                     std::int32_t w, std::int32_t h) noexcept
{
    const auto* vm = static_cast<const emulators::NesVm*>(ctx);
    E72Renderer::FillRect(canvas, x, y, w, h, E72Renderer::C565(0x0841U));
    if (vm != nullptr)
    {
        std::span<std::uint16_t> fb{canvas.MutableRowPixels(0U).data(),
                                    DesktopShell::kFramebufferPixels};
        (void)vm->RenderRgb565(fb);
    }
}

PixelViewportCallback g_emuCallback{DrawChip8Viewport, nullptr};

void LoadCore(DesktopShell& shell, EmulatorCoreKind core) noexcept
{
    shell.SetActiveEmulatorCore(static_cast<std::uint8_t>(core));
    if (core == EmulatorCoreKind::Chip8)
    {
        auto* vm = shell.EmplaceActiveState<emulators::Chip8Vm>();
        (void)vm->LoadRom(kChip8DemoRom);
        (void)vm->RunCycles(12U);
    }
    else if (core == EmulatorCoreKind::GameBoy)
    {
        auto* vm = shell.EmplaceActiveState<emulators::GameBoyVm>();
        (void)vm->LoadRom(kGameBoyDemoRom);
        (void)vm->RunSteps(4096U);
    }
    else if (core == EmulatorCoreKind::Nes)
    {
        auto* vm = shell.EmplaceActiveState<emulators::NesVm>();
        (void)vm->LoadPrgChr(kNesDemoPrg, kNesDemoChr);
        (void)vm->RunSteps(3200U);
    }
    else
    {
        auto* vm = shell.EmplaceActiveState<emulators::ZMachineVm>();
        (void)vm->LoadStory(kZMachineDemoStory);
        (void)vm->RunSteps(32U);
    }
}

void HandleCoreArrows(DesktopShell& shell, EmulatorCoreKind core, ShellKey key) noexcept
{
    const auto dir = static_cast<std::size_t>(key) - static_cast<std::size_t>(ShellKey::Up);
    if (core == EmulatorCoreKind::Chip8)
    {
        static constexpr std::array<std::uint8_t, 4U> kKeys{{2U, 8U, 4U, 6U}};
        if (auto* vm = shell.ActiveStateAs<emulators::Chip8Vm>(); vm != nullptr)
        {
            vm->SetKeyState(kKeys[dir], true);
        }
    }
    else if (core == EmulatorCoreKind::GameBoy)
    {
        if (auto* vm = shell.ActiveStateAs<emulators::GameBoyVm>(); vm != nullptr)
        {
            const std::uint16_t reg = (dir >= 2U) ? 0xFF43U : 0xFF42U;
            const std::int32_t d = (dir == 1U || dir == 3U) ? 4 : -4;
            vm->WriteByte(reg, static_cast<std::uint8_t>(vm->ReadByte(reg) + d));
        }
    }
    else if (core == EmulatorCoreKind::Nes)
    {
        static constexpr std::array<emulators::NesButton, 4U> kBtns{
            {emulators::NesButton::Up, emulators::NesButton::Down, emulators::NesButton::Left,
             emulators::NesButton::Right}};
        if (auto* vm = shell.ActiveStateAs<emulators::NesVm>(); vm != nullptr)
        {
            vm->SetButton(kBtns[dir], true);
            vm->WritePalette(1U, static_cast<std::uint8_t>((vm->StepCount() + 0x11U) & 0x3FU));
        }
    }
}

} // namespace

void InitEmulatorView(DesktopShell& shell, std::uint64_t) noexcept
{
    LoadCore(shell, EmulatorCoreKind::Chip8);
}

void HandleEmulatorInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t) noexcept
{
    const EmulatorCoreKind core = ActiveCore(shell);
    if (ev.key == ShellKey::Tab)
    {
        LoadCore(shell, static_cast<EmulatorCoreKind>((static_cast<std::uint8_t>(core) + 1U) %
                                                      kCoreCount));
    }
    else if (ev.key == ShellKey::Enter)
    {
        LoadCore(shell, core);
    }
    else if (ev.key >= ShellKey::Up && ev.key <= ShellKey::Right)
    {
        HandleCoreArrows(shell, core, ev.key);
    }
}

void TickEmulatorView(DesktopShell& shell, std::uint64_t) noexcept
{
    const EmulatorCoreKind core = ActiveCore(shell);
    if (core == EmulatorCoreKind::Chip8)
    {
        if (auto* vm = shell.ActiveStateAs<emulators::Chip8Vm>(); vm != nullptr)
        {
            (void)vm->RunCycles(12U);
            vm->TickTimers();
        }
    }
    else if (core == EmulatorCoreKind::GameBoy)
    {
        if (auto* vm = shell.ActiveStateAs<emulators::GameBoyVm>(); vm != nullptr)
        {
            (void)vm->RunSteps(8U);
        }
    }
    else if (core == EmulatorCoreKind::Nes)
    {
        if (auto* vm = shell.ActiveStateAs<emulators::NesVm>(); vm != nullptr)
        {
            (void)vm->RunSteps(8U);
        }
    }
    else if (auto* vm = shell.ActiveStateAs<emulators::ZMachineVm>();
             vm != nullptr && !vm->HasQuit())
    {
        (void)vm->RunSteps(4U);
    }
}

void BuildEmulatorViewNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const EmulatorCoreKind core = ActiveCore(shell);
    std::array<char, 40U> meta{};
    foundation::BufferWriter mw{meta};
    const NodeId hdr = b.AddNode(body, UiNodeKind::ChatHeader, 24, UiSizeMode::Fixed);
    if (core == EmulatorCoreKind::ZMachine)
    {
        const auto* vm = shell.ActiveStateAs<emulators::ZMachineVm>();
        std::size_t lineCount = 0U;
        if (vm != nullptr)
        {
            mw.write(vm->HasQuit() ? "DONE" : "RUN").write(" STP:").write_u64(vm->StepCount());
            std::array<char, 256U> text{};
            std::string_view rem{text.data(), vm->CopyTranscript(text)};
            while (!rem.empty() && lineCount < g_zScratch.size())
            {
                const std::size_t nl = rem.find('\n');
                const std::size_t take =
                    std::min<std::size_t>(nl == std::string_view::npos ? rem.size() : nl, 48U);
                (void)g_zScratch[lineCount].assign(rem.substr(0U, take));
                g_zLines[lineCount] = g_zScratch[lineCount].view();
                ++lineCount;
                rem = (nl == std::string_view::npos) ? std::string_view{} : rem.substr(nl + 1U);
            }
        }
        const NodeId pane = b.AddNode(body, UiNodeKind::TerminalPane, 0, UiSizeMode::Fill);
        if (pane != kInvalidNode)
        {
            b.Tree().Node(pane).userData = g_zLines.data();
            b.Tree().Node(pane).i0 = static_cast<std::int32_t>(lineCount);
        }
    }
    else
    {
        if (core == EmulatorCoreKind::Chip8)
        {
            const auto* vm = shell.ActiveStateAs<emulators::Chip8Vm>();
            if (vm != nullptr)
            {
                mw.write("PC:").write_hex(vm->ProgramCounter(), 3U);
            }
            g_emuCallback = {DrawChip8Viewport, vm};
        }
        else if (core == EmulatorCoreKind::GameBoy)
        {
            const auto* vm = shell.ActiveStateAs<emulators::GameBoyVm>();
            if (vm != nullptr)
            {
                mw.write("PC:").write_hex(vm->RegPc(), 4U);
            }
            g_emuCallback = {DrawGameBoyViewport, vm};
        }
        else
        {
            const auto* vm = shell.ActiveStateAs<emulators::NesVm>();
            if (vm != nullptr)
            {
                mw.write("PC:").write_hex(vm->RegPc(), 4U);
            }
            g_emuCallback = {DrawNesViewport, vm};
        }
        const NodeId vp = b.AddNode(body, UiNodeKind::PixelViewport, 0, UiSizeMode::Fill);
        if (vp != kInvalidNode)
        {
            b.Tree().Node(vp).flags |= kFlagAccent;
            b.Tree().Node(vp).userData = &g_emuCallback;
        }
    }
    if (hdr != kInvalidNode)
    {
        b.Tree().Node(hdr).icon = E72IconId::Games;
        (void)g_emuMeta.assign(mw.view());
        b.SetTexts(hdr, kCoreNames[static_cast<std::size_t>(core)], g_emuMeta.view());
    }
}

} // namespace gbx::apps::desktop_shell::views
