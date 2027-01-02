/*
 * Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
 * Layer: Layer 4 — World1 Applications | Module: GbxApplications (DesktopShell)
 * File: DesktopShellEmulatorSave.cpp
 */
#include "DesktopShellEmulatorSession.hpp"
#include "gbx/Applications/Emulators/Chip8Vm.hpp"
#include "gbx/Applications/Emulators/GameBoyVm.hpp"
#include "gbx/Applications/Emulators/ZMachineVm.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{
using namespace emulators;
using namespace foundation;
using Bytes = std::span<std::uint8_t>;
using Data = std::span<const std::uint8_t>;
constexpr std::uint32_t kSlotMagic = 0x534C4F54U;
constexpr std::uint32_t kVersion = 1U;

Expected<std::size_t> SaveVm(const DesktopShell& sh, Bytes out) noexcept
{
    switch (sh.ActiveEmulatorCore())
    {
    case 0:
        return sh.ActiveStateAs<Chip8Vm>()->SaveCheckpoint(out);
    case 1:
        return sh.ActiveStateAs<GameBoyVm>()->SaveCheckpoint(out);
    case 2:
        return sh.ActiveStateAs<NesVm>()->SaveCheckpoint(out);
    default:
        return sh.ActiveStateAs<ZMachineVm>()->SaveCheckpoint(out);
    }
}

Status RestoreVm(DesktopShell& sh, Data in) noexcept
{
    switch (sh.ActiveEmulatorCore())
    {
    case 0:
        return sh.ActiveStateAs<Chip8Vm>()->RestoreCheckpoint(in);
    case 1:
        return sh.ActiveStateAs<GameBoyVm>()->RestoreCheckpoint(in);
    case 2:
        return sh.ActiveStateAs<NesVm>()->RestoreCheckpoint(in);
    default:
        return sh.ActiveStateAs<ZMachineVm>()->RestoreCheckpoint(in);
    }
}

// The outer envelope binds the VM checkpoint, mapper and RAM to the complete
// image CRC. Immutable ROM banks stay in the mount and never enter a slot.
bool SaveSlot(DesktopShell& sh, EmulatorLiveLibrary& lib) noexcept
{
    auto& state = lib.Session();
    const auto half = state.scratch.size() / 2;
    auto data = state.scratch.first(half);
    BinaryWriter writer{data};
    const auto core = sh.ActiveEmulatorCore();
    if (!writer.WriteU32(state.crc) || !writer.WriteU8(core))
    {
        return false;
    }
    if (core == 1 && !writer.WriteBytes(state.gb.Capture()))
    {
        return false;
    }
    if (core == 2 && !writer.WriteBytes(sh.ActiveStateAs<NesSession>()->cart.Capture()))
    {
        return false;
    }
    if (!writer.WriteBytes(state.ram))
    {
        return false;
    }
    const auto size = SaveVm(sh, data.subspan(writer.BytesWritten()));
    if (!size)
    {
        return false;
    }
    const auto out = state.scratch.subspan(half);
    const auto sealed = CheckpointEnvelope::Seal(kSlotMagic, kVersion,
                                                 data.first(writer.BytesWritten() + *size), out);
    return sealed && lib.WriteState(out.first(*sealed)) && FlushBattery(lib);
}

bool LoadSlot(DesktopShell& sh, EmulatorLiveLibrary& lib) noexcept
{
    auto& state = lib.Session();
    const auto n = lib.ReadState(state.scratch);
    if (!n || *n > state.scratch.size())
    {
        return false;
    }
    const auto data = CheckpointEnvelope::Verify(kSlotMagic, kVersion, state.scratch.first(*n));
    if (!data)
    {
        return false;
    }
    BinaryReader reader{*data};
    const auto crc = reader.ReadU32();
    const auto core = reader.ReadU8();
    if (!crc || *crc != state.crc || !core || *core != sh.ActiveEmulatorCore())
    {
        return false;
    }
    GameBoyMbcCartridge::Registers gb{};
    NesBankedCartridge::Registers nes{};
    if (*core == 1 && !reader.ReadBytes(gb))
    {
        return false;
    }
    if (*core == 2 && (!reader.ReadBytes(nes) || nes[5] >= 5U))
    {
        return false;
    }
    const auto tail = data->last(reader.RemainingBytes());
    if (tail.size() < state.ram.size() || !RestoreVm(sh, tail.subspan(state.ram.size())))
    {
        return false;
    }
    // Commit only after the nested VM envelope and all lengths have been checked.
    if (*core == 1)
    {
        state.gb.Restore(gb);
    }
    if (*core == 2)
    {
        sh.ActiveStateAs<NesSession>()->cart.Restore(nes);
    }
    std::copy_n(tail.begin(), state.ram.size(), state.ram.begin());
    state.inputPending = true;
    BindEmulatorAudio(sh, lib);
    return true;
}
} // namespace

bool TransferState(DesktopShell& sh, EmulatorLiveLibrary& lib, bool save) noexcept
{
    if (!lib.Session().active)
    {
        return false;
    }
    return save ? SaveSlot(sh, lib) : LoadSlot(sh, lib);
}
} // namespace gbx::apps::desktop_shell::views
