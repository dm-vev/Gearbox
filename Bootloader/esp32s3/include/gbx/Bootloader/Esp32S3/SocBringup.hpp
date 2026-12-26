/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloaderEsp32S3Drivers
 * File:   SocBringup.hpp
 *
 * Early ESP32-S3 SoC bring-up interface: BBPLL 480 MHz / CPU 240 MHz clock scaling,
 * Flash QIO & Octal PSRAM OPI 80 MHz cache setup, linear 8 MiB PSRAM DBus MMU mapping,
 * PSRAM size probing, and APP_CPU (Core 1) release.
 *
 * Invariants:
 *   - Zero external RTOS or OS runtime dependencies; freestanding C++20.
 *   - Linear PSRAM DBus window maps MMU entries 128..255 (0x3C800000..0x3CFFFFFF)
 *     so Kernel IROM/DROM and World1 XIP windows never collide.
 *   - Pure math helpers and host mock state enable deterministic ASan/UBSan testing.
 */

#pragma once

#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader::esp32s3
{

/// @brief Computed analog BBPLL divider parameters for 480 MHz operation from a 40 MHz crystal.
struct BbpllConfig
{
    u8 divRef{0U};         ///< Reference divider (`I2C_BBPLL_OC_REF_DIV`).
    u8 div70{8U};          ///< Feedback divider (`I2C_BBPLL_OC_DIV_7_0`).
    u8 modeHf{0x6BU};      ///< High-frequency mode byte (`reg 4`).
    u8 reg2{0x50U};        ///< Verified charge-pump / reference control (`reg 2`).
    u16 targetPllMhz{480}; ///< Nominal locked PLL output frequency (MHz).
    bool valid{false};     ///< True if the requested XTAL frequency is supported.
};

/// @brief Snapshot of external memory clock, cache geometry, and linear PSRAM MMU mapping state.
struct ExtMemStatus
{
    bool flashQio80Mhz{false};     ///< True when SPI0 flash read clock equals 80 MHz.
    bool psramOpi80Mhz{false};     ///< True when Octal PSRAM runs at 80 MHz OPI.
    bool icacheEnabled{false};     ///< True when EXTMEM ICache is enabled.
    bool dcacheEnabled{false};     ///< True when EXTMEM DCache is enabled.
    bool psramLinearMapped{false}; ///< True when entries 128..255 map linear PSRAM.
    u16 icacheSizeKb{32U};         ///< Configured ICache size in KiB.
    u16 dcacheSizeKb{64U};         ///< Configured DCache size in KiB.
    u8 cacheLineBytes{32U};        ///< Shared cache line width in bytes.
    u32 psramBytes{0U};            ///< Detected external PSRAM capacity in bytes.
    u32 psramLinearBase{0U};       ///< Virtual DBus base address (`0x3C800000` when mapped).
};

/// @brief Bare-metal ESP32-S3 clock, cache, PSRAM, and secondary-core bring-up controller.
class SocBringup
{
public:
    using Core1EntryFn = void (*)() noexcept;

    static constexpr u32 kTargetCpuFreqMhz = 240U;
    static constexpr u32 kBbpllFreqMhz = 480U;
    static constexpr u32 kXtalFreqMhz = 40U;
    static constexpr u32 kDefaultPsramBytes = 8U * 1024U * 1024U;
    static constexpr u32 kMmuPageBytes = 64U * 1024U;
    static constexpr u32 kPsramLinearBase = 0x3C800000U;
    static constexpr u32 kPsramMmuStartEntry = 128U;
    static constexpr u32 kPsramMmuPageCount = 128U;

    /// @brief Computes verified 480 MHz BBPLL settings from the board crystal frequency.
    [[nodiscard]] static constexpr BbpllConfig ComputeBbpll480Config(u32 xtalMhz) noexcept
    {
        if (xtalMhz != kXtalFreqMhz)
        {
            return {};
        }
        return BbpllConfig{0U, 8U, 0x6BU, 0x50U, 480U, true};
    }

    /// @brief Encodes an EXTMEM unified MMU entry mapping one 64 KiB PSRAM page.
    ///        Verified ESP32-S3 silicon bits: bit 14 = INVALID (0=valid), bit 15 = SPIRAM
    ///        (1=PSRAM).
    [[nodiscard]] static constexpr u32 ComputePsramMmuEntry(u32 psramPageIdx) noexcept
    {
        if (psramPageIdx >= kPsramMmuPageCount)
        {
            return 1U << 14U; // EXTMEM_MMU_INVALID (0x4000)
        }
        return (1U << 15U) | psramPageIdx; // SOC_MMU_ACCESS_SPIRAM (0x8000) | page index
    }

    /// @brief Brings up BBPLL 480 MHz (if needed), bumps DIG_REG safely, and sets CPU to 240 MHz.
    [[nodiscard]] static bool ConfigureCpuPll240Mhz() noexcept;

    /// @brief Configures Flash QIO 80 MHz, Octal PSRAM OPI 80 MHz, ICache/DCache, and linear
    ///        8 MiB PSRAM DBus window (`0x3C800000..0x3CFFFFFF`, MMU entries 128..255).
    [[nodiscard]] static bool ConfigureExtMemCaches() noexcept;

    /// @brief Probes active external Octal PSRAM size in bytes (mockable on Host).
    [[nodiscard]] static u32 ProbeExternalPsramBytes() noexcept;

    /// @brief Releases APP_CPU (Core 1) starting at `entryPoint`; rejects `nullptr`.
    [[nodiscard]] static bool BootAppCpuCore1(Core1EntryFn entryPoint) noexcept;

    [[nodiscard]] static u32 CpuFreqMhz() noexcept;
    [[nodiscard]] static bool PllConfigured() noexcept;
    [[nodiscard]] static bool IsCore1Booted() noexcept;
    [[nodiscard]] static Core1EntryFn Core1Entry() noexcept;
    [[nodiscard]] static ExtMemStatus ActiveExtMemStatus() noexcept;

    static void SetHostMockPsramBytes(u32 bytes) noexcept;
    static void ResetHostState() noexcept;
};

} // namespace gbx::bootloader::esp32s3
