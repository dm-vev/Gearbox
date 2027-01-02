/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloaderEsp32S3Drivers
 * File:   SocBringupExtMem.cpp
 *
 * External memory bring-up for ESP32-S3: preserves ROM's working Flash mode/clock,
 * initializes Octal PSRAM (APS6408L) via official ROM `esp_rom_opiflash_exec_cmd`
 * in OPI DTR mode, configures safe 32 KiB ICache / 32 KiB DCache geometry, and maps
 * the linear 8 MiB PSRAM DBus MMU window (entries 128..255 -> 0x3C800000..0x3CFFFFFF).
 *
 * Invariants:
 *   - Cache writeback/suspend/resume and MSPI edits execute strictly from `.iram1`.
 *   - Never passes GPIO 0 to flash pin mux (GPIO 0 is Trackball Click on T-Deck Plus).
 *   - Preserves ROM's DIO 80 MHz Flash config on SPI0 (never forces QIO on DIO Flash).
 */

#include "gbx/Bootloader/Esp32S3/Registers.hpp"
#include "gbx/Bootloader/Esp32S3/RegistersSocDma.hpp"
#include "gbx/Bootloader/Esp32S3/RomApi.hpp"
#include "gbx/Bootloader/Esp32S3/SocBringup.hpp"

#if defined(__XTENSA__)
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#define GBX_IRAM_SOC_FN __attribute__((section(".iram1"), noinline))
extern "C"
{
    void Cache_WriteBack_All(void);
    void esp_rom_spiflash_wait_idle(void* legacyChip);
    void esp_rom_spi_set_dtr_swap_mode(int spi, bool wrSwap, bool rdSwap);
    void esp_rom_opiflash_exec_cmd(int spiNum, gbx::bootloader::u32 mode, gbx::bootloader::u32 cmd,
                                   int cmdBitLen, gbx::bootloader::u32 addr, int addrBitLen,
                                   int dummyBits, gbx::bootloader::u8* mosiData, int mosiBitLen,
                                   gbx::bootloader::u8* misoData, int misoBitLen,
                                   gbx::bootloader::u32 csMask, bool isWriteErase);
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
// Official ESP-IDF v5.3 Octal PSRAM (APS6408L) OPI DTR parameters.
inline constexpr u32 kModeOpiDtr = 7U;
inline constexpr u32 kPsramCmdSyncRead = 0x0000U;
inline constexpr u32 kPsramCmdSyncWrite = 0x8080U;
inline constexpr u32 kPsramCmdReadReg = 0x4040U;
inline constexpr u32 kPsramCmdWriteReg = 0xC0C0U;
inline constexpr int kPsramRdDummyBits = 18; // 2 * (10 - 1)
inline constexpr u32 kPsramCs1Mask = 1U << 1U;
inline constexpr u8 kPsramVendorApMem = 0x0DU;
inline constexpr u32 kSpi1Clk20Mhz = 0x00030103U;
inline constexpr u32 kSpi0SramClk40Mhz = 0x00010001U;
inline constexpr u32 kPsramRwProbePattern = 0xA55A1234U;

struct SavedSpi1Regs
{
    u32 clock;
    u32 ddr;
    u32 ctrl;
    u32 user;
    u32 user1;
    u32 user2;
    u32 misc;
};

GBX_IRAM_SOC_FN void ConfigureOctalPsramPinsIram() noexcept
{
    constexpr u32 kFunc0MaxDrv = regs::kIoMuxFunIe | (3U << regs::kIoMuxFunDrvShift);
    constexpr u32 kFunc4MaxDrv =
        (4U << regs::kIoMuxMcuSelShift) | regs::kIoMuxFunIe | (3U << regs::kIoMuxFunDrvShift);

    regs::WriteReg(regs::kIoMuxSpics1Reg, kFunc0MaxDrv);
    regs::WriteReg(regs::kIoMuxSpihdReg, kFunc0MaxDrv);
    regs::WriteReg(regs::kIoMuxSpiwpReg, kFunc0MaxDrv);
    for (u32 reg = regs::kIoMuxSpiIo4Reg; reg <= regs::kIoMuxSpiDqsReg; reg += 4U)
    {
        regs::WriteReg(reg, kFunc4MaxDrv);
    }

    const u32 dateVal = (regs::ReadReg(regs::kSpi0DateReg) & ~3U) | (1U << 4U) | 3U;
    regs::WriteReg(regs::kSpi0DateReg, dateVal);
    regs::WriteReg(regs::kSpi0SmemAcReg,
                   (1U << 0U) | (1U << 1U) | (3U << 2U) | (3U << 7U) | (2U << 25U));
    regs::ClearBits(regs::kSysconSramAce0AttrReg, 1U << 8U);
}

GBX_IRAM_SOC_FN void ConfigureMsPi0PsramPhasesIram() noexcept
{
    regs::WriteReg(regs::kSpi0Base + 0xBCU, 0U);              // SPI_MEM_SPI_SMEM_TIMING_CALI_REG(0)
    regs::ClearBits(regs::kSpi0MiscReg, regs::kSpiMemCs1Dis); // Enable SPICS1 (PSRAM) on MSPI0
    regs::WriteReg(regs::kSpi0SramClkReg, kSpi0SramClk40Mhz);
    regs::WriteReg(regs::kSpi0SramDwrCmdReg, (15U << 28U) | kPsramCmdSyncWrite);
    regs::WriteReg(regs::kSpi0SramDrdCmdReg, (15U << 28U) | kPsramCmdSyncRead);
    const u32 sctrl = (1U << 0U) | (1U << 3U) | (1U << 4U) | (1U << 5U) | (17U << 6U) |
                      (31U << 14U) | (1U << 20U) | (1U << 21U) | (7U << 22U);
    regs::WriteReg(regs::kSpi0CacheSctrlReg, sctrl);
    const u32 smemDdr = (regs::ReadReg(regs::kSpi0SmemDdrReg) & ~((1U << 2U) | (1U << 3U))) |
                        (1U << 0U) | (1U << 1U);
    regs::WriteReg(regs::kSpi0SmemDdrReg, smemDdr);
    regs::SetBits(regs::kSpi0SramCmdReg, regs::kSpiMemSramOctMask | (1U << 22U));
}

GBX_IRAM_SOC_FN bool InitOctalPsramAps6408Iram(u32& diagMr01) noexcept
{
    ConfigureOctalPsramPinsIram();

    const SavedSpi1Regs saved{
        regs::ReadReg(regs::kSpi1ClockReg), regs::ReadReg(regs::kSpi1DdrReg),
        regs::ReadReg(regs::kSpi1CtrlReg),  regs::ReadReg(regs::kSpi1UserReg),
        regs::ReadReg(regs::kSpi1User1Reg), regs::ReadReg(regs::kSpi1User2Reg),
        regs::ReadReg(regs::kSpi1MiscReg),
    };

    regs::WriteReg(regs::kSpi1ClockReg, kSpi1Clk20Mhz);
    regs::SetBits(regs::kSpi1DdrReg, 1U << 1U); // SPI_MEM_SPI_FMEM_VAR_DUMMY
    esp_rom_spi_set_dtr_swap_mode(1, false, false);

    alignas(4) u8 mr01[4]{0U, 0U, 0U, 0U};
    esp_rom_opiflash_exec_cmd(1, kModeOpiDtr, kPsramCmdReadReg, 16, 0x0U, 32, kPsramRdDummyBits,
                              nullptr, 0, mr01, 16, kPsramCs1Mask, false);
    mr01[0] = static_cast<u8>((mr01[0] & 0xC0U) | (1U << 5U) | (2U << 2U));
    esp_rom_opiflash_exec_cmd(1, kModeOpiDtr, kPsramCmdWriteReg, 16, 0x0U, 32, 0, mr01, 16, nullptr,
                              0, kPsramCs1Mask, false);
    mr01[0] = 0U;
    mr01[1] = 0U;
    esp_rom_opiflash_exec_cmd(1, kModeOpiDtr, kPsramCmdReadReg, 16, 0x0U, 32, kPsramRdDummyBits,
                              nullptr, 0, mr01, 16, kPsramCs1Mask, false);
    diagMr01 = (static_cast<u32>(mr01[1]) << 8U) | mr01[0];
    const bool vendorOk = (mr01[1] & 0x1FU) == kPsramVendorApMem;

    regs::WriteReg(regs::kSpi1DdrReg, saved.ddr);
    regs::WriteReg(regs::kSpi1ClockReg, saved.clock);
    regs::WriteReg(regs::kSpi1CtrlReg, saved.ctrl);
    regs::WriteReg(regs::kSpi1UserReg, saved.user);
    regs::WriteReg(regs::kSpi1User1Reg, saved.user1);
    regs::WriteReg(regs::kSpi1User2Reg, saved.user2);
    regs::WriteReg(regs::kSpi1MiscReg, saved.misc);

    if (!vendorOk)
    {
        return false;
    }
    ConfigureMsPi0PsramPhasesIram();
    return true;
}

GBX_IRAM_SOC_FN bool ConfigureFlashQioPsramOpiIram(ExtMemStatus& status, u32& diagMr01,
                                                   u32& diagRw) noexcept
{
    diagMr01 = 0U;
    diagRw = 0U;
    Cache_WriteBack_All();
    const u32 iAuto = rom_Cache_Suspend_ICache();
    const u32 dAuto = rom_Cache_Suspend_DCache();

    // Preserve ROM's verified DIO 80 MHz flash config untouched.
    if (rom_spiflash_legacy_data != nullptr)
    {
        esp_rom_spiflash_wait_idle(rom_spiflash_legacy_data);
    }

    bool opiActive = (regs::ReadReg(regs::kSpi0SramCmdReg) & regs::kSpiMemSramOctMask) != 0U;
    if (!opiActive)
    {
        opiActive = InitOctalPsramAps6408Iram(diagMr01);
    }
    if (opiActive)
    {
        regs::ClearBits(regs::kSpi0MiscReg, regs::kSpiMemCs1Dis);
        for (u32 page = 0U; page < SocBringup::kPsramMmuPageCount; ++page)
        {
            const u32 mmuIdx = SocBringup::kPsramMmuStartEntry + page;
            regs::WriteReg(regs::kExtmemMmuBase + (mmuIdx * 4U),
                           SocBringup::ComputePsramMmuEntry(page));
        }
    }

    // Preserve Stage-2's verified cache mode enums; only unshut buses, invalidate, and resume.
    regs::ClearBits(regs::kExtmemIcacheCtrl1Reg,
                    regs::kExtmemIcacheShutCore0Bus | regs::kExtmemIcacheShutCore1Bus);
    regs::ClearBits(regs::kExtmemDcacheCtrl1Reg,
                    regs::kExtmemDcacheShutCore0Bus | regs::kExtmemDcacheShutCore1Bus);
    Cache_Invalidate_ICache_All();
    Cache_Invalidate_DCache_All();
    Cache_Resume_DCache(dAuto);
    Cache_Resume_ICache(iAuto);
    __asm__ volatile("memw; isync" ::: "memory");

    if (opiActive)
    {
        auto* probe = reinterpret_cast<volatile u32*>(SocBringup::kPsramLinearBase);
        *probe = kPsramRwProbePattern;
        __asm__ volatile("memw" ::: "memory");
        diagRw = *probe;
        const bool rwOk = (diagRw == kPsramRwProbePattern);
        *probe = 0U;
        __asm__ volatile("memw" ::: "memory");
        opiActive = rwOk;
    }

    status.flashQio80Mhz = (regs::ReadReg(regs::kSpi0ClockReg) & regs::kSpiMemClockEquSysclk) != 0U;
    status.psramOpi80Mhz = opiActive;
    status.icacheEnabled =
        (regs::ReadReg(regs::kExtmemIcacheCtrlReg) & regs::kExtmemCacheEnable) != 0U;
    status.dcacheEnabled =
        (regs::ReadReg(regs::kExtmemDcacheCtrlReg) & regs::kExtmemCacheEnable) != 0U;
    status.psramLinearMapped = opiActive;
    status.icacheSizeKb = 32U;
    status.dcacheSizeKb = 32U;
    status.cacheLineBytes = 32U;
    status.psramLinearBase = opiActive ? SocBringup::kPsramLinearBase : 0U;
    return status.icacheEnabled && status.dcacheEnabled && opiActive;
}

[[nodiscard]] u32 CountMappedPsramBytes() noexcept
{
    for (u32 page = 0; page < SocBringup::kPsramMmuPageCount; ++page)
    {
        const u32 idx = SocBringup::kPsramMmuStartEntry + page;
        const u32 entry = regs::ReadReg(regs::kExtmemMmuBase + idx * 4U);
        if (entry != SocBringup::ComputePsramMmuEntry(page))
            return page * SocBringup::kMmuPageBytes;
    }
    return SocBringup::kDefaultPsramBytes;
}
#endif

} // namespace

