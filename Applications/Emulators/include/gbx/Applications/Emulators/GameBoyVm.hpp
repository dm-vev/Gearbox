/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   GameBoyVm.hpp
 *
 * Declares the deterministic LR35902 CPU, 64 KB banked memory bus, 160x144
 * tile renderer scaled to 320x240 RGB565, and CRC-32 checkpoint interface.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Applications/Emulators/EmulatorLiveRuntime.hpp"
#include "gbx/Applications/Emulators/GameBoyMbcCartridge.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::emulators
{

/// Joypad button bit positions matching the Game Boy matrix.
enum class GameBoyButton : std::uint8_t
{
    Right = 0U,
    Left = 1U,
    Up = 2U,
    Down = 3U,
    A = 4U,
    B = 5U,
    Select = 6U,
    Start = 7U,
};

/// Minimal deterministic LR35902 CPU, 64 KB banked bus, and 160x144 4-shade LCD renderer.
/// Scales rendered frames to 320x240 RGB565 and supports CRC-32 checkpoint save/restore.
class GameBoyVm
{
public:
    static constexpr std::uint32_t kCheckpointMagic = 0x4742564DU; // "GBVM"
    static constexpr std::uint32_t kCheckpointSchemaVersion = 2U;
    static constexpr std::size_t kRomBankBytes = 16384U, kMaxRomBanks = 4U;
    static constexpr std::size_t kMaxRomBytes = kRomBankBytes * kMaxRomBanks;
    static constexpr std::size_t kVramBytes = 8192U, kWramBytes = 8192U;
    static constexpr std::size_t kOamBytes = 160U, kIoBytes = 128U, kHramBytes = 128U;
    static constexpr std::uint16_t kDisplayWidth = 160U, kDisplayHeight = 144U;
    static constexpr std::uint16_t kTargetWidth = 320U, kTargetHeight = 240U;
    static constexpr std::size_t kTargetPixels =
        static_cast<std::size_t>(kTargetWidth) * static_cast<std::size_t>(kTargetHeight);
    static constexpr std::uint8_t kFlagZ = 0x80U, kFlagN = 0x40U, kFlagH = 0x20U, kFlagC = 0x10U;

    GameBoyVm() noexcept { Reset(); }

    void Reset() noexcept
    {
        m_vram.fill(0U);
        m_wram.fill(0U);
        m_oam.fill(0U);
        m_io.fill(0U);
        m_hram.fill(0U);
        m_io[0x40U] = 0x91U;
        m_io[0x47U] = 0xE4U;
        m_r = {0U, 0x13U, 0U, 0xD8U, 0x01U, 0x4DU, 0xB0U, 0x01U};
        m_sp = 0xFFFEU;
        m_pc = 0x0100U;
        m_romBank = 1U;
        m_joypad = 0U;
        m_audioPhase = 0U;
        m_ime = m_halted = m_ch1Active = false;
        m_steps = 0U;
    }

    void AttachMbcCartridge(GameBoyMbcCartridge* cart) noexcept
    {
        m_mbcCart = cart;
        m_romLoaded = (cart != nullptr) || (m_romSize > 0U);
    }

    void AttachAudioSink(IEmulatorAudioSink* sink) noexcept { m_audioSink = sink; }

    /// Synthesizes one video-frame chunk of DMG square-wave PCM into the attached audio sink.
    [[nodiscard]] foundation::Status
    SynthesizeAudioFrame(std::uint32_t sampleRateHz = 16000U) noexcept;

    [[nodiscard]] foundation::Status LoadRom(std::span<const std::uint8_t> romBytes) noexcept
    {
        if (romBytes.empty() || romBytes.size() > kMaxRomBytes)
        {
            return foundation::StatusCode::OutOfRange;
        }
        m_rom.fill(0U);
        for (std::size_t i = 0U; i < romBytes.size(); ++i)
        {
            m_rom[i] = romBytes[i];
        }
        m_romSize = static_cast<std::uint32_t>(romBytes.size());
        m_romLoaded = true;
        Reset();
        return foundation::Status::ok();
    }

    void SetButton(GameBoyButton button, bool pressed) noexcept
    {
        const auto bit = static_cast<std::uint8_t>(1U << static_cast<std::uint8_t>(button));
        m_joypad = pressed ? static_cast<std::uint8_t>(m_joypad | bit)
                           : static_cast<std::uint8_t>(m_joypad & static_cast<std::uint8_t>(~bit));
    }

    void SetJoypadState(std::uint8_t buttonMask) noexcept { m_joypad = buttonMask; }
    /// Executes one LR35902 instruction at PC.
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
    /// Scales the 160x144 DMG background layer to a 320x240 RGB565 framebuffer.
    [[nodiscard]] foundation::Status
    RenderRgb565(std::span<std::uint16_t> outFramebuffer) const noexcept;
    /// Serializes CPU registers, memory banks, and loaded ROM into a CRC-sealed envelope.
    [[nodiscard]] foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> dst) const noexcept;
    /// Validates and restores VM state from a CRC-sealed checkpoint envelope.
    [[nodiscard]] foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelope) noexcept;

    [[nodiscard]] std::uint8_t ReadByte(std::uint16_t address) const noexcept
    {
        if (m_mbcCart != nullptr &&
            (address < 0x8000U || (address >= 0xA000U && address < 0xC000U)))
        {
            return m_mbcCart->Read(address);
        }
        if (address < kRomBankBytes)
        {
            return m_rom[address];
        }
        if (address < 0x8000U)
        {
            const std::size_t banks = (m_romSize + kRomBankBytes - 1U) / kRomBankBytes;
            const std::size_t off = ((banks > 1U) ? (m_romBank % banks) : 0U) * kRomBankBytes +
                                    (address - kRomBankBytes);
            return (off < kMaxRomBytes) ? m_rom[off] : 0xFFU;
        }
        if (address < 0xA000U)
        {
            return m_vram[address - 0x8000U];
        }
        if (address >= 0xC000U && address < 0xFE00U)
        {
            return m_wram[(address - 0xC000U) % kWramBytes];
        }
        if (address >= 0xFE00U && address < 0xFEA0U)
        {
            return m_oam[address - 0xFE00U];
        }
        if (address == 0xFF00U)
        {
            const auto sel = static_cast<std::uint8_t>(m_io[0U] & 0x30U);
            const auto d = ((sel & 0x10U) == 0U) ? (~m_joypad & 0x0FU) : 0x0FU;
            const auto b = ((sel & 0x20U) == 0U) ? (~(m_joypad >> 4U) & 0x0FU) : 0x0FU;
            return static_cast<std::uint8_t>(0xC0U | sel | (d & b));
        }
        return (address >= 0xFF80U) ? m_hram[address - 0xFF80U]
                                    : ((address >= 0xFF00U) ? m_io[address - 0xFF00U] : 0xFFU);
    }

    void WriteByte(std::uint16_t address, std::uint8_t value) noexcept
    {
        if (m_mbcCart != nullptr &&
            (address < 0x8000U || (address >= 0xA000U && address < 0xC000U)))
        {
            m_mbcCart->Write(address, value);
            return;
        }
        if (address >= 0x2000U && address < 0x4000U)
        {
            m_romBank = ((value & 0x1FU) == 0U) ? 1U : static_cast<std::uint8_t>(value & 0x1FU);
        }
        else if (address >= 0x8000U && address < 0xA000U)
        {
            m_vram[address - 0x8000U] = value;
        }
        else if (address >= 0xC000U && address < 0xFE00U)
        {
            m_wram[(address - 0xC000U) % kWramBytes] = value;
        }
        else if (address >= 0xFE00U && address < 0xFEA0U)
        {
            m_oam[address - 0xFE00U] = value;
        }
        else if (address >= 0xFF00U && address < 0xFF80U)
        {
            m_io[address - 0xFF00U] =
                (address == 0xFF00U) ? static_cast<std::uint8_t>(value & 0x30U) : value;
            if (address == 0xFF14U && (value & 0x80U) != 0U)
            {
                m_ch1Active = true;
            }
            else if (address == 0xFF26U && (value & 0x80U) == 0U)
            {
                m_ch1Active = false;
            }
        }
        else if (address >= 0xFF80U)
        {
            m_hram[address - 0xFF80U] = value;
        }
    }

    [[nodiscard]] std::uint8_t RegA() const noexcept { return m_r[7U]; }
    [[nodiscard]] std::uint8_t RegF() const noexcept { return m_r[6U]; }
    [[nodiscard]] std::uint8_t RegB() const noexcept { return m_r[0U]; }
    [[nodiscard]] std::uint8_t RegC() const noexcept { return m_r[1U]; }
    [[nodiscard]] std::uint8_t RegD() const noexcept { return m_r[2U]; }
    [[nodiscard]] std::uint8_t RegE() const noexcept { return m_r[3U]; }
    [[nodiscard]] std::uint8_t RegH() const noexcept { return m_r[4U]; }
    [[nodiscard]] std::uint8_t RegL() const noexcept { return m_r[5U]; }
    [[nodiscard]] std::uint16_t RegSp() const noexcept { return m_sp; }
    [[nodiscard]] std::uint16_t RegPc() const noexcept { return m_pc; }
    [[nodiscard]] std::uint16_t RegHl() const noexcept
    {
        return static_cast<std::uint16_t>((static_cast<std::uint16_t>(m_r[4U]) << 8U) | m_r[5U]);
    }
    [[nodiscard]] std::uint8_t ActiveRomBank() const noexcept
    {
        return (m_mbcCart != nullptr) ? static_cast<std::uint8_t>(m_mbcCart->ActiveRomBank())
                                      : m_romBank;
    }
    [[nodiscard]] bool InterruptsEnabled() const noexcept { return m_ime; }
    [[nodiscard]] bool IsHalted() const noexcept { return m_halted; }
    [[nodiscard]] bool IsRomLoaded() const noexcept { return m_romLoaded; }
    [[nodiscard]] std::uint32_t StepCount() const noexcept { return m_steps; }

