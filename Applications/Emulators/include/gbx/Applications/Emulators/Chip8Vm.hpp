/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   Chip8Vm.hpp
 *
 * Declares the deterministic CHIP-8 virtual machine core with static 4 KB RAM,
 * fontset, 64x32 monochrome framebuffer, sprite collision detection, timers,
 * and CRC-32 checkpoint persistence.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Applications/Emulators/EmulatorLiveRuntime.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::emulators
{

/// Identifier for an emulator core exposed in the launcher catalog.
enum class EmulatorCoreId : std::uint8_t
{
    Chip8 = 0U,
    GameBoy = 1U,
    Nes = 2U,
};

/// Static capability descriptor for one emulator core.
struct EmulatorCoreDescriptor
{
    EmulatorCoreId id{EmulatorCoreId::Chip8}; ///< Unique core identifier.
    std::string_view name{};                  ///< Human-readable display name.
    std::string_view extension{};             ///< Expected ROM filename extension.
    std::uint16_t screenWidth{0U};            ///< Native framebuffer width (pixels).
    std::uint16_t screenHeight{0U};           ///< Native framebuffer height (pixels).
    std::uint32_t psramBudgetBytes{0U};       ///< Recommended PSRAM quota.
    std::uint32_t maxRomBytes{0U};            ///< Maximum supported ROM payload size.
    bool implemented{false};                  ///< True when the core is runnable.
};

/// Full deterministic CHIP-8 virtual machine core with static storage,
/// bounds-checked ROM loading, sprite collision, timers, and CRC-32 checkpointing.
class Chip8Vm
{
public:
    static constexpr std::uint32_t kCheckpointMagic = 0x43485038U;
    static constexpr std::uint32_t kCheckpointSchemaVersion = 1U;
    static constexpr std::size_t kMemoryBytes = 4096U;
    static constexpr std::uint16_t kFontBaseAddress = 0x0050U;
    static constexpr std::uint16_t kProgramBaseAddress = 0x0200U;
    static constexpr std::size_t kMaxRomBytes = kMemoryBytes - kProgramBaseAddress;
    static constexpr std::size_t kRegisterCount = 16U;
    static constexpr std::size_t kStackDepth = 16U;
    static constexpr std::size_t kKeyCount = 16U;
    static constexpr std::uint16_t kDisplayWidth = 64U;
    static constexpr std::uint16_t kDisplayHeight = 32U;
    static constexpr std::size_t kDisplayBytes =
        (static_cast<std::size_t>(kDisplayWidth) * static_cast<std::size_t>(kDisplayHeight)) / 8U;
    static constexpr std::size_t kMaxCheckpointPayloadBytes = 4608U;

    Chip8Vm() noexcept { Reset(); }

    /// Returns metadata descriptors for all registered emulator cores.
    [[nodiscard]] static std::span<const EmulatorCoreDescriptor> GetSupportedCores() noexcept;

    /// Clears RAM/display/registers, reloads the built-in hex fontset, and seeds the PRNG.
    void Reset(std::uint32_t seed = 0xC8C80001U) noexcept
    {
        static constexpr std::array<std::uint8_t, 80U> kFontset{{
            0xF0U, 0x90U, 0x90U, 0x90U, 0xF0U, 0x20U, 0x60U, 0x20U, 0x20U, 0x70U, 0xF0U, 0x10U,
            0xF0U, 0x80U, 0xF0U, 0xF0U, 0x10U, 0xF0U, 0x10U, 0xF0U, 0x90U, 0x90U, 0xF0U, 0x10U,
            0x10U, 0xF0U, 0x80U, 0xF0U, 0x10U, 0xF0U, 0xF0U, 0x80U, 0xF0U, 0x90U, 0xF0U, 0xF0U,
            0x10U, 0x20U, 0x40U, 0x40U, 0xF0U, 0x90U, 0xF0U, 0x90U, 0xF0U, 0xF0U, 0x90U, 0xF0U,
            0x10U, 0xF0U, 0xF0U, 0x90U, 0xF0U, 0x90U, 0x90U, 0xE0U, 0x90U, 0xE0U, 0x90U, 0xE0U,
            0xF0U, 0x80U, 0x80U, 0x80U, 0xF0U, 0xE0U, 0x90U, 0x90U, 0x90U, 0xE0U, 0xF0U, 0x80U,
            0xF0U, 0x80U, 0xF0U, 0xF0U, 0x80U, 0xF0U, 0x80U, 0x80U,
        }};
        m_memory.fill(0U);
        m_registers.fill(0U);
        m_stack.fill(0U);
        m_keys.fill(0U);
        m_display.fill(0U);
        m_indexReg = 0U;
        m_pc = kProgramBaseAddress;
        m_sp = m_delayTimer = m_soundTimer = m_keyTargetReg = 0U;
        m_waitingForKey = m_romLoaded = false;
        m_rngState = (seed == 0U) ? 0xC8C80001U : seed;
        m_cycleCount = 0U;
        m_audioPhase = 0U;
        for (std::size_t i = 0U; i < kFontset.size(); ++i)
        {
            m_memory[kFontBaseAddress + i] = kFontset[i];
        }
    }
    /// Resets VM state and loads a ROM at kProgramBaseAddress (0x200).
    [[nodiscard]] foundation::Status LoadRom(std::span<const std::uint8_t> romBytes) noexcept
    {
        if (romBytes.empty() || romBytes.size() > kMaxRomBytes)
        {
            return foundation::StatusCode::OutOfRange;
        }
        Reset(m_rngState);
        for (std::size_t i = 0U; i < romBytes.size(); ++i)
        {
            m_memory[kProgramBaseAddress + i] = romBytes[i];
        }
        m_romLoaded = true;
        return foundation::Status::ok();
    }
    /// Updates a hex keypad key state and wakes FX0A if waiting for a keypress.
    void SetKeyState(std::uint8_t keyIndex, bool pressed) noexcept
    {
        if (keyIndex >= kKeyCount)
        {
            return;
        }
        m_keys[keyIndex] = pressed ? 1U : 0U;
        if (pressed && m_waitingForKey)
        {
            m_registers[m_keyTargetReg] = keyIndex;
            m_waitingForKey = false;
        }
    }
    /// Fetches and executes a single 16-bit CHIP-8 opcode.
    [[nodiscard]] foundation::Status StepCycle() noexcept
    {
        if (!m_romLoaded || m_pc >= (kMemoryBytes - 1U))
        {
            return !m_romLoaded ? foundation::StatusCode::InvalidState
                                : foundation::StatusCode::OutOfRange;
        }
        if (m_waitingForKey)
        {
            return foundation::Status::ok();
        }
        const auto op =
            static_cast<std::uint16_t>((static_cast<std::uint16_t>(m_memory[m_pc]) << 8U) |
                                       static_cast<std::uint16_t>(m_memory[m_pc + 1U]));
        m_pc = static_cast<std::uint16_t>(m_pc + 2U);
        ++m_cycleCount;
        return ExecuteOpcode(op);
    }
    /// Executes up to @p count consecutive CPU cycles, stopping on first error.
    [[nodiscard]] foundation::Status RunCycles(std::uint32_t count) noexcept
    {
        for (std::uint32_t i = 0U; i < count; ++i)
        {
            if (const foundation::Status st = StepCycle(); !st.is_ok())
            {
                return st;
            }
        }
        return foundation::Status::ok();
    }
    void AttachAudioSink(IEmulatorAudioSink* sink) noexcept { m_audioSink = sink; }

    /// Decrements delay and sound timers by one 60 Hz tick, emitting 440 Hz PCM when active.
    void TickTimers(std::uint32_t sampleRateHz = 16000U) noexcept
    {
        if (m_soundTimer > 0U && m_audioSink != nullptr && sampleRateHz > 0U)
        {
            const std::uint32_t half = sampleRateHz / 880U;
            const std::uint32_t safeHalf = (half > 0U) ? half : 1U;
            std::array<std::int16_t, 256U> pcm{};
            for (auto& s : pcm)
            {
                s = (((m_audioPhase / safeHalf) & 1U) == 0U) ? static_cast<std::int16_t>(6000)
                                                             : static_cast<std::int16_t>(-6000);
                ++m_audioPhase;
            }
            static_cast<void>(m_audioSink->SubmitPcmSamples(pcm, sampleRateHz));
        }
        m_delayTimer = (m_delayTimer > 0U) ? static_cast<std::uint8_t>(m_delayTimer - 1U) : 0U;
        m_soundTimer = (m_soundTimer > 0U) ? static_cast<std::uint8_t>(m_soundTimer - 1U) : 0U;
    }

    /// Serializes full VM state, display buffer, and 4 KB RAM into a CRC-sealed envelope.
    [[nodiscard]] foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept;
    /// Validates bounds and restores full VM state from a CRC-sealed envelope.
    [[nodiscard]] foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelope) noexcept;

    /// Returns true if the monochrome pixel at (@p x, @p y) is lit.
    [[nodiscard]] bool GetPixel(std::uint8_t x, std::uint8_t y) const noexcept
    {
        if (x >= kDisplayWidth || y >= kDisplayHeight)
        {
            return false;
        }
        const std::size_t bit = static_cast<std::size_t>(y) * kDisplayWidth + x;
        return (m_display[bit / 8U] & static_cast<std::uint8_t>(0x80U >> (bit % 8U))) != 0U;
    }
    [[nodiscard]] std::span<const std::uint8_t> Framebuffer() const noexcept { return m_display; }
    [[nodiscard]] std::uint16_t ProgramCounter() const noexcept { return m_pc; }
    [[nodiscard]] std::uint16_t IndexRegister() const noexcept { return m_indexReg; }
    [[nodiscard]] std::uint8_t StackPointer() const noexcept { return m_sp; }
    [[nodiscard]] std::uint8_t RegisterV(std::size_t index) const noexcept
    {
        return (index < kRegisterCount) ? m_registers[index] : 0U;
    }
    [[nodiscard]] std::uint8_t MemoryByte(std::uint16_t address) const noexcept
    {
        return (address < kMemoryBytes) ? m_memory[address] : 0U;
    }
    [[nodiscard]] std::uint8_t DelayTimer() const noexcept { return m_delayTimer; }
    [[nodiscard]] std::uint8_t SoundTimer() const noexcept { return m_soundTimer; }
    [[nodiscard]] bool IsBeeping() const noexcept { return m_soundTimer > 0U; }
    [[nodiscard]] bool IsRomLoaded() const noexcept { return m_romLoaded; }
    [[nodiscard]] bool IsWaitingForKey() const noexcept { return m_waitingForKey; }
    [[nodiscard]] std::uint32_t CycleCount() const noexcept { return m_cycleCount; }

private:
    [[nodiscard]] foundation::Status ExecuteOpcode(std::uint16_t opcode) noexcept;
    [[nodiscard]] foundation::Status ExecuteAlu(std::uint8_t x, std::uint8_t y,
                                                std::uint8_t op) noexcept;
    [[nodiscard]] foundation::Status ExecuteDraw(std::uint8_t x, std::uint8_t y,
                                                 std::uint8_t height) noexcept;
    [[nodiscard]] foundation::Status ExecuteMisc(std::uint8_t x, std::uint8_t subcode) noexcept;
    [[nodiscard]] std::uint8_t NextRandomByte() noexcept
    {
        std::uint32_t x = m_rngState;
        x ^= x << 13U;
        x ^= x >> 17U;
        x ^= x << 5U;
        m_rngState = x;
        return static_cast<std::uint8_t>(x & 0xFFU);
    }

    std::array<std::uint8_t, kMemoryBytes> m_memory{};
    std::array<std::uint8_t, kRegisterCount> m_registers{};
    std::array<std::uint16_t, kStackDepth> m_stack{};
    std::array<std::uint8_t, kKeyCount> m_keys{};
    std::array<std::uint8_t, kDisplayBytes> m_display{};
    std::uint16_t m_indexReg{0U};
    std::uint16_t m_pc{kProgramBaseAddress};
    std::uint8_t m_sp{0U};
    std::uint8_t m_delayTimer{0U};
    std::uint8_t m_soundTimer{0U};
    std::uint8_t m_keyTargetReg{0U};
    bool m_waitingForKey{false};
    bool m_romLoaded{false};
    std::uint32_t m_rngState{0xC8C80001U};
    std::uint32_t m_cycleCount{0U};
    std::uint32_t m_audioPhase{0U};
    IEmulatorAudioSink* m_audioSink{nullptr};
};

} // namespace gbx::apps::emulators
