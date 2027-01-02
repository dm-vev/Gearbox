/*
 * Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
 * Layer: Layer 4 — World1 Applications | Module: GbxApplications (DesktopShell)
 * File: DesktopShellEmulatorSession.cpp
 */
#include "DesktopShellEmulatorSession.hpp"
#include "gbx/Applications/Emulators/Chip8Vm.hpp"
#include "gbx/Applications/Emulators/GameBoyVm.hpp"
#include "gbx/Applications/Emulators/ZMachineVm.hpp"
#include "gbx/Foundation/Crc32.hpp"

namespace gbx::apps::desktop_shell::views
{
using namespace emulators;
namespace
{
using Bytes = std::span<std::uint8_t>;
using Image = std::span<const std::uint8_t>;
using System = EmulatorSystemKind;
struct ChipSession
{
    Chip8Vm vm{};
    std::array<std::uint8_t, 12288U> scratch{};
};
static_assert(std::is_standard_layout_v<ChipSession>);

bool MountGb(DesktopShell& sh, EmulatorSession& state, Image rom, Bytes ram) noexcept
{
    if (rom.size() < 0x150U)
    {
        return false;
    }
    const auto type = rom[0x147U];
    constexpr std::size_t kRamSizes[]{0, 2048, 8192, 32768};
    const auto size = rom[0x149U];
    if (size >= std::size(kRamSizes) ||
        (type > 3 && type != 8 && type != 9 && (type < 15 || type > 19)))
    {
        return false;
    }
    state.ram = ram.first(kRamSizes[size]);
    if (type == 3 || type == 9 || type == 16 || type == 19)
    {
        state.batteryBytes = state.ram.size();
    }
    if (!state.gb.Mount(rom, state.ram))
    {
        return false;
    }
    sh.SetActiveEmulatorCore(1);
    sh.EmplaceActiveState<GameBoyVm>()->AttachMbcCartridge(&state.gb);
    return true;
}

bool MountNes(DesktopShell& sh, EmulatorSession& state, Image rom, Bytes ram) noexcept
{
    if (rom.size() < 16 || rom[8] > 1U)
    {
        return false;
    }
    auto* nes = sh.EmplaceActiveState<NesSession>();
    const std::size_t prg = 8192U;
    state.ram = ram.first(prg + (rom[5] ? 0U : NesBankedCartridge::kChrRamBytes));
    state.batteryBytes = (rom[6] & 2U) ? prg : 0U;
    if (!nes->cart.MountInes(rom, state.ram.subspan(prg)) || nes->cart.MapperNumber() > 2U)
    {
        return false;
    }
    nes->cart.BindPrgRam(state.ram.first(prg));
    nes->vm.AttachBankedCartridge(&nes->cart);
    nes->vm.Reset();
    sh.SetActiveEmulatorCore(2);
    return true;
}

bool MountImage(DesktopShell& sh, EmulatorLiveLibrary& lib, std::size_t index) noexcept
{
    auto& state = lib.Session();
    const auto* entry = lib.RomAt(index);
    if (!entry)
    {
        return false;
    }
    if (entry->system == System::Chip8)
    {
        auto* chip = sh.EmplaceActiveState<ChipSession>();
        state.scratch = chip->scratch;
        const auto n = lib.LoadRomIntoArena(index, state.scratch.first(Chip8Vm::kMaxRomBytes));
        if (!n || !chip->vm.LoadRom(state.scratch.first(*n)))
        {
            return false;
        }
        state.crc = foundation::Crc32::Compute(state.scratch.first(*n));
        sh.SetActiveEmulatorCore(0);
        return true;
    }
    // The immutable image must outlive all mapper and paged story spans.
    const bool story = entry->system == System::InteractiveFiction;
    const bool nes = entry->system == System::Nes;
    // Reserve two disjoint spans for the VM payload and its sealed envelope.
    constexpr std::size_t slotBytes = 68U * 1024U;
    constexpr std::size_t ramBudget = 32U * 1024U;
    constexpr std::size_t gbCapacity = 2U * 1024U * 1024U - 4096U - ramBudget - 2U * slotBytes;
    const std::size_t capacity =
        story ? ZMachinePagedStory::kMaxStoryBytes
              : (nes ? NesBankedCartridge::kMaxPrgBytes + NesBankedCartridge::kMaxChrBytes + 528U
                     : gbCapacity);
    const std::size_t length = entry->sizeBytes ? entry->sizeBytes : capacity;
    if (length > capacity)
    {
        state.message = "ROM exceeds capacity";
        return false;
    }
    const std::size_t ramSize = story ? 0U : ramBudget;
    const auto bytes = length + ramSize + 2U * slotBytes;
    const auto workspace = lib.Storage().AcquireWorkspace(bytes);
    if (workspace.size() < bytes)
    {
        state.message = "Insufficient PSRAM";
        return false;
    }
    const auto n = lib.LoadRomIntoArena(index, workspace.first(length));
    if (!n)
    {
        return false;
    }
    const Image rom = workspace.first(*n);
    state.crc = foundation::Crc32::Compute(rom);
    const Bytes ram = workspace.subspan(length, ramSize);
    std::fill(ram.begin(), ram.end(), 0U);
    state.scratch = workspace.subspan(length + ramSize);
    if (nes)
    {
        return MountNes(sh, state, rom, ram);
    }
    if (!story)
    {
        return MountGb(sh, state, rom, ram);
    }
    if (!state.story.Mount(rom))
    {
        return false;
    }
    sh.SetActiveEmulatorCore(3);
    sh.EmplaceActiveState<ZMachineVm>()->AttachPagedStory(&state.story);
    return true;
}

bool ReadBattery(EmulatorLiveLibrary& lib) noexcept
{
    auto& state = lib.Session();
    if (!state.batteryBytes)
    {
        return true;
    }
    const auto n = lib.LoadSram(state.crc, state.scratch.first(state.batteryBytes + 1));
    if (n && *n == state.batteryBytes)
    {
        std::copy_n(state.scratch.begin(), *n, state.ram.begin());
    }
    else if (n || n.error().code() != foundation::StatusCode::NotFound)
    {
        return false;
    }
    state.savedRamCrc = foundation::Crc32::Compute(state.ram.first(state.batteryBytes));
    return true;
}
} // namespace

bool FlushBattery(EmulatorLiveLibrary& lib) noexcept
{
    auto& state = lib.Session();
    if (!state.active || !state.batteryBytes)
    {
        return true;
    }
    const auto data = state.ram.first(state.batteryBytes);
    const auto crc = foundation::Crc32::Compute(data);
    if (crc == state.savedRamCrc)
    {
        return true;
    }
    if (!lib.SaveSram(state.crc, data))
    {
        return false;
    }
    state.savedRamCrc = crc;
    return true;
}

void BindEmulatorAudio(DesktopShell& sh, EmulatorLiveLibrary& lib) noexcept
{
    auto& state = lib.Session();
    auto* sink = lib.Audio();
    const auto core = sh.ActiveEmulatorCore();
    const bool enable = sink && !state.muted && !state.paused && state.active && core != 3;
    if (state.output != enable && sink)
    {
        if (sink->SetEnabled(enable))
        {
            state.output = enable;
        }
        else
        {
            state.output = false;
            state.message = "Audio unavailable";
        }
    }
    if (!state.output)
    {
        sink = nullptr;
    }
    if (core == 0)
    {
        sh.ActiveStateAs<Chip8Vm>()->AttachAudioSink(sink);
    }
    if (core == 1)
    {
        sh.ActiveStateAs<GameBoyVm>()->AttachAudioSink(sink);
    }
    if (core == 2)
    {
        sh.ActiveStateAs<NesVm>()->AttachAudioSink(sink);
    }
}

bool MountLiveRom(DesktopShell& sh, EmulatorLiveLibrary& lib, std::size_t index) noexcept
{
    auto& state = lib.Session();
    state.message = {};
    const bool mounted = MountImage(sh, lib, index);
    if (!mounted || !ReadBattery(lib))
    {
        auto message = state.message;
        if (message.empty())
        {
            message = mounted ? "SRAM read failed" : "Cannot load ROM";
        }
        sh.DestroyActiveState();
        lib.Storage().ReleaseWorkspace();
        state = {};
        state.message = message;
        return false;
    }
    state.index = index;
    state.active = true;
    state.rtcMs = sh.LastTickMs();
    BindEmulatorAudio(sh, lib);
    return true;
}

void CloseLiveEmulator(DesktopShell& sh) noexcept
{
    auto* ctx = sh.LiveContext();
    if (sh.CurrentApp() != ActiveAppId::Emulators || !ctx || !ctx->emulators)
    {
        return;
    }
    auto& lib = *ctx->emulators;
    auto& state = lib.Session();
    if (!state.active)
    {
        return;
    }
    const bool saved = FlushBattery(lib);
    state.active = false;
    BindEmulatorAudio(sh, lib);
    sh.DestroyActiveState();
    lib.Storage().ReleaseWorkspace();
    const bool muted = state.muted;
    state = {};
    state.muted = muted;
    if (!saved)
    {
        state.message = "SRAM save failed";
    }
}
} // namespace gbx::apps::desktop_shell::views
