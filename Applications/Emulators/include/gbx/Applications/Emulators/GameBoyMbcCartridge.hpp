/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: Emulators
 * File:   GameBoyMbcCartridge.hpp
 *
 * Game Boy / Game Boy Color MBC1 and MBC3 cartridge mapper with ROM banking,
 * external battery-backed SRAM banking, and MBC3 RTC register latch/tick
 * operating strictly over caller/PSRAM-arena spans.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - ZERO static `.bss`/`.data` ROM or SRAM buffers (`#17.4` DRAM safety).
 *
 * Concurrency:
 *   - Single-threaded Core 1 emulation loop per cartridge instance.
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

/// @brief Game Boy MBC1/MBC3 mapper operating strictly on caller/PSRAM-arena spans.
class GameBoyMbcCartridge
{
public:
    enum class MapperKind : std::uint8_t
    {
        RomOnly = 0U,
        Mbc1 = 1U,
        Mbc3 = 3U,
    };

    static constexpr std::size_t kRomBankBytes = 16384U;
    static constexpr std::size_t kRamBankBytes = 8192U;

    [[nodiscard]] foundation::Status Mount(std::span<const std::uint8_t> romSpan,
                                           std::span<std::uint8_t> sramSpan) noexcept
    {
        if (romSpan.size() < 0x150U)
        {
            return foundation::Status{foundation::StatusCode::MalformedPayload};
        }
        m_rom = romSpan;
        m_sram = sramSpan;
        m_romCrc32 = foundation::Crc32::Compute(romSpan);
        m_romBankCount = std::max<std::size_t>(1U, romSpan.size() / kRomBankBytes);
        m_mapper = ParseMapperType(romSpan[0x147U]);
        m_romBankLo = 1U;
        m_bankHi = 0U;
        m_ramEnabled = false;
        m_mbc1RamMode = false;
        m_rtcLatched = false;
        m_rtcSelected = 0U;
        m_rtcRegs.fill(0U);
        return foundation::Status::ok();
    }

    [[nodiscard]] std::uint8_t Read(std::uint16_t addr) const noexcept
    {
        if (addr < 0x4000U)
        {
            const std::size_t bank0 =
                (m_mapper == MapperKind::Mbc1 && m_mbc1RamMode)
                    ? ((static_cast<std::size_t>(m_bankHi) << 5U) % m_romBankCount)
                    : 0U;
            return ReadRomAt(bank0 * kRomBankBytes + addr);
        }
        if (addr < 0x8000U)
        {
            return ReadRomAt(ActiveRomBank() * kRomBankBytes + (addr - 0x4000U));
        }
        if (addr >= 0xA000U && addr < 0xC000U && m_ramEnabled)
        {
            if (m_mapper == MapperKind::Mbc3 && m_rtcSelected >= 0x08U && m_rtcSelected <= 0x0CU)
            {
                return m_rtcRegs[m_rtcSelected - 0x08U];
            }
            if (!m_sram.empty())
            {
                const std::size_t off = ActiveRamBank() * kRamBankBytes + (addr - 0xA000U);
                return (off < m_sram.size()) ? m_sram[off] : 0xFFU;
            }
        }
        return 0xFFU;
    }

