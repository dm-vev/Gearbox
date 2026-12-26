#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>
#include <span>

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

using api::graphics::Rgb565Canvas;
using api::graphics::e72::E72IconId;
using api::graphics::e72::E72Renderer;
using api::user_interface::tree::kFlagAccent;
using api::user_interface::tree::kInvalidNode;
using api::user_interface::tree::PixelViewportCallback;
using namespace demo_roms;
using namespace emulators;

enum class Core : std::uint8_t
{
    Chip8 = 0U,
    GameBoy = 1U,
    Nes = 2U,
    ZMachine = 3U,
};

constexpr std::uint8_t kCoreCount = 4U;
constexpr std::array<std::string_view, kCoreCount> kCoreNames{
    {"CHIP-8", "GB SM83", "NES 6502", "Z-MACH v3"}};
constexpr std::array<std::uint16_t, 4U> kDmgPal{{0xEF5BU, 0xA66FU, 0x542AU, 0x1A06U}};

[[nodiscard]] Core ActiveCore(const DesktopShell& shell) noexcept
{
    return static_cast<Core>(shell.ActiveEmulatorCore() % kCoreCount);
}

[[nodiscard]] std::uint16_t SampleGbPixel(const GameBoyVm& vm, std::uint8_t lcdc, std::uint8_t bgp,
                                          std::uint8_t mx, std::uint8_t my) noexcept
{
    if ((lcdc & 0x81U) != 0x81U)
        return kDmgPal[0U];
    const auto map = static_cast<std::uint16_t>((lcdc & 0x08U) != 0U ? 0x9C00U : 0x9800U);
    const std::uint8_t tile =
        vm.ReadByte(static_cast<std::uint16_t>(map + ((my / 8U) & 31U) * 32U + ((mx / 8U) & 31U)));
    const std::size_t base =
        (lcdc & 0x10U) != 0U ? static_cast<std::size_t>(tile) * 16U
                             : static_cast<std::size_t>(0x1000 + static_cast<int8_t>(tile) * 16);
    const std::size_t off = base + static_cast<std::size_t>(my & 7U) * 2U;
    const auto lo = vm.ReadByte(static_cast<std::uint16_t>(0x8000U + (off & 0x1FFFU)));
    const auto hi = vm.ReadByte(static_cast<std::uint16_t>(0x8000U + ((off + 1U) & 0x1FFFU)));
    const auto sh = static_cast<std::uint8_t>(7U - (mx & 7U));
    return kDmgPal[(bgp >> ((((lo >> sh) & 1U) | (((hi >> sh) & 1U) << 1U)) * 2U)) & 3U];
}

void DrawChip8Viewport(const void* ctx, Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                       std::int32_t w, std::int32_t h) noexcept
{
    const auto* vm = static_cast<const Chip8Vm*>(ctx);
    E72Renderer::FillRect(canvas, x, y, w, h, E72Renderer::C565(0x0000U));
    if (vm == nullptr || w < Chip8Vm::kDisplayWidth || h < Chip8Vm::kDisplayHeight)
        return;
    const auto sc = std::min<std::int32_t>(w / Chip8Vm::kDisplayWidth, h / Chip8Vm::kDisplayHeight);
    const std::int32_t dw = sc * Chip8Vm::kDisplayWidth, dh = sc * Chip8Vm::kDisplayHeight;
    const std::int32_t ox = x + (w - dw) / 2, oy = y + (h - dh) / 2;
    E72Renderer::StrokeRoundRect(canvas, ox - 2, oy - 2, dw + 4, dh + 4, 2,
                                 E72Renderer::C565(0x3186U));
    for (std::uint8_t py = 0U; py < Chip8Vm::kDisplayHeight; ++py)
        for (std::uint8_t px = 0U; px < Chip8Vm::kDisplayWidth; ++px)
            if (vm->GetPixel(px, py))
                E72Renderer::FillRect(canvas, ox + px * sc, oy + py * sc, sc, sc,
                                      E72Renderer::C565(0x570DU));
}

void DrawGameBoyViewport(const void* ctx, Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                         std::int32_t w, std::int32_t h) noexcept
{
    const auto* vm = static_cast<const GameBoyVm*>(ctx);
    E72Renderer::FillRect(canvas, x, y, w, h, E72Renderer::C565(0x0841U));
    if (vm == nullptr || w <= 8 || h <= 4)
    {
        return;
    }
    const std::int32_t dw = std::min<std::int32_t>(w - 8, 240);
    const std::int32_t dh = std::min<std::int32_t>(h - 4, 122);
    const std::int32_t ox = x + (w - dw) / 2;
    const std::int32_t oy = y + (h - dh) / 2;
    if (ox < 0 || oy < 0 || (ox + dw) > canvas.Width() || (oy + dh) > canvas.Height())
    {
        return;
    }
    E72Renderer::StrokeRoundRect(canvas, ox - 2, oy - 2, dw + 4, dh + 4, 2,
                                 E72Renderer::C565(0x4208U));
    const std::uint8_t lcdc = vm->ReadByte(0xFF40U), scy = vm->ReadByte(0xFF42U);
    const std::uint8_t scx = vm->ReadByte(0xFF43U), bgp = vm->ReadByte(0xFF47U);
    for (std::int32_t dy = 0; dy < dh; ++dy)
    {
        const auto my = static_cast<std::uint8_t>((dy * GameBoyVm::kDisplayHeight) / dh + scy);
        auto row = canvas.MutableRowPixels(static_cast<std::uint16_t>(oy + dy));
        for (std::int32_t dx = 0; dx < dw; ++dx)
        {
            const auto mx = static_cast<std::uint8_t>((dx * GameBoyVm::kDisplayWidth) / dw + scx);
            row[static_cast<std::size_t>(ox) + static_cast<std::size_t>(dx)] =
                SampleGbPixel(*vm, lcdc, bgp, mx, my);
        }
    }
}

