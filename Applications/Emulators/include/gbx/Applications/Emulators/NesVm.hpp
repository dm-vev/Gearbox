/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   NesVm.hpp
 *
 * Declares the deterministic MOS 6502 CPU, NROM 64 KB bus, iNES loader,
 * 256x240 tile renderer centered in 320x240 RGB565, and CRC-32 checkpoints.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Applications/Emulators/EmulatorLiveRuntime.hpp"
#include "gbx/Applications/Emulators/NesBankedCartridge.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::emulators
{

/// Standard NES controller button bit positions.
enum class NesButton : std::uint8_t
{
    A = 0U,
    B = 1U,
    Select = 2U,
    Start = 3U,
    Up = 4U,
    Down = 5U,
    Left = 6U,
    Right = 7U,
};

/// Minimal deterministic MOS 6502 CPU, NROM 64 KB bus, and 256x240 tile renderer.
/// Centers rendered frames inside 320x240 RGB565 and supports CRC-32 checkpoint save/restore.
class NesVm
{
public:
    static constexpr std::uint32_t kCheckpointMagic = 0x4E455356U, kCheckpointSchemaVersion = 2U;
    static constexpr std::size_t kRamBytes = 2048U, kPrgRomBytes = 32768U, kChrRomBytes = 8192U;
    static constexpr std::size_t kNametableBytes = 2048U, kPaletteBytes = 32U;
    static constexpr std::uint16_t kDisplayWidth = 256U, kDisplayHeight = 240U;
    static constexpr std::uint16_t kTargetWidth = 320U, kTargetHeight = 240U;
    static constexpr std::size_t kTargetPixels =
        static_cast<std::size_t>(kTargetWidth) * static_cast<std::size_t>(kTargetHeight);
    static constexpr std::uint8_t kFlagC = 0x01U, kFlagZ = 0x02U, kFlagI = 0x04U, kFlagD = 0x08U;
    static constexpr std::uint8_t kFlagB = 0x10U, kFlagU = 0x20U, kFlagV = 0x40U, kFlagN = 0x80U;

    NesVm() noexcept { Reset(); }

    void Reset() noexcept
    {
        m_ram.fill(0U), m_ppuCtrl = m_ppuReadBuf = m_joy1Shift = m_a = m_x = m_y = 0U;
        m_ppuAddr = 0U, m_ppuAddrHi = true, m_joy1Strobe = m_halted = false;
        m_apuPulse.fill(0U), m_apuPhase.fill(0U), m_apuStatus = 0U;
        m_sp = 0xFDU, m_p = kFlagI | kFlagU, m_steps = 0U;
        const auto vec = static_cast<std::uint16_t>(
            PeekByte(0xFFFCU) | (static_cast<std::uint16_t>(PeekByte(0xFFFDU)) << 8U));
        m_pc = (vec != 0U) ? vec : 0x8000U;
    }

    void AttachBankedCartridge(NesBankedCartridge* cart) noexcept
    {
        m_bankedCart = cart;
        m_romLoaded = (cart != nullptr) || (m_prgSize > 0U);
    }

    void AttachAudioSink(IEmulatorAudioSink* sink) noexcept { m_audioSink = sink; }

    /// Synthesizes one video-frame chunk of NES APU Pulse 1/2 PCM into the attached audio sink.
    [[nodiscard]] foundation::Status
    SynthesizeAudioFrame(std::uint32_t sampleRateHz = 16000U) noexcept;

    [[nodiscard]] foundation::Status LoadPrgChr(std::span<const std::uint8_t> prgBytes,
                                                std::span<const std::uint8_t> chrBytes) noexcept
    {
        if (prgBytes.empty() || prgBytes.size() > kPrgRomBytes || chrBytes.size() > kChrRomBytes)
        {
            return foundation::StatusCode::OutOfRange;
        }
        m_prgRom.fill(0U), m_chrRom.fill(0U), m_nametable.fill(0U), m_palette.fill(0U);
        for (std::size_t i = 0U; i < prgBytes.size(); ++i)
        {
            m_prgRom[i] = prgBytes[i];
        }
        for (std::size_t i = 0U; i < chrBytes.size(); ++i)
        {
            m_chrRom[i] = chrBytes[i];
        }
        m_prgSize = static_cast<std::uint32_t>(prgBytes.size());
        m_romLoaded = true;
        Reset();
        return foundation::Status::ok();
    }

    [[nodiscard]] foundation::Status LoadRom(std::span<const std::uint8_t> romBytes) noexcept
    {
        if (romBytes.size() >= 16U && romBytes[0U] == 'N' && romBytes[1U] == 'E' &&
            romBytes[2U] == 'S' && romBytes[3U] == 0x1AU)
        {
            const std::size_t prgLen = static_cast<std::size_t>(romBytes[4U]) * 16384U;
            const std::size_t chrLen = static_cast<std::size_t>(romBytes[5U]) * 8192U;
            const std::size_t off = 16U + ((romBytes[6U] & 0x04U) != 0U ? 512U : 0U);
            if (off + prgLen + chrLen > romBytes.size() || prgLen == 0U || prgLen > kPrgRomBytes ||
                chrLen > kChrRomBytes)
            {
                return foundation::StatusCode::MalformedPayload;
            }
            return LoadPrgChr(romBytes.subspan(off, prgLen),
                              romBytes.subspan(off + prgLen, chrLen));
        }
        return LoadPrgChr(romBytes, {});
    }

    void SetButton(NesButton button, bool pressed) noexcept
    {
        const auto bit = static_cast<std::uint8_t>(1U << static_cast<std::uint8_t>(button));
        m_joy1State =
            static_cast<std::uint8_t>(pressed ? (m_joy1State | bit) : (m_joy1State & ~bit));
    }
    void WriteNametable(std::uint16_t offset, std::uint8_t value) noexcept
    {
        m_nametable[offset % kNametableBytes] = value;
    }
    void WritePalette(std::uint8_t index, std::uint8_t value) noexcept
    {
        m_palette[index % kPaletteBytes] = static_cast<std::uint8_t>(value & 0x3FU);
    }
    /// Executes one MOS 6502 instruction at PC.
    [[nodiscard]] foundation::Status StepInstruction() noexcept;
    /// Executes @p count instructions sequentially, stopping on first error.
    [[nodiscard]] foundation::Status RunSteps(std::uint32_t count) noexcept
    {
        for (std::uint32_t i = 0U; i < count; ++i)
        {
            if (const foundation::Status st = StepInstruction(); !st.is_ok())
            {
                return st;
            }
        }
        return foundation::Status::ok();
    }
    /// Renders the 256x240 nametable centered inside a 320x240 RGB565 framebuffer.
    [[nodiscard]] foundation::Status
    RenderRgb565(std::span<std::uint16_t> outFramebuffer) const noexcept;
    /// Serializes CPU/PPU registers, RAM, PRG/CHR ROM, and palettes into a sealed envelope.
    [[nodiscard]] foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> dst) const noexcept;
    /// Validates and restores VM state from a CRC-sealed checkpoint envelope.
    [[nodiscard]] foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelope) noexcept;

    [[nodiscard]] std::uint8_t PeekByte(std::uint16_t address) const noexcept
    {
        if (address < 0x2000U)
        {
            return m_ram[address % kRamBytes];
        }
        if (address == 0x4016U)
        {
            return static_cast<std::uint8_t>((m_joy1Strobe ? m_joy1State : m_joy1Shift) & 1U);
        }
        if (m_bankedCart && address >= 0x6000U && address < 0x8000U)
            return m_bankedCart->ReadRam(address);
        if (address >= 0x8000U)
        {
            if (m_bankedCart != nullptr)
            {
                return m_bankedCart->ReadPrg(address);
            }
            const std::size_t off = static_cast<std::size_t>(address - 0x8000U);
            return m_prgRom[(m_prgSize <= 16384U) ? (off & 0x3FFFU) : off];
        }
        return (address == 0x4015U) ? static_cast<std::uint8_t>(m_apuStatus & 0x03U) : 0U;
    }

    [[nodiscard]] std::uint8_t ReadByte(std::uint16_t address) noexcept
    {
        if (address >= 0x2000U && address < 0x4000U)
        {
            const auto reg = static_cast<std::uint8_t>(address & 7U);
            if (reg == 2U)
            {
                return (m_ppuAddrHi = true), 0x80U;
            }
            if (reg != 7U)
            {
                return 0U;
            }
            const auto pa = static_cast<std::uint16_t>(m_ppuAddr & 0x3FFFU);
            const std::uint8_t prev = m_ppuReadBuf;
            m_ppuReadBuf =
                (pa < 0x2000U)
                    ? ((m_bankedCart != nullptr) ? m_bankedCart->ReadChr(pa) : m_chrRom[pa])
                    : ((pa < 0x3F00U) ? m_nametable[(pa - 0x2000U) % kNametableBytes] : prev);
            m_ppuAddr = static_cast<std::uint16_t>(m_ppuAddr + ((m_ppuCtrl & 4U) != 0U ? 32U : 1U));
            return (pa >= 0x3F00U) ? m_palette[pa % kPaletteBytes] : prev;
        }
        if (address == 0x4016U)
        {
            const auto bit =
                static_cast<std::uint8_t>((m_joy1Strobe ? m_joy1State : m_joy1Shift) & 1U);
            m_joy1Shift =
                m_joy1Strobe ? m_joy1Shift : static_cast<std::uint8_t>((m_joy1Shift >> 1U) | 0x80U);
            return bit;
        }
        return PeekByte(address);
    }

    void WriteByte(std::uint16_t address, std::uint8_t value) noexcept
    {
        if (address < 0x2000U)
        {
            m_ram[address % kRamBytes] = value;
        }
        else if (address >= 0x2000U && address < 0x4000U)
        {
            WritePpuReg(static_cast<std::uint8_t>(address & 7U), value);
        }
        else if (address >= 0x4000U && address <= 0x4007U)
        {
            m_apuPulse[address - 0x4000U] = value;
        }
        else if (address == 0x4015U)
        {
            m_apuStatus = value;
        }
        else if (address == 0x4016U)
        {
            m_joy1Strobe = (value & 1U) != 0U;
            m_joy1Shift = m_joy1Strobe ? m_joy1State : m_joy1Shift;
        }
        else if (m_bankedCart && address >= 0x6000U && address < 0x8000U)
            m_bankedCart->WriteRam(address, value);
        else if (address >= 0x8000U && m_bankedCart != nullptr)
        {
            m_bankedCart->WritePrgRegister(address, value);
        }
    }

    [[nodiscard]] std::uint8_t RegA() const noexcept { return m_a; }
    [[nodiscard]] std::uint8_t RegX() const noexcept { return m_x; }
    [[nodiscard]] std::uint8_t RegY() const noexcept { return m_y; }
    [[nodiscard]] std::uint8_t RegSp() const noexcept { return m_sp; }
    [[nodiscard]] std::uint8_t RegP() const noexcept { return m_p; }
    [[nodiscard]] std::uint16_t RegPc() const noexcept { return m_pc; }
    [[nodiscard]] bool IsHalted() const noexcept { return m_halted; }
    [[nodiscard]] bool IsRomLoaded() const noexcept { return m_romLoaded; }
    [[nodiscard]] std::uint32_t StepCount() const noexcept { return m_steps; }

    // Read one native pixel for clipped or scaled display surfaces.
    [[nodiscard]] std::uint16_t SamplePixel(std::uint16_t x, std::uint16_t y) const noexcept;

