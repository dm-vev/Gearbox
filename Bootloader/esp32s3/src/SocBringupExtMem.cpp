/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloaderEsp32S3Drivers
 * File:   SocBringupExtMem.cpp
 *
 * External memory bring-up for ESP32-S3: Flash QIO 80 MHz, Octal PSRAM OPI 80 MHz,
 * unified EXTMEM ICache/DCache geometry, and linear 8 MiB PSRAM DBus MMU mapping.
 *
 * Invariants:
 *   - Cache suspend/resume and MSPI0 clock edits execute strictly from `.iram1`.
 *   - Linear PSRAM DBus window maps entries 128..255 (`0x3C800000..0x3CFFFFFF`).
 */

#include "gbx/Bootloader/Esp32S3/Registers.hpp"
#include "gbx/Bootloader/Esp32S3/RegistersSocDma.hpp"
#include "gbx/Bootloader/Esp32S3/RomApi.hpp"
#include "gbx/Bootloader/Esp32S3/SocBringup.hpp"

#if defined(__XTENSA__)
#define GBX_IRAM_SOC_FN __attribute__((section(".iram1"), noinline))
extern "C"
{
    void Cache_Set_ICache_Mode(gbx::bootloader::u32 cacheSize, gbx::bootloader::u32 ways,
                               gbx::bootloader::u32 lineSize);
    void Cache_Set_DCache_Mode(gbx::bootloader::u32 cacheSize, gbx::bootloader::u32 ways,
                               gbx::bootloader::u32 lineSize);
    void esp_rom_spiflash_select_qio_pins(gbx::bootloader::u8 wpGpioNum,
                                          gbx::bootloader::u32 spiconfig);
    gbx::bootloader::u32 ets_efuse_get_spiconfig(void);
    void esp_rom_spiflash_wait_idle(void* legacyChip);
    extern void* rom_spiflash_legacy_data;
}
#else
#define GBX_IRAM_SOC_FN
#endif