void DrawNesViewport(const void* ctx, Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                     std::int32_t w, std::int32_t h) noexcept
{
    const auto* vm = static_cast<const NesVm*>(ctx);
    E72Renderer::FillRect(canvas, x, y, w, h, E72Renderer::C565(0x0841U));
    if (vm != nullptr && canvas.Width() == NesVm::kTargetWidth &&
        canvas.Height() == NesVm::kTargetHeight && canvas.Stride() == NesVm::kTargetWidth)
    {
        std::span<std::uint16_t> fb{canvas.MutableRowPixels(0U).data(),
                                    DesktopShell::kFramebufferPixels};
        (void)vm->RenderRgb565(fb);
    }
}

PixelViewportCallback g_emuCallback{DrawChip8Viewport, nullptr};

void LoadCore(DesktopShell& shell, Core core) noexcept
{
    shell.SetActiveEmulatorCore(static_cast<std::uint8_t>(core));
    if (core == Core::Chip8)
    {
        auto* vm = shell.EmplaceActiveState<Chip8Vm>();
        (void)vm->LoadRom(kChip8DemoRom);
        (void)vm->RunCycles(12U);
    }
    else if (core == Core::GameBoy)
    {
        auto* vm = shell.EmplaceActiveState<GameBoyVm>();
        (void)vm->LoadRom(kGameBoyDemoRom);
        (void)vm->RunSteps(4096U);
    }
    else if (core == Core::Nes)
    {
        auto* vm = shell.EmplaceActiveState<NesVm>();
        (void)vm->LoadPrgChr(kNesDemoPrg, kNesDemoChr);
        (void)vm->RunSteps(3200U);
    }
    else
    {
        auto* vm = shell.EmplaceActiveState<ZMachineVm>();
        (void)vm->LoadStory(kZMachineDemoStory);
        (void)vm->RunSteps(32U);
    }
}

void HandleCoreArrows(DesktopShell& shell, Core core, ShellKey key) noexcept
{
    const auto dir = static_cast<std::size_t>(key) - static_cast<std::size_t>(ShellKey::Up);
    if (core == Core::Chip8)
    {
        constexpr std::array<std::uint8_t, 4U> kKeys{{2U, 8U, 4U, 6U}};
        if (auto* vm = shell.ActiveStateAs<Chip8Vm>(); vm != nullptr)
        {
            vm->SetKeyState(kKeys[dir], true);
        }
    }
    else if (core == Core::GameBoy)
    {
        if (auto* vm = shell.ActiveStateAs<GameBoyVm>(); vm != nullptr)
        {
            const std::uint16_t reg = (dir >= 2U) ? 0xFF43U : 0xFF42U;
            vm->WriteByte(reg,
                          static_cast<std::uint8_t>(vm->ReadByte(reg) + ((dir & 1U) ? 4 : -4)));
        }
    }
    else if (core == Core::Nes)
    {
        constexpr std::array<NesButton, 4U> kBtns{
            {NesButton::Up, NesButton::Down, NesButton::Left, NesButton::Right}};
        if (auto* vm = shell.ActiveStateAs<NesVm>(); vm != nullptr)
        {
            vm->SetButton(kBtns[dir], true);
            vm->WritePalette(1U, static_cast<std::uint8_t>((vm->StepCount() + 0x11U) & 0x3FU));
        }
    }
}