    void Write(std::uint16_t addr, std::uint8_t value) noexcept
    {
        if (addr < 0x2000U)
        {
            m_ramEnabled = ((value & 0x0FU) == 0x0AU);
            return;
        }
        if (addr < 0x4000U)
        {
            if (m_mapper == MapperKind::Mbc1)
            {
                const auto lo = static_cast<std::uint8_t>(value & 0x1FU);
                m_romBankLo = (lo == 0U) ? 1U : lo;
            }
            else if (m_mapper == MapperKind::Mbc3)
            {
                const auto bank = static_cast<std::uint8_t>(value & 0x7FU);
                m_romBankLo = (bank == 0U) ? 1U : bank;
            }
            return;
        }
        if (addr < 0x6000U)
        {
            if (m_mapper == MapperKind::Mbc1)
            {
                m_bankHi = static_cast<std::uint8_t>(value & 0x03U);
            }
            else if (m_mapper == MapperKind::Mbc3)
            {
                m_rtcSelected = value;
                m_bankHi = static_cast<std::uint8_t>(value & 0x03U);
            }
            return;
        }
        if (addr < 0x8000U)
        {
            if (m_mapper == MapperKind::Mbc1)
            {
                m_mbc1RamMode = ((value & 0x01U) != 0U);
            }
            else if (m_mapper == MapperKind::Mbc3)
            {
                m_rtcLatched = (value == 0x01U);
            }
            return;
        }
        if (addr >= 0xA000U && addr < 0xC000U && m_ramEnabled)
        {
            if (m_mapper == MapperKind::Mbc3 && m_rtcSelected >= 0x08U && m_rtcSelected <= 0x0CU)
            {
                m_rtcRegs[m_rtcSelected - 0x08U] = value;
                return;
            }
            if (!m_sram.empty())
            {
                const std::size_t off = ActiveRamBank() * kRamBankBytes + (addr - 0xA000U);
                if (off < m_sram.size())
                {
                    m_sram[off] = value;
                }
            }
        }
    }

    void TickRtcSeconds(std::uint32_t elapsedSec) noexcept
    {
        if (m_mapper != MapperKind::Mbc3 || m_rtcLatched)
        {
            return;
        }
        const std::uint32_t sec = static_cast<std::uint32_t>(m_rtcRegs[0]) + elapsedSec;
        const std::uint32_t min = static_cast<std::uint32_t>(m_rtcRegs[1]) + (sec / 60U);
        const std::uint32_t hrs = static_cast<std::uint32_t>(m_rtcRegs[2]) + (min / 60U);
        m_rtcRegs[0] = static_cast<std::uint8_t>(sec % 60U);
        m_rtcRegs[1] = static_cast<std::uint8_t>(min % 60U);
        m_rtcRegs[2] = static_cast<std::uint8_t>(hrs % 24U);
    }

    [[nodiscard]] std::size_t ActiveRomBank() const noexcept
    {
        std::size_t bank = m_romBankLo;
        if (m_mapper == MapperKind::Mbc1)
        {
            bank = (static_cast<std::size_t>(m_bankHi) << 5U) | m_romBankLo;
            if (bank == 0U || bank == 0x20U || bank == 0x40U || bank == 0x60U)
            {
                ++bank;
            }
        }
        return bank % m_romBankCount;
    }

    [[nodiscard]] std::size_t ActiveRamBank() const noexcept
    {
        if (m_sram.size() <= kRamBankBytes)
        {
            return 0U;
        }
        const std::size_t banks = m_sram.size() / kRamBankBytes;
        const std::size_t sel = (m_mapper == MapperKind::Mbc1 && !m_mbc1RamMode) ? 0U : m_bankHi;
        return sel % banks;
    }

    [[nodiscard]] MapperKind Mapper() const noexcept { return m_mapper; }
    [[nodiscard]] std::uint32_t RomCrc32() const noexcept { return m_romCrc32; }
    [[nodiscard]] bool IsRamEnabled() const noexcept { return m_ramEnabled; }

private:
    [[nodiscard]] static MapperKind ParseMapperType(std::uint8_t t) noexcept
    {
        if (t >= 0x01U && t <= 0x03U)
        {
            return MapperKind::Mbc1;
        }
        return (t >= 0x0FU && t <= 0x13U) ? MapperKind::Mbc3 : MapperKind::RomOnly;
    }

    [[nodiscard]] std::uint8_t ReadRomAt(std::size_t offset) const noexcept
    {
        return (offset < m_rom.size()) ? m_rom[offset] : 0xFFU;
    }

    std::span<const std::uint8_t> m_rom{};
    std::span<std::uint8_t> m_sram{};
    std::size_t m_romBankCount{1U};
    std::uint32_t m_romCrc32{0U};
    MapperKind m_mapper{MapperKind::RomOnly};
    std::uint8_t m_romBankLo{1U};
    std::uint8_t m_bankHi{0U};
    std::uint8_t m_rtcSelected{0U};
    bool m_ramEnabled{false};
    bool m_mbc1RamMode{false};
    bool m_rtcLatched{false};
    std::array<std::uint8_t, 5U> m_rtcRegs{};
};

} // namespace gbx::apps::emulators
