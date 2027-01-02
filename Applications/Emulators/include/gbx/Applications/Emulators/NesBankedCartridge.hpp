/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: Emulators
 * File:   NesBankedCartridge.hpp
 *
 * Arena-backed iNES cartridge mapper supporting NROM (0), MMC1 (1) 5-bit
 * serial shift register (control, CHR0, CHR1, PRG), and UxROM (2) PRG/CHR
 * banking up to 512 KiB PRG + 128 KiB CHR over caller spans with zero static
 * `.bss`/`.data` allocation.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - ZERO static `.bss`/`.data` ROM or SRAM buffers (`#17.4` DRAM safety).
 *
 * Concurrency:
 *   - Single-threaded Core 1 emulation loop.
 */

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Crc32.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::emulators
{

/// @brief Larger-ROM iNES cartridge wrapper (NROM / MMC1 / UxROM) over caller-supplied spans.
class NesBankedCartridge
{
public:
    static constexpr std::size_t kPrgBankBytes = 16384U;
    static constexpr std::size_t kChrBankBytes = 4096U;
    static constexpr std::size_t kChrRamBytes = 8192U;
    static constexpr std::size_t kMaxPrgBytes = 512U * 1024U;
    static constexpr std::size_t kMaxChrBytes = 128U * 1024U;

    /// @brief Parses an iNES image stored in a caller/PSRAM-arena span.
    [[nodiscard]] foundation::Status MountInes(std::span<const std::uint8_t> inesBytes,
                                               std::span<std::uint8_t> chrRamSpan = {}) noexcept
    {
        if (inesBytes.size() < 16U || inesBytes[0] != 'N' || inesBytes[1] != 'E' ||
            inesBytes[2] != 'S' || inesBytes[3] != 0x1AU)
        {
            return foundation::Status{foundation::StatusCode::MalformedPayload};
        }
        const std::size_t prgLen = static_cast<std::size_t>(inesBytes[4]) * kPrgBankBytes;
        const std::size_t chrLen = static_cast<std::size_t>(inesBytes[5]) * 8192U;
        const std::size_t offset = 16U + (((inesBytes[6] & 0x04U) != 0U) ? 512U : 0U);
        if (prgLen == 0U || prgLen > kMaxPrgBytes || chrLen > kMaxChrBytes ||
            offset + prgLen + chrLen > inesBytes.size())
        {
            return foundation::Status{foundation::StatusCode::OutOfRange};
        }
        m_mapper =
            static_cast<std::uint8_t>(((inesBytes[6] >> 4U) & 0x0FU) | (inesBytes[7] & 0xF0U));
        m_prg = inesBytes.subspan(offset, prgLen);
        m_chr = inesBytes.subspan(offset + prgLen, chrLen);
        m_hasChrRam = (chrLen == 0U);
        m_useExternalChrRam = false;
        m_externalChrRam = {};
        if (m_hasChrRam)
        {
            if (chrRamSpan.size() >= kChrRamBytes)
            {
                m_externalChrRam = chrRamSpan.subspan(0U, kChrRamBytes);
                m_useExternalChrRam = true;
            }
            else
            {
                m_chrRamStorage.fill(0U);
            }
        }
        m_prgBanks16k = prgLen / kPrgBankBytes;
        m_chrBanks4k = m_hasChrRam ? (kChrRamBytes / kChrBankBytes)
                                   : std::max<std::size_t>(1U, chrLen / kChrBankBytes);
        m_romCrc32 = foundation::Crc32::Compute(m_prg);
        m_prgBankLo = 0U;
        m_chrBank0 = 0U;
        m_chrBank1 = 0U;
        m_mmc1Control = 0x0CU;
        m_mmc1Shift = 0U;
        m_mmc1ShiftCount = 0U;
        return foundation::Status::ok();
    }

    void BindPrgRam(std::span<std::uint8_t> ram) noexcept { m_prgRam = ram; }
    [[nodiscard]] std::uint8_t ReadRam(std::uint16_t addr) const noexcept
    {
        const auto index = addr - 0x6000U;
        return index < m_prgRam.size() ? m_prgRam[index] : 0xFFU;
    }
    void WriteRam(std::uint16_t addr, std::uint8_t value) noexcept
    {
        const auto index = addr - 0x6000U;
        if (index < m_prgRam.size())
            m_prgRam[index] = value;
    }
    using Registers = std::array<std::uint8_t, 6U>;
    [[nodiscard]] Registers Capture() const noexcept
    {
        return {m_prgBankLo, m_chrBank0, m_chrBank1, m_mmc1Control, m_mmc1Shift, m_mmc1ShiftCount};
    }
    void Restore(const Registers& r) noexcept
    {
        m_prgBankLo = r[0];
        m_chrBank0 = r[1];
        m_chrBank1 = r[2];
        m_mmc1Control = r[3];
        m_mmc1Shift = r[4];
        m_mmc1ShiftCount = r[5];
    }

    [[nodiscard]] std::uint8_t ReadPrg(std::uint16_t addr) const noexcept
    {
        if (m_prg.empty() || addr < 0x8000U)
        {
            return 0xFFU;
        }
        std::size_t bank = 0U;
        if (m_mapper == 1U)
        {
            const std::uint8_t prgMode = static_cast<std::uint8_t>((m_mmc1Control >> 2U) & 0x03U);
            if (prgMode == 0U || prgMode == 1U)
            {
                const std::size_t base = static_cast<std::size_t>(m_prgBankLo & 0xFEU);
                bank = ((addr < 0xC000U) ? base : (base + 1U)) % m_prgBanks16k;
            }
            else if (prgMode == 2U)
            {
                bank = (addr < 0xC000U) ? 0U : (m_prgBankLo % m_prgBanks16k);
            }
            else
            {
                bank = (addr < 0xC000U) ? (m_prgBankLo % m_prgBanks16k) : (m_prgBanks16k - 1U);
            }
        }
        else
        {
            bank = (addr < 0xC000U) ? (m_prgBankLo % m_prgBanks16k) : (m_prgBanks16k - 1U);
        }
        const std::size_t off = bank * kPrgBankBytes + (addr & 0x3FFFU);
        return (off < m_prg.size()) ? m_prg[off] : 0xFFU;
    }

    /// @brief Handles UxROM direct PRG writes and MMC1 5-bit serial shift register writes.
    void WritePrgRegister(std::uint16_t addr, std::uint8_t value) noexcept
    {
        if (addr < 0x8000U)
        {
            return;
        }
        if (m_mapper == 2U)
        {
            m_prgBankLo =
                static_cast<std::uint8_t>(value % std::max<std::size_t>(1U, m_prgBanks16k));
            return;
        }
        if (m_mapper != 1U)
        {
            return;
        }
        if ((value & 0x80U) != 0U)
        {
            m_mmc1Shift = 0U;
            m_mmc1ShiftCount = 0U;
            m_mmc1Control = static_cast<std::uint8_t>(m_mmc1Control | 0x0CU);
            return;
        }
        m_mmc1Shift = static_cast<std::uint8_t>((m_mmc1Shift >> 1U) | ((value & 0x01U) << 4U));
        if (++m_mmc1ShiftCount < 5U)
        {
            return;
        }
        const std::uint8_t regVal = m_mmc1Shift;
        m_mmc1Shift = 0U;
        m_mmc1ShiftCount = 0U;
        if (addr < 0xA000U)
        {
            m_mmc1Control = regVal;
        }
        else if (addr < 0xC000U)
        {
            m_chrBank0 = static_cast<std::uint8_t>(regVal % m_chrBanks4k);
        }
        else if (addr < 0xE000U)
        {
            m_chrBank1 = static_cast<std::uint8_t>(regVal % m_chrBanks4k);
        }
        else
        {
            m_prgBankLo = static_cast<std::uint8_t>((regVal & 0x0FU) %
                                                    std::max<std::size_t>(1U, m_prgBanks16k));
        }
    }

    [[nodiscard]] std::uint8_t ReadChr(std::uint16_t addr) const noexcept
    {
        if (addr >= 0x2000U)
        {
            return 0U;
        }
        const std::size_t off = ResolveChrOffset(addr);
        if (m_hasChrRam)
        {
            const auto ram = m_useExternalChrRam ? std::span<const std::uint8_t>{m_externalChrRam}
                                                 : std::span<const std::uint8_t>{m_chrRamStorage};
            return (off < ram.size()) ? ram[off] : 0U;
        }
        if (m_chr.empty())
        {
            return 0U;
        }
        return (off < m_chr.size()) ? m_chr[off] : 0U;
    }

    void WriteChr(std::uint16_t addr, std::uint8_t value) noexcept
    {
        if (!m_hasChrRam || addr >= 0x2000U)
        {
            return;
        }
        const std::size_t off = ResolveChrOffset(addr);
        auto ram =
            m_useExternalChrRam ? m_externalChrRam : std::span<std::uint8_t>{m_chrRamStorage};
        if (off < ram.size())
        {
            ram[off] = value;
        }
    }

    [[nodiscard]] std::uint8_t MapperNumber() const noexcept { return m_mapper; }
    [[nodiscard]] std::size_t PrgSizeBytes() const noexcept { return m_prg.size(); }
    [[nodiscard]] std::size_t ChrSizeBytes() const noexcept
    {
        return m_hasChrRam ? kChrRamBytes : m_chr.size();
    }
    [[nodiscard]] bool HasChrRam() const noexcept { return m_hasChrRam; }
    [[nodiscard]] std::uint8_t ActivePrgBank() const noexcept { return m_prgBankLo; }
    [[nodiscard]] std::uint8_t ActiveChrBank0() const noexcept { return m_chrBank0; }
    [[nodiscard]] std::uint8_t ActiveChrBank1() const noexcept { return m_chrBank1; }
    [[nodiscard]] std::uint8_t Mmc1Control() const noexcept { return m_mmc1Control; }
    [[nodiscard]] std::uint32_t RomCrc32() const noexcept { return m_romCrc32; }

private:
    [[nodiscard]] std::size_t ResolveChrOffset(std::uint16_t addr) const noexcept
    {
        std::size_t sel = 0U;
        if (m_mapper == 1U && (m_mmc1Control & 0x10U) == 0U)
        {
            const std::size_t base = static_cast<std::size_t>(m_chrBank0 & 0xFEU);
            sel = (addr < 0x1000U) ? base : (base + 1U);
        }
        else if (m_mapper == 1U)
        {
            sel = (addr < 0x1000U) ? m_chrBank0 : m_chrBank1;
        }
        else
        {
            sel = (addr < 0x1000U) ? 0U : 1U;
        }
        return (sel % m_chrBanks4k) * kChrBankBytes + (addr & 0x0FFFU);
    }

    std::span<const std::uint8_t> m_prg{};
    std::span<const std::uint8_t> m_chr{};
    std::span<std::uint8_t> m_prgRam{};
    std::span<std::uint8_t> m_externalChrRam{};
    std::array<std::uint8_t, kChrRamBytes> m_chrRamStorage{};
    std::size_t m_prgBanks16k{1U};
    std::size_t m_chrBanks4k{1U};
    std::uint32_t m_romCrc32{0U};
    std::uint8_t m_mapper{0U};
    std::uint8_t m_prgBankLo{0U};
    std::uint8_t m_chrBank0{0U};
    std::uint8_t m_chrBank1{0U};
    std::uint8_t m_mmc1Control{0x0CU};
    std::uint8_t m_mmc1Shift{0U};
    std::uint8_t m_mmc1ShiftCount{0U};
    bool m_hasChrRam{false};
    bool m_useExternalChrRam{false};
};

} // namespace gbx::apps::emulators