void FormatCoreTelemetry(const DesktopShell& shell, Core core,
                         foundation::BufferWriter& mw) noexcept
{
    if (core == Core::Chip8)
    {
        const auto* vm = shell.ActiveStateAs<Chip8Vm>();
        if (vm != nullptr)
        {
            mw.write("PC:").write_hex(vm->ProgramCounter(), 3U).write(" SP:");
            mw.write_u64(vm->StackPointer()).write(" CYC:").write_u64(vm->CycleCount());
        }
        g_emuCallback = {DrawChip8Viewport, vm};
    }
    else if (core == Core::GameBoy)
    {
        const auto* vm = shell.ActiveStateAs<GameBoyVm>();
        if (vm != nullptr)
        {
            mw.write("PC:").write_hex(vm->RegPc(), 4U).write(" SCX:");
            mw.write_u64(vm->ReadByte(0xFF43U)).write(" STP:").write_u64(vm->StepCount());
        }
        g_emuCallback = {DrawGameBoyViewport, vm};
    }
    else if (core == Core::Nes)
    {
        const auto* vm = shell.ActiveStateAs<NesVm>();
        if (vm != nullptr)
        {
            mw.write("PC:").write_hex(vm->RegPc(), 4U).write(" SP:");
            mw.write_hex(vm->RegSp(), 2U).write(" STP:").write_u64(vm->StepCount());
        }
        g_emuCallback = {DrawNesViewport, vm};
    }
    else if (const auto* vm = shell.ActiveStateAs<ZMachineVm>(); vm != nullptr)
    {
        mw.write(vm->HasQuit() ? "DONE" : "RUN").write(" PC:");
        mw.write_hex(vm->ProgramCounter(), 4U).write(" STP:").write_u64(vm->StepCount());
    }
}

void BuildZMachinePane(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    auto& sc = SharedScratch();
    const auto* vm = shell.ActiveStateAs<ZMachineVm>();
    std::size_t lineCount = 0U;
    if (vm != nullptr)
    {
        std::array<char, 256U> text{};
        std::string_view rem{text.data(), vm->CopyTranscript(text)};
        while (!rem.empty() && lineCount < 8U)
        {
            const std::size_t nl = rem.find('\n');
            const std::size_t take =
                std::min<std::size_t>(nl == std::string_view::npos ? rem.size() : nl, 48U);
            (void)sc.lines[lineCount].assign(rem.substr(0U, take));
            sc.lineViews[lineCount] = sc.lines[lineCount].view();
            ++lineCount;
            rem = (nl == std::string_view::npos) ? std::string_view{} : rem.substr(nl + 1U);
        }
    }
    const NodeId pane = b.AddNode(body, UiNodeKind::TerminalPane, 0, UiSizeMode::Fill);
    if (pane != kInvalidNode)
    {
        auto& pn = b.Tree().Node(pane);
        pn.userData = sc.lineViews.data();
        pn.i0 = static_cast<std::int32_t>(lineCount);
        pn.i1 = 1;
    }
}

} // namespace

void InitEmulatorView(DesktopShell& shell, std::uint64_t) noexcept
{
    LoadCore(shell, Core::Chip8);
}

void HandleEmulatorInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t) noexcept
{
    const Core core = ActiveCore(shell);
    if (ev.key == ShellKey::Tab)
    {
        LoadCore(shell, static_cast<Core>((static_cast<std::uint8_t>(core) + 1U) % kCoreCount));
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
    const Core core = ActiveCore(shell);
    if (core == Core::Chip8)
    {
        if (auto* vm = shell.ActiveStateAs<Chip8Vm>(); vm != nullptr)
        {
            (void)vm->RunCycles(12U);
            vm->TickTimers();
        }
    }
    else if (core == Core::GameBoy)
    {
        if (auto* vm = shell.ActiveStateAs<GameBoyVm>(); vm != nullptr)
            (void)vm->RunSteps(8U);
    }
    else if (core == Core::Nes)
    {
        if (auto* vm = shell.ActiveStateAs<NesVm>(); vm != nullptr)
            (void)vm->RunSteps(8U);
    }
    else if (auto* vm = shell.ActiveStateAs<ZMachineVm>(); vm != nullptr && !vm->HasQuit())
        (void)vm->RunSteps(4U);
}

void BuildEmulatorViewNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const Core core = ActiveCore(shell);
    const auto coreIdx = static_cast<std::uint8_t>(core);
    AddTabStrip(b, body, {"CHIP-8", "GB", "NES", "Z3"}, coreIdx);
    std::array<char, 40U> meta{};
    foundation::BufferWriter mw{meta};
    FormatCoreTelemetry(shell, core, mw);
    const NodeId hdr = b.AddNode(body, UiNodeKind::ChatHeader, 24, UiSizeMode::Fixed);
    if (hdr != kInvalidNode)
    {
        b.Tree().Node(hdr).icon = E72IconId::Games;
        (void)SharedScratch().labels[0U].assign(mw.view());
        b.SetTexts(hdr, kCoreNames[coreIdx], SharedScratch().labels[0U].view());
    }
    if (core == Core::ZMachine)
    {
        BuildZMachinePane(shell, b, body);
    }
    else if (const NodeId vp = b.AddNode(body, UiNodeKind::PixelViewport, 0, UiSizeMode::Fill);
             vp != kInvalidNode)
    {
        b.Tree().Node(vp).flags |= kFlagAccent;
        b.Tree().Node(vp).userData = &g_emuCallback;
    }
    AddActionStrip(b, body, {"Tab:Core", "Enter:Reset", "Arrows:Pad"});
}

} // namespace gbx::apps::desktop_shell::views