namespace gbx::bootloader::esp32s3
{
namespace
{

ExtMemStatus g_extMemStatus{};

#if defined(__XTENSA__)
GBX_IRAM_SOC_FN bool ConfigureFlashQioPsramOpiIram(ExtMemStatus& status) noexcept
{
    const u32 iAuto = rom_Cache_Suspend_ICache();
    const u32 dAuto = rom_Cache_Suspend_DCache();

    const u32 spiConfig = ets_efuse_get_spiconfig();
    if (rom_spiflash_legacy_data != nullptr)
    {
        esp_rom_spiflash_wait_idle(rom_spiflash_legacy_data);
    }
    esp_rom_spiflash_select_qio_pins(0U, spiConfig);

    u32 spi0Ctrl = regs::ReadReg(regs::kSpi0CtrlReg);
    spi0Ctrl |=
        regs::kSpiMemCtrlFreadQio | regs::kSpiMemCtrlFreadQuad | regs::kSpiMemCtrlFastrdMode;
    regs::WriteReg(regs::kSpi0CtrlReg, spi0Ctrl);
    regs::WriteReg(regs::kSpi0ClockReg, regs::kSpiMemClockEquSysclk);

    const u32 sramCmd = regs::ReadReg(regs::kSpi0SramCmdReg);
    const bool opiActive = (sramCmd & regs::kSpiMemSramOctMask) != 0U;
    if (opiActive)
    {
        regs::WriteReg(regs::kSpi0SramClkReg, regs::kSpiMemClockEquSysclk);
        for (u32 page = 0U; page < SocBringup::kPsramMmuPageCount; ++page)
        {
            const u32 mmuIdx = SocBringup::kPsramMmuStartEntry + page;
            regs::WriteReg(regs::kExtmemMmuBase + (mmuIdx * 4U),
                           SocBringup::ComputePsramMmuEntry(page));
        }
    }

    Cache_Set_ICache_Mode(32U * 1024U, 8U, 32U);
    Cache_Set_DCache_Mode(64U * 1024U, 4U, 32U);
    regs::ClearBits(regs::kExtmemIcacheCtrl1Reg,
                    regs::kExtmemIcacheShutCore0Bus | regs::kExtmemIcacheShutCore1Bus);
    regs::ClearBits(regs::kExtmemDcacheCtrl1Reg,
                    regs::kExtmemDcacheShutCore0Bus | regs::kExtmemDcacheShutCore1Bus);
    Cache_Invalidate_ICache_All();
    Cache_Invalidate_DCache_All();
    Cache_Resume_DCache(dAuto);
    Cache_Resume_ICache(iAuto);
    __asm__ volatile("memw; isync" ::: "memory");

    status.flashQio80Mhz = (regs::ReadReg(regs::kSpi0ClockReg) & regs::kSpiMemClockEquSysclk) != 0U;
    status.psramOpi80Mhz =
        opiActive && ((regs::ReadReg(regs::kSpi0SramClkReg) & regs::kSpiMemClockEquSysclk) != 0U);
    status.icacheEnabled =
        (regs::ReadReg(regs::kExtmemIcacheCtrlReg) & regs::kExtmemCacheEnable) != 0U;
    status.dcacheEnabled =
        (regs::ReadReg(regs::kExtmemDcacheCtrlReg) & regs::kExtmemCacheEnable) != 0U;
    status.psramLinearMapped = opiActive;
    status.icacheSizeKb = 32U;
    status.dcacheSizeKb = 64U;
    status.cacheLineBytes = 32U;
    status.psramLinearBase = opiActive ? SocBringup::kPsramLinearBase : 0U;
    return status.icacheEnabled && status.dcacheEnabled;
}

[[nodiscard]] u32 CountMappedPsramBytes() noexcept
{
    u32 psramPages = 0U;
    for (u32 idx = 0U; idx < regs::kExtmemMmuEntryCount; ++idx)
    {
        const u32 entry = regs::ReadReg(regs::kExtmemMmuBase + (idx * 4U));
        const bool isValid = (entry & regs::kExtmemMmuInvalidBit) == 0U;
        const bool isSpiram = (entry & regs::kExtmemMmuSpiramBit) != 0U;
        if (isValid && isSpiram)
        {
            ++psramPages;
        }
    }
    return psramPages * SocBringup::kMmuPageBytes;
}
#endif

} // namespace

bool SocBringup::ConfigureExtMemCaches() noexcept
{
#if defined(__XTENSA__)
    const bool ok = ConfigureFlashQioPsramOpiIram(g_extMemStatus);
    g_extMemStatus.psramBytes = ProbeExternalPsramBytes();
    return ok;
#else
    g_extMemStatus = ExtMemStatus{
        true, true, true, true, true, 32U, 64U, 32U, ProbeExternalPsramBytes(), kPsramLinearBase};
    return true;
#endif
}

u32 SocBringup::ProbeExternalPsramBytes() noexcept
{
#if defined(__XTENSA__)
    const u32 dcacheCtrl = regs::ReadReg(regs::kExtmemDcacheCtrlReg);
    const u32 dcacheCtrl1 = regs::ReadReg(regs::kExtmemDcacheCtrl1Reg);
    const bool dcacheEnabled = (dcacheCtrl & regs::kExtmemCacheEnable) != 0U;
    const bool core0BusActive = (dcacheCtrl1 & regs::kExtmemDcacheShutCore0Bus) == 0U;
    if (!dcacheEnabled || !core0BusActive)
    {
        return 0U;
    }

    const u32 mappedBytes = CountMappedPsramBytes();
    return (mappedBytes > 0U) ? mappedBytes : kDefaultPsramBytes;
#else
    return g_extMemStatus.psramBytes;
#endif
}

ExtMemStatus SocBringup::ActiveExtMemStatus() noexcept
{
    return g_extMemStatus;
}

void SocBringup::SetHostMockPsramBytes(u32 bytes) noexcept
{
    g_extMemStatus.psramBytes = bytes;
}

} // namespace gbx::bootloader::esp32s3
