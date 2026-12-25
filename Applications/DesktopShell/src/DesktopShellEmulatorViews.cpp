#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <string_view>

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
using api::user_interface::ThemePalette;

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

constexpr std::array<std::uint8_t, 38U> kChip8DemoRom{{
    0x60U, 0x08U, 0x61U, 0x06U, 0x62U, 0x02U, 0x63U, 0x01U, 0xA2U, 0x20U, 0x00U, 0xE0U, 0xD0U,
    0x16U, 0x80U, 0x24U, 0x30U, 0x38U, 0x12U, 0x16U, 0x60U, 0x04U, 0x81U, 0x34U, 0x31U, 0x18U,
    0x12U, 0x1EU, 0x61U, 0x04U, 0x12U, 0x0AU, 0x3CU, 0x7EU, 0xDBU, 0xFFU, 0x66U, 0x3CU,
}};

// SM83 demo at 0x0100: writes 2 multi-shade tiles to VRAM, fills BG map, loops SCX++.
constexpr std::array<std::uint8_t, 0x0134U> MakeGameBoyDemoRom() noexcept
{
    std::array<std::uint8_t, 0x0134U> rom{};
    constexpr std::array<std::uint8_t, 51U> kCode{{
        0x21U, 0x10U, 0x80U, 0x06U, 0x08U, 0x3EU, 0xAAU, 0x22U, 0x3EU, 0xCCU, 0x22U, 0x05U, 0x20U,
        0xF7U, 0x06U, 0x08U, 0x3EU, 0xF0U, 0x22U, 0x3EU, 0x0FU, 0x22U, 0x05U, 0x20U, 0xF7U, 0x21U,
        0x00U, 0x98U, 0x0EU, 0x04U, 0x06U, 0x80U, 0x3EU, 0x01U, 0x22U, 0x3EU, 0x02U, 0x22U, 0x05U,
        0x20U, 0xF7U, 0x0DU, 0x20U, 0xF2U, 0xF0U, 0x43U, 0x3CU, 0xE0U, 0x43U, 0x18U, 0xF9U,
    }};
    for (std::size_t i = 0U; i < kCode.size(); ++i)
    {
        rom[0x0100U + i] = kCode[i];
    }
    return rom;
}

constexpr auto kGameBoyDemoRom = MakeGameBoyDemoRom();

// 6502 demo at $8000: sets palette $3F00..$3F03, fills 960 nametable tiles, loops INC $10.
constexpr std::array<std::uint8_t, 65U> kNesDemoPrg{{
    0xA9U, 0x3FU, 0x8DU, 0x06U, 0x20U, 0xA9U, 0x00U, 0x8DU, 0x06U, 0x20U, 0xA9U, 0x0FU, 0x8DU,
    0x07U, 0x20U, 0xA9U, 0x21U, 0x8DU, 0x07U, 0x20U, 0xA9U, 0x16U, 0x8DU, 0x07U, 0x20U, 0xA9U,
    0x30U, 0x8DU, 0x07U, 0x20U, 0xA9U, 0x20U, 0x8DU, 0x06U, 0x20U, 0xA9U, 0x00U, 0x8DU, 0x06U,
    0x20U, 0xA2U, 0x04U, 0xA0U, 0x78U, 0xA9U, 0x01U, 0x8DU, 0x07U, 0x20U, 0xA9U, 0x02U, 0x8DU,
    0x07U, 0x20U, 0x88U, 0xD0U, 0xF3U, 0xCAU, 0xD0U, 0xEEU, 0xE6U, 0x10U, 0x4CU, 0x3CU, 0x80U,
}};

