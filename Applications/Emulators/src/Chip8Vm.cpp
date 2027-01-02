/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   Chip8Vm.cpp
 *
 * Implements CHIP-8 opcode decoding, ALU/BCD ops, XOR sprite drawing with
 * VF collision detection, and CRC-sealed checkpoint save/restore.
 */

#include "gbx/Applications/Emulators/Chip8Vm.hpp"

#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"

namespace gbx::apps::emulators
{
namespace
{
constexpr std::array<EmulatorCoreDescriptor, 3U> kSupportedCores{{
    {EmulatorCoreId::Chip8, "CHIP-8", ".ch8", 64U, 32U, 65536U, 3584U, true},
    {EmulatorCoreId::GameBoy, "Game Boy", ".gb", 160U, 144U, 1048576U, 1048576U, false},
    {EmulatorCoreId::Nes, "NES", ".nes", 256U, 240U, 1572864U, 524288U, false},
}};
} // namespace

std::span<const EmulatorCoreDescriptor> Chip8Vm::GetSupportedCores() noexcept
{
    return kSupportedCores;
}

foundation::Status Chip8Vm::ExecuteOpcode(std::uint16_t op) noexcept
{
    const auto nnn = static_cast<std::uint16_t>(op & 0x0FFFU);
    const auto nn = static_cast<std::uint8_t>(op & 0x00FFU);
    const auto n = static_cast<std::uint8_t>(op & 0x000FU);
    const auto x = static_cast<std::uint8_t>((op >> 8U) & 0x0FU);
    const auto y = static_cast<std::uint8_t>((op >> 4U) & 0x0FU);
    const auto skipIf = [this](bool cond) noexcept
    {
        m_pc = static_cast<std::uint16_t>(m_pc + (cond ? 2U : 0U));
        return foundation::Status::ok();
    };
    switch ((op >> 12U) & 0x0FU)
    {
    case 0x0U:
        if (op == 0x00E0U)
        {
            m_display.fill(0U);
            return foundation::Status::ok();
        }
        if (op == 0x00EEU && m_sp > 0U)
        {
            m_pc = m_stack[--m_sp];
            return foundation::Status::ok();
        }
        return op == 0x00EEU ? foundation::StatusCode::InvalidState
                             : foundation::StatusCode::NotSupported;
    case 0x1U:
        m_pc = nnn;
        return foundation::Status::ok();
    case 0x2U:
        if (m_sp >= kStackDepth)
        {
            return foundation::StatusCode::OutOfRange;
        }
        m_stack[m_sp++] = m_pc;
        m_pc = nnn;
        return foundation::Status::ok();
    case 0x3U:
    case 0x4U:
        return skipIf((m_registers[x] == nn) == ((op >> 12U) == 0x3U));
    case 0x5U:
    case 0x9U:
        return n == 0U ? skipIf((m_registers[x] == m_registers[y]) == ((op >> 12U) == 0x5U))
                       : foundation::StatusCode::NotSupported;
    case 0x6U:
        m_registers[x] = nn;
        return foundation::Status::ok();
    case 0x7U:
        m_registers[x] = static_cast<std::uint8_t>(m_registers[x] + nn);
        return foundation::Status::ok();
    case 0x8U:
        return ExecuteAlu(x, y, n);
    case 0xAU:
        m_indexReg = nnn;
        return foundation::Status::ok();
    case 0xBU:
        m_pc = static_cast<std::uint16_t>((nnn + m_registers[0U]) & 0x0FFFU);
        return foundation::Status::ok();
    case 0xCU:
        m_registers[x] = static_cast<std::uint8_t>(NextRandomByte() & nn);
        return foundation::Status::ok();
    case 0xDU:
        return ExecuteDraw(x, y, n);
    case 0xEU:
        return (nn == 0x9EU || nn == 0xA1U)
                   ? skipIf((m_registers[x] < kKeyCount && m_keys[m_registers[x]] != 0U) ==
                            (nn == 0x9EU))
                   : foundation::StatusCode::NotSupported;
    case 0xFU:
        return ExecuteMisc(x, nn);
    default:
        return foundation::StatusCode::NotSupported;
    }
}

foundation::Status Chip8Vm::ExecuteAlu(std::uint8_t x, std::uint8_t y, std::uint8_t op) noexcept
{
    const std::uint8_t vx = m_registers[x];
    const std::uint8_t vy = m_registers[y];
    const auto sum = static_cast<std::uint16_t>(vx + vy);
    switch (op)
    {
    case 0x0U:
        m_registers[x] = vy;
        return foundation::Status::ok();
    case 0x1U:
        m_registers[x] = static_cast<std::uint8_t>(vx | vy);
        return foundation::Status::ok();
    case 0x2U:
        m_registers[x] = static_cast<std::uint8_t>(vx & vy);
        return foundation::Status::ok();
    case 0x3U:
        m_registers[x] = static_cast<std::uint8_t>(vx ^ vy);
        return foundation::Status::ok();
    case 0x4U:
        m_registers[x] = static_cast<std::uint8_t>(sum);
        m_registers[0xFU] = sum > 0xFFU ? 1U : 0U;
        return foundation::Status::ok();
    case 0x5U:
        m_registers[x] = static_cast<std::uint8_t>(vx - vy);
        m_registers[0xFU] = vx >= vy ? 1U : 0U;
        return foundation::Status::ok();
    case 0x6U:
        m_registers[x] = static_cast<std::uint8_t>(vx >> 1U);
        m_registers[0xFU] = vx & 1U;
        return foundation::Status::ok();
    case 0x7U:
        m_registers[x] = static_cast<std::uint8_t>(vy - vx);
        m_registers[0xFU] = vy >= vx ? 1U : 0U;
        return foundation::Status::ok();
    case 0xEU:
        m_registers[x] = static_cast<std::uint8_t>(vx << 1U);
        m_registers[0xFU] = static_cast<std::uint8_t>(vx >> 7U);
        return foundation::Status::ok();
    default:
        return foundation::StatusCode::NotSupported;
    }
}

foundation::Status Chip8Vm::ExecuteDraw(std::uint8_t x, std::uint8_t y, std::uint8_t h) noexcept
{
    if (static_cast<std::size_t>(m_indexReg) + h > kMemoryBytes)
    {
        return foundation::StatusCode::OutOfRange;
    }
    const auto sx = static_cast<std::uint8_t>(m_registers[x] % kDisplayWidth);
    const auto sy = static_cast<std::uint8_t>(m_registers[y] % kDisplayHeight);
    bool hit = false;
    for (std::uint8_t row = 0U; row < h; ++row)
    {
        const std::uint8_t spr = m_memory[m_indexReg + row];
        for (std::uint8_t bit = 0U; bit < 8U; ++bit)
        {
            if ((spr & static_cast<std::uint8_t>(0x80U >> bit)) == 0U)
            {
                continue;
            }
            const std::size_t b =
                static_cast<std::size_t>((sy + row) % kDisplayHeight) * kDisplayWidth +
                ((sx + bit) % kDisplayWidth);
            const auto mask = static_cast<std::uint8_t>(0x80U >> (b % 8U));
            // XOR sprite pixels and latch VF=1 if any previously lit pixel is erased.
            hit = hit || ((m_display[b / 8U] & mask) != 0U);
            m_display[b / 8U] ^= mask;
        }
    }
    m_registers[0xFU] = hit ? 1U : 0U;
    return foundation::Status::ok();
}

foundation::Status Chip8Vm::ExecuteMisc(std::uint8_t x, std::uint8_t sub) noexcept
{
    switch (sub)
    {
    case 0x07U:
        m_registers[x] = m_delayTimer;
        return foundation::Status::ok();
    case 0x0AU:
        m_waitingForKey = true;
        m_keyTargetReg = x;
        return foundation::Status::ok();
    case 0x15U:
        m_delayTimer = m_registers[x];
        return foundation::Status::ok();
    case 0x18U:
        m_soundTimer = m_registers[x];
        return foundation::Status::ok();
    case 0x1EU:
        m_indexReg = static_cast<std::uint16_t>((m_indexReg + m_registers[x]) & 0x0FFFU);
        return foundation::Status::ok();
    case 0x29U:
        m_indexReg = static_cast<std::uint16_t>(kFontBaseAddress + (m_registers[x] & 0x0FU) * 5U);
        return foundation::Status::ok();
    case 0x33U:
        if (static_cast<std::size_t>(m_indexReg) + 3U > kMemoryBytes)
        {
            return foundation::StatusCode::OutOfRange;
        }
        m_memory[m_indexReg] = static_cast<std::uint8_t>(m_registers[x] / 100U);
        m_memory[m_indexReg + 1U] = static_cast<std::uint8_t>((m_registers[x] / 10U) % 10U);
        m_memory[m_indexReg + 2U] = static_cast<std::uint8_t>(m_registers[x] % 10U);
        return foundation::Status::ok();
    case 0x55U:
    case 0x65U:
        if (static_cast<std::size_t>(m_indexReg) + x + 1U > kMemoryBytes)
        {
            return foundation::StatusCode::OutOfRange;
        }
        for (std::uint8_t i = 0U; i <= x; ++i)
        {
            (sub == 0x55U ? m_memory[m_indexReg + i] : m_registers[i]) =
                (sub == 0x55U ? m_registers[i] : m_memory[m_indexReg + i]);
        }
        return foundation::Status::ok();
    default:
        return foundation::StatusCode::NotSupported;
    }
}

foundation::Expected<std::size_t>
Chip8Vm::SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept
{
    std::array<std::uint8_t, kMaxCheckpointPayloadBytes> payload{};
    foundation::BinaryWriter w{payload};
    const std::array<std::uint8_t, 6U> f{{m_sp, m_delayTimer, m_soundTimer, m_keyTargetReg,
                                          static_cast<std::uint8_t>(m_waitingForKey ? 1U : 0U),
                                          static_cast<std::uint8_t>(m_romLoaded ? 1U : 0U)}};
    const std::array<std::uint16_t, 2U> u16{{m_indexReg, m_pc}};
    const std::array<std::uint32_t, 3U> u32{{m_rngState, m_cycleCount, m_audioPhase}};
    const bool ok =
        w.WriteBytes({reinterpret_cast<const std::uint8_t*>(u16.data()), sizeof(u16)}).is_ok() &&
        w.WriteBytes(f).is_ok() &&
        w.WriteBytes({reinterpret_cast<const std::uint8_t*>(u32.data()), sizeof(u32)}).is_ok() &&
        w.WriteBytes(m_registers).is_ok() &&
        w.WriteBytes({reinterpret_cast<const std::uint8_t*>(m_stack.data()), sizeof(m_stack)})
            .is_ok() &&
        w.WriteBytes(m_keys).is_ok() && w.WriteBytes(m_display).is_ok() &&
        w.WriteBytes(m_memory).is_ok();
    return ok ? foundation::CheckpointEnvelope::Seal(kCheckpointMagic, kCheckpointSchemaVersion,
                                                     w.WrittenSpan(), destination)
              : foundation::unexpected(w.GetStatus());
}

foundation::Status Chip8Vm::RestoreCheckpoint(std::span<const std::uint8_t> envelope) noexcept
{
    const auto pl = foundation::CheckpointEnvelope::Verify(kCheckpointMagic,
                                                           kCheckpointSchemaVersion, envelope);
    if (!pl.has_value())
    {
        return pl.error();
    }
    foundation::BinaryReader r{pl.value()};
    std::array<std::uint16_t, 2U> u16{};
    std::array<std::uint8_t, 6U> f{};
    std::array<std::uint32_t, 3U> u32{};
    std::array<std::uint8_t, kRegisterCount> regs{};
    std::array<std::uint16_t, kStackDepth> stk{};
    std::array<std::uint8_t, kKeyCount> keys{};
    std::array<std::uint8_t, kDisplayBytes> disp{};
    const bool ok =
        r.ReadBytes({reinterpret_cast<std::uint8_t*>(u16.data()), sizeof(u16)}).is_ok() &&
        r.ReadBytes(f).is_ok() &&
        r.ReadBytes({reinterpret_cast<std::uint8_t*>(u32.data()), sizeof(u32)}).is_ok() &&
        r.ReadBytes(regs).is_ok() &&
        r.ReadBytes({reinterpret_cast<std::uint8_t*>(stk.data()), sizeof(stk)}).is_ok() &&
        r.ReadBytes(keys).is_ok() && r.ReadBytes(disp).is_ok() &&
        r.RemainingBytes() == kMemoryBytes;
    if (!ok || u16[0U] > kMemoryBytes || u16[1U] >= kMemoryBytes - 1U || f[0U] > kStackDepth ||
        f[3U] >= kRegisterCount)
    {
        return foundation::StatusCode::CheckpointCorrupt;
    }
    // Reject checkpoints containing out-of-range return addresses before copying RAM.
    for (const std::uint16_t addr : stk)
    {
        if (addr >= kMemoryBytes)
        {
            return foundation::StatusCode::CheckpointCorrupt;
        }
    }
    if (!r.ReadBytes(m_memory).is_ok())
    {
        return foundation::StatusCode::CheckpointCorrupt;
    }
    m_indexReg = u16[0U];
    m_pc = u16[1U];
    m_sp = f[0U];
    m_delayTimer = f[1U];
    m_soundTimer = f[2U];
    m_keyTargetReg = f[3U];
    m_waitingForKey = (f[4U] != 0U);
    m_romLoaded = (f[5U] != 0U);
    m_rngState = u32[0U];
    m_cycleCount = u32[1U];
    m_audioPhase = u32[2U];
    m_registers = regs;
    m_stack = stk;
    m_keys = keys;
    m_display = disp;
    return foundation::Status::ok();
}

} // namespace gbx::apps::emulators