bool SocBringup::ConfigureExtMemCaches() noexcept
{
#if defined(__XTENSA__)
    u32 diagMr01 = 0U;
    u32 diagRw = 0U;
    const bool ok = ConfigureFlashQioPsramOpiIram(g_extMemStatus, diagMr01, diagRw);
    g_extMemStatus.psramBytes = ProbeExternalPsramBytes();
    if (!ok)
    {
        TextBuffer<96> msg{"[PSRAM] fail mr01="};
        msg.AppendHex(diagMr01, false, true, 4);
        msg.Append(" rw=");
        msg.AppendHex(diagRw, false, true, 8);
        msg.Append(" ic=");
        msg.AppendUint(g_extMemStatus.icacheEnabled ? 1U : 0U);
        msg.Append(" dc=");
        msg.AppendUint(g_extMemStatus.dcacheEnabled ? 1U : 0U);
        HardwareBringup::Instance().LogLine(msg.View());
    }

    return ok && g_extMemStatus.psramBytes == kDefaultPsramBytes;
#else
    g_extMemStatus = ExtMemStatus{
        true, true, true, true, true, 32U, 32U, 32U, ProbeExternalPsramBytes(), kPsramLinearBase};
    g_extMemStatus.psramLinearMapped = g_extMemStatus.psramBytes == kDefaultPsramBytes;
    if (!g_extMemStatus.psramLinearMapped)
        g_extMemStatus.psramLinearBase = 0U;
    return g_extMemStatus.psramLinearMapped;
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
    return CountMappedPsramBytes();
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