constexpr std::array<std::uint8_t, 48U> kNesDemoChr{{
    0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
    0x00U, 0x00U, 0x00U, 0x00U, 0xAAU, 0x55U, 0xAAU, 0x55U, 0xAAU, 0x55U, 0xAAU, 0x55U,
    0x33U, 0xCCU, 0x33U, 0xCCU, 0x33U, 0xCCU, 0x33U, 0xCCU, 0xFFU, 0x81U, 0xBDU, 0xA5U,
    0xA5U, 0xBDU, 0x81U, 0xFFU, 0x00U, 0x7EU, 0x42U, 0x5AU, 0x5AU, 0x42U, 0x7EU, 0x00U,
}};

constexpr std::uint16_t ZWord(std::uint8_t a, std::uint8_t b, std::uint8_t c, bool end = false)
{
    return static_cast<std::uint16_t>((end ? 0x8000U : 0U) | ((a & 0x1FU) << 10U) |
                                      ((b & 0x1FU) << 5U) | (c & 0x1FU));
}

// Valid Z-Machine v3 story printing "Gearbox Z3!\nReady" then quitting.
constexpr std::array<std::uint8_t, 128U> MakeZMachineDemoStory() noexcept
{
    std::array<std::uint8_t, 128U> s{};
    s[0U] = 3U, s[5U] = 0xC0U, s[7U] = 0x40U, s[9U] = 0x78U, s[13U] = 0x68U, s[15U] = 0x70U;
    constexpr std::array<std::uint16_t, 5U> kLine1{{ZWord(4U, 12U, 10U), ZWord(6U, 23U, 7U),
                                                    ZWord(20U, 29U, 0U), ZWord(4U, 31U, 5U),
                                                    ZWord(11U, 5U, 20U, true)}};
    constexpr std::array<std::uint16_t, 2U> kLine2{{ZWord(4U, 23U, 10U), ZWord(6U, 9U, 30U, true)}};
    auto put = [&](std::uint16_t w, std::size_t& p) noexcept
    { s[p++] = static_cast<std::uint8_t>(w >> 8U), s[p++] = static_cast<std::uint8_t>(w & 0xFFU); };
    std::size_t p = 0x40U;
    s[p++] = 0xB2U;
    for (const std::uint16_t w : kLine1)
    {
        put(w, p);
    }
    s[p++] = 0xBBU, s[p++] = 0xB2U;
    for (const std::uint16_t w : kLine2)
    {
        put(w, p);
    }
    s[p++] = 0xBAU;
    return s;
}

constexpr auto kZMachineDemoStory = MakeZMachineDemoStory();

[[nodiscard]] EmulatorCoreKind ActiveCore(const DesktopShell& shell) noexcept
{
    return static_cast<EmulatorCoreKind>(shell.ActiveEmulatorCore() % kCoreCount);
}

void DrawCoreFrame(Rgb565Canvas& canvas, EmulatorCoreKind core, std::string_view meta,
                   std::string_view rightHint, const ThemePalette& t) noexcept
{
    canvas.FillRect({0, 44, 320U, 13U}, t.m_chromeBackground);
    canvas.DrawHLine(0, 56, 320, t.m_accentLink);
    DrawClippedText(canvas, {6, 47, 92U, 9U}, kCoreNames[static_cast<std::size_t>(core)],
                    t.m_readyOk);
    DrawClippedText(canvas, {98, 47, 216U, 9U}, meta, t.m_textMuted);
    DrawSoftKeys(canvas, "Back:Home", "Tab:Core", rightHint, t);
}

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