private:
    [[nodiscard]] std::uint8_t FetchByte() noexcept { return ReadByte(m_pc++); }
    [[nodiscard]] std::uint16_t FetchWord() noexcept
    {
        const std::uint16_t lo = FetchByte();
        return static_cast<std::uint16_t>(lo | (static_cast<std::uint16_t>(FetchByte()) << 8U));
    }
    [[nodiscard]] std::uint8_t GetR8(std::uint8_t idx) const noexcept
    {
        return ((idx & 7U) == 6U) ? ReadByte(RegHl()) : m_r[idx & 7U];
    }
    void SetR8(std::uint8_t idx, std::uint8_t val) noexcept
    {
        if ((idx & 7U) == 6U)
        {
            WriteByte(RegHl(), val);
        }
        else
        {
            m_r[idx & 7U] = val;
        }
    }
    [[nodiscard]] std::uint16_t GetPair(std::uint8_t idx) const noexcept
    {
        const auto i = static_cast<std::uint8_t>(idx & 3U);
        return (i == 3U) ? m_sp
                         : static_cast<std::uint16_t>(
                               (static_cast<std::uint16_t>(m_r[i * 2U]) << 8U) | m_r[i * 2U + 1U]);
    }
    void SetPair(std::uint8_t idx, std::uint16_t val) noexcept
    {
        const auto i = static_cast<std::uint8_t>(idx & 3U);
        if (i == 3U)
        {
            m_sp = val;
        }
        else
        {
            m_r[i * 2U] = static_cast<std::uint8_t>(val >> 8U);
            m_r[i * 2U + 1U] = static_cast<std::uint8_t>(val & 0xFFU);
        }
    }
    [[nodiscard]] bool TestCond(std::uint8_t cond) const noexcept
    {
        return ((m_r[6U] & (((cond & 2U) == 0U) ? kFlagZ : kFlagC)) != 0U) == ((cond & 1U) != 0U);
    }
    void PushWord(std::uint16_t val) noexcept
    {
        WriteByte(--m_sp, static_cast<std::uint8_t>(val >> 8U));
        WriteByte(--m_sp, static_cast<std::uint8_t>(val & 0xFFU));
    }
    [[nodiscard]] std::uint16_t PopWord() noexcept
    {
        const std::uint16_t lo = ReadByte(m_sp++);
        return static_cast<std::uint16_t>(lo |
                                          (static_cast<std::uint16_t>(ReadByte(m_sp++)) << 8U));
    }
    [[nodiscard]] std::uint8_t SamplePixel(std::uint8_t lcdc, std::uint8_t mx,
                                           std::uint8_t my) const noexcept
    {
        const std::uint8_t t = m_vram[((lcdc & 8U) != 0U ? 0x1C00U : 0x1800U) +
                                      ((my / 8U) & 31U) * 32U + ((mx / 8U) & 31U)];
        const std::size_t base =
            ((lcdc & 16U) != 0U)
                ? (static_cast<std::size_t>(t) * 16U)
                : static_cast<std::size_t>(0x1000 + static_cast<std::int8_t>(t) * 16);
        const std::size_t off = base + static_cast<std::size_t>(my & 7U) * 2U;
        const auto sh = static_cast<std::uint8_t>(7U - (mx & 7U));
        const auto c =
            static_cast<std::uint8_t>(((m_vram[off & 0x1FFFU] >> sh) & 1U) |
                                      (((m_vram[(off + 1U) & 0x1FFFU] >> sh) & 1U) << 1U));
        return static_cast<std::uint8_t>((m_io[0x47U] >> (c * 2U)) & 3U);
    }
    void ExecAlu(std::uint8_t op, std::uint8_t rhs) noexcept;
    void ExecIncDec(std::uint8_t idx, bool dec) noexcept
    {
        const std::uint8_t o = GetR8(idx);
        const auto res = static_cast<std::uint8_t>(dec ? (o - 1U) : (o + 1U));
        const bool h = dec ? ((o & 0x0FU) == 0U) : ((o & 0x0FU) == 0x0FU);
        SetR8(idx, res);
        m_r[6U] = static_cast<std::uint8_t>((m_r[6U] & kFlagC) | (res == 0U ? kFlagZ : 0U) |
                                            (dec ? kFlagN : 0U) | (h ? kFlagH : 0U));
    }
    void ExecCb(std::uint8_t sub) noexcept;
    [[nodiscard]] foundation::Status ExecMisc(std::uint8_t op) noexcept;
    [[nodiscard]] foundation::Status ExecControl(std::uint8_t op) noexcept;

    std::array<std::uint8_t, kMaxRomBytes> m_rom{};
    std::array<std::uint8_t, kVramBytes> m_vram{};
    std::array<std::uint8_t, kWramBytes> m_wram{};
    std::array<std::uint8_t, kOamBytes> m_oam{};
    std::array<std::uint8_t, kIoBytes> m_io{};
    std::array<std::uint8_t, kHramBytes> m_hram{};
    std::array<std::uint8_t, 8U> m_r{}; // {B, C, D, E, H, L, F, A}
    std::uint32_t m_romSize{0U}, m_steps{0U}, m_audioPhase{0U};
    std::uint16_t m_sp{0xFFFEU}, m_pc{0x0100U};
    std::uint8_t m_romBank{1U}, m_joypad{0U};
    GameBoyMbcCartridge* m_mbcCart{nullptr};
    IEmulatorAudioSink* m_audioSink{nullptr};
    bool m_ime{false}, m_halted{false}, m_romLoaded{false}, m_ch1Active{false};
};

} // namespace gbx::apps::emulators