private:
    void SetFlag(std::uint8_t m, bool on) noexcept
    {
        m_p = static_cast<std::uint8_t>(on ? (m_p | m) : (m_p & ~m));
    }
    void UpdateZn(std::uint8_t v) noexcept
    {
        SetFlag(kFlagZ, v == 0U), SetFlag(kFlagN, (v & 0x80U) != 0U);
    }
    void WritePpuReg(std::uint8_t reg, std::uint8_t val) noexcept
    {
        if (reg == 0U)
        {
            m_ppuCtrl = val;
        }
        else if (reg == 6U)
        {
            m_ppuAddr =
                m_ppuAddrHi
                    ? static_cast<std::uint16_t>((m_ppuAddr & 0x00FFU) |
                                                 (static_cast<std::uint16_t>(val & 0x3FU) << 8U))
                    : static_cast<std::uint16_t>((m_ppuAddr & 0xFF00U) | val);
            m_ppuAddrHi = !m_ppuAddrHi;
        }
        else if (reg == 7U)
        {
            const auto pa = static_cast<std::uint16_t>(m_ppuAddr & 0x3FFFU);
            if (pa < 0x2000U && m_bankedCart != nullptr)
            {
                m_bankedCart->WriteChr(pa, val);
            }
            else
            {
                std::uint8_t& t =
                    (pa < 0x2000U) ? m_chrRom[pa]
                                   : ((pa < 0x3F00U) ? m_nametable[(pa - 0x2000U) % kNametableBytes]
                                                     : m_palette[pa % kPaletteBytes]);
                t = (pa >= 0x3F00U) ? static_cast<std::uint8_t>(val & 0x3FU) : val;
            }
            m_ppuAddr = static_cast<std::uint16_t>(m_ppuAddr + ((m_ppuCtrl & 4U) != 0U ? 32U : 1U));
        }
    }
    [[nodiscard]] std::uint8_t FetchByte() noexcept { return ReadByte(m_pc++); }
    [[nodiscard]] std::uint16_t FetchWord() noexcept
    {
        const std::uint16_t lo = FetchByte();
        return static_cast<std::uint16_t>(lo | (static_cast<std::uint16_t>(FetchByte()) << 8U));
    }
    void PushByte(std::uint8_t val) noexcept
    {
        WriteByte(static_cast<std::uint16_t>(0x0100U + m_sp--), val);
    }
    [[nodiscard]] std::uint8_t PopByte() noexcept
    {
        return ReadByte(static_cast<std::uint16_t>(0x0100U + ++m_sp));
    }
    [[nodiscard]] std::uint16_t ReadZpWord(std::uint8_t zp) noexcept
    {
        return static_cast<std::uint16_t>(
            ReadByte(zp) |
            (static_cast<std::uint16_t>(ReadByte(static_cast<std::uint8_t>(zp + 1U))) << 8U));
    }
    void ExecAdc(std::uint8_t rhs) noexcept;
    void ExecCmp(std::uint8_t lhs, std::uint8_t rhs) noexcept;
    [[nodiscard]] foundation::Status ExecGroup1(std::uint8_t op) noexcept;
    [[nodiscard]] foundation::Status ExecFlow(std::uint8_t op) noexcept;
    [[nodiscard]] foundation::Status ExecMisc(std::uint8_t op) noexcept;
    [[nodiscard]] foundation::Status ExecAluXy(std::uint8_t op) noexcept;

    std::array<std::uint8_t, kRamBytes> m_ram{};
    std::array<std::uint8_t, kPrgRomBytes> m_prgRom{};
    std::array<std::uint8_t, kChrRomBytes> m_chrRom{};
    std::array<std::uint8_t, kNametableBytes> m_nametable{};
    std::array<std::uint8_t, kPaletteBytes> m_palette{};
    std::array<std::uint8_t, 8U> m_apuPulse{};
    std::array<std::uint32_t, 2U> m_apuPhase{};
    NesBankedCartridge* m_bankedCart{nullptr};
    IEmulatorAudioSink* m_audioSink{nullptr};
    std::uint32_t m_prgSize{0U}, m_steps{0U};
    std::uint16_t m_pc{0x8000U}, m_ppuAddr{0U};
    std::uint8_t m_a{0U}, m_x{0U}, m_y{0U}, m_sp{0xFDU}, m_p{kFlagI | kFlagU};
    std::uint8_t m_ppuCtrl{0U}, m_ppuReadBuf{0U}, m_joy1State{0U}, m_joy1Shift{0U}, m_apuStatus{0U};
    bool m_joy1Strobe{false}, m_ppuAddrHi{true}, m_halted{false}, m_romLoaded{false};
};

} // namespace gbx::apps::emulators