void RenderChip8(const DesktopShell& shell, Rgb565Canvas& canvas) noexcept
{
    const auto* vm = shell.ActiveStateAs<emulators::Chip8Vm>();
    const ThemePalette& t = shell.Theme();
    std::array<char, 40U> meta{};
    foundation::BufferWriter mw{meta};
    if (vm != nullptr)
    {
        canvas.FillRect({30, 58, 260U, 132U}, ColorRgb565::from_raw(0x0000U));
        canvas.StrokeRect({30, 58, 260U, 132U}, t.m_accentLink);
        for (std::uint8_t y = 0U; y < emulators::Chip8Vm::kDisplayHeight; ++y)
        {
            for (std::uint8_t x = 0U; x < emulators::Chip8Vm::kDisplayWidth; ++x)
            {
                if (vm->GetPixel(x, y))
                {
                    canvas.FillRect(MakeRect(32 + x * 4, 60 + y * 4, 4, 4), t.m_readyOk);
                }
            }
        }
        mw.write("PC:")
            .write_hex(vm->ProgramCounter(), 3U)
            .write(" CYC:")
            .write_u64(vm->CycleCount());
    }
    DrawCoreFrame(canvas, EmulatorCoreKind::Chip8, mw.view(), "Enter:Reset", t);
}

void RenderFbCore(const DesktopShell& shell, Rgb565Canvas& canvas, EmulatorCoreKind core) noexcept
{
    const ThemePalette& t = shell.Theme();
    std::array<char, 40U> meta{};
    foundation::BufferWriter mw{meta};
    std::span<std::uint16_t> fb{canvas.MutableRowPixels(0U).data(),
                                DesktopShell::kFramebufferPixels};
    if (core == EmulatorCoreKind::GameBoy)
    {
        if (const auto* vm = shell.ActiveStateAs<emulators::GameBoyVm>(); vm != nullptr)
        {
            (void)vm->RenderRgb565(fb);
            mw.write("PC:")
                .write_hex(vm->RegPc(), 4U)
                .write(" SCX:")
                .write_u64(vm->ReadByte(0xFF43U));
        }
    }
    else if (const auto* vm = shell.ActiveStateAs<emulators::NesVm>(); vm != nullptr)
    {
        (void)vm->RenderRgb565(fb);
        mw.write("PC:").write_hex(vm->RegPc(), 4U).write(" STP:").write_u64(vm->StepCount());
    }
    DrawCoreFrame(canvas, core, mw.view(), "Enter:Reset", t);
}

void RenderZMachine(const DesktopShell& shell, Rgb565Canvas& canvas) noexcept
{
    const auto* vm = shell.ActiveStateAs<emulators::ZMachineVm>();
    const ThemePalette& t = shell.Theme();
    std::array<char, 40U> meta{};
    foundation::BufferWriter mw{meta};
    canvas.FillRect({8, 62, 304U, 144U}, t.m_chromeBackground);
    canvas.StrokeRect({8, 62, 304U, 144U}, t.m_accentLink);
    if (vm != nullptr)
    {
        std::array<char, 256U> text{};
        std::string_view rem{text.data(), vm->CopyTranscript(text)};
        for (std::int32_t y = 72; !rem.empty() && y < 194; y += 14)
        {
            const std::size_t nl = rem.find('\n');
            const std::size_t take =
                std::min<std::size_t>(nl == std::string_view::npos ? rem.size() : nl, 48U);
            DrawClippedText(canvas, MakeRect(16, y, 288, 12), rem.substr(0U, take), t.m_readyOk);
            rem = (nl == std::string_view::npos) ? std::string_view{} : rem.substr(nl + 1U);
        }
        mw.write(vm->HasQuit() ? "DONE" : "RUN")
            .write(" STP:")
            .write_u64(vm->StepCount())
            .write(" CHR:")
            .write_u64(vm->TotalCharsOutput());
    }
    DrawCoreFrame(canvas, EmulatorCoreKind::ZMachine, mw.view(), "Enter:Replay", t);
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

void RenderEmulatorView(const DesktopShell& shell, Rgb565Canvas& canvas) noexcept
{
    const EmulatorCoreKind core = ActiveCore(shell);
    core == EmulatorCoreKind::Chip8
        ? RenderChip8(shell, canvas)
        : (core == EmulatorCoreKind::ZMachine ? RenderZMachine(shell, canvas)
                                              : RenderFbCore(shell, canvas, core));
}

} // namespace gbx::apps::desktop_shell::views
