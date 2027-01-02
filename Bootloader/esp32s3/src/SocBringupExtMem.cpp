/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloaderEsp32S3Drivers
 * File:   SocBringupExtMem.cpp
 *
 * External memory bring-up for ESP32-S3: safe Flash QIO 80 MHz clock/mode setup,
 * Octal PSRAM (APS6408L) OPI initialization over MSPI1/MSPI0, safe 32 KiB ICache /
 * 32 KiB DCache geometry (never overlapping ROM globals at 0x3FCEFFAC..0x3FCEFFE8),
 * and linear 8 MiB PSRAM DBus MMU mapping (entries 128..255 -> 0x3C800000..0x3CFFFFFF).
 *
 * Invariants:
 *   - Cache writeback/suspend/resume and MSPI edits execute strictly from `.iram1`.
 *   - Never passes GPIO 0 to flash pin mux (GPIO 0 is Trackball Click on T-Deck Plus).
 *   - Uses verified ESP32-S3 EXTMEM MMU bits: bit 14 = INVALID, bit 15 = SPIRAM.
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
    void Cache_WriteBack_All(void);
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
// MSPI1/MSPI0 user-command & Octal PSRAM (APS6408L) constants.
inline constexpr u32 kSpi1CmdUsr = 1U << 18U;
inline constexpr u32 kSpi1UserUsrCmd = 1U << 31U;
inline constexpr u32 kSpi1UserUsrMosi = 1U << 27U;
inline constexpr u32 kSpi1UserUsrMiso = 1U << 28U;
inline constexpr u32 kSpi1UserUsrAddr = 1U << 30U;
inline constexpr u32 kSpi1UserUsrDummy = 1U << 29U;
inline constexpr u32 kSpi1User2CmdBitLenShift = 28U;
inline constexpr u32 kSpi1User1AddrBitLenShift = 26U;
inline constexpr u32 kSpi1MiscCs0Dis = 1U << 0U;
inline constexpr u32 kSpi1MiscCs1Dis = 1U << 1U;
inline constexpr u32 kSpi1WaitLimit = 100000U;

// APS6408L OPI opcodes & MR addresses.
inline constexpr u16 kPsramCmdSyncRead = 0x0000U;
inline constexpr u16 kPsramCmdSyncWrite = 0x8080U;
inline constexpr u16 kPsramCmdReadReg = 0x4040U;
inline constexpr u16 kPsramCmdWriteReg = 0xC0C0U;
inline constexpr u16 kPsramCmdReset = 0xFFFFU;
inline constexpr u32 kPsramMr0Addr = 0x00U;
inline constexpr u32 kPsramMr4Addr = 0x04U;
inline constexpr u32 kPsramMr8Addr = 0x08U;
inline constexpr u32 kPsramMr0DefaultVal = 0x20U; // Variable latency, drive strength 1/4, LT=0.
inline constexpr u32 kPsramMr4DefaultVal = 0x00U; // Standard refresh, fast refresh off.
inline constexpr u32 kPsramMr8DefaultVal = 0x40U; // X16/X8 OPI wrap-16 burst disable.

// SPI0 DDR & SRAM cache control flags (ESP32-S3 TRM).
inline constexpr u32 kSpi0SramCmdOpiReadEn = 1U << 12U;
inline constexpr u32 kSpi0SramCmdOpiWriteEn = 1U << 13U;
inline constexpr u32 kSpi0SramCmdOctAddrEn = 1U << 14U;
inline constexpr u32 kSpi0SramCmdOctCmdEn = 1U << 15U;
inline constexpr u32 kSpi0SramCmdDummyCycleShift = 2U;
inline constexpr u32 kSpi0SramCmdAddrBitLenShift = 22U;
inline constexpr u32 kSpi0SramCmdBitLenShift = 28U;
inline constexpr u32 kSpi0DdrSmemDdrEn = 1U << 0U;
inline constexpr u32 kSpi0DdrSmemVarDummy = 1U << 1U;
inline constexpr u32 kSpi0DdrSmemDqsLoop = 1U << 5U;

GBX_IRAM_SOC_FN void WaitSpi1Idle() noexcept
{
    for (u32 spins = kSpi1WaitLimit;
         spins > 0U && (regs::ReadReg(regs::kSpi1CmdReg) & kSpi1CmdUsr) != 0U; --spins)
    {
    }
}

GBX_IRAM_SOC_FN u32 ExecPsramSpi1Cmd(u16 cmd, u32 addr, u8 addrBits, u8 dummyCycles,
                                     const u32* txData, u8 txBits, u8 rxBits) noexcept
{
    // Select CS1 (PSRAM) only; keep CS0 (Flash) deasserted.
    const u32 savedMisc = regs::ReadReg(regs::kSpi1MiscReg);
    regs::WriteReg(regs::kSpi1MiscReg, (savedMisc | kSpi1MiscCs0Dis) & ~kSpi1MiscCs1Dis);

    u32 user = kSpi1UserUsrCmd;
    if (addrBits > 0U)
    {
        user |= kSpi1UserUsrAddr;
        regs::WriteReg(regs::kSpi1AddrReg, addr);
    }
    if (dummyCycles > 0U)
    {
        user |= kSpi1UserUsrDummy;
    }
    if (txBits > 0U && txData != nullptr)
    {
        user |= kSpi1UserUsrMosi;
        regs::WriteReg(regs::kSpi1W0Reg, *txData);
        regs::WriteReg(regs::kSpi1MosiDlenReg, static_cast<u32>(txBits - 1U));
    }
    if (rxBits > 0U)
    {
        user |= kSpi1UserUsrMiso;
        regs::WriteReg(regs::kSpi1MisoDlenReg, static_cast<u32>(rxBits - 1U));
    }

    const u32 u1Addr =
        (addrBits > 0U) ? (static_cast<u32>(addrBits - 1U) << kSpi1User1AddrBitLenShift) : 0U;
    const u32 u1Dummy = (dummyCycles > 0U) ? static_cast<u32>(dummyCycles - 1U) : 0U;
    regs::WriteReg(regs::kSpi1UserReg, user);
    regs::WriteReg(regs::kSpi1User1Reg, u1Addr | u1Dummy);
    regs::WriteReg(regs::kSpi1User2Reg, (15U << kSpi1User2CmdBitLenShift) | cmd);
    regs::WriteReg(regs::kSpi1CmdReg, kSpi1CmdUsr);
    WaitSpi1Idle();
    if ((regs::ReadReg(regs::kSpi1CmdReg) & kSpi1CmdUsr) != 0U)
    {
        regs::WriteReg(regs::kSpi1MiscReg, savedMisc);
        return UINT32_MAX;
    }

    const u32 rxVal = (rxBits > 0U) ? regs::ReadReg(regs::kSpi1W0Reg) : 0U;
    regs::WriteReg(regs::kSpi1MiscReg, savedMisc);
    return rxVal;
}

GBX_IRAM_SOC_FN bool InitOctalPsramAps6408Iram() noexcept
{
    // Issue APS6408L global reset and allow tRST recovery.
    if (ExecPsramSpi1Cmd(kPsramCmdReset, 0U, 0U, 0U, nullptr, 0U, 0U) != 0)
        return false;
    ets_delay_us(50U);

    // Probe MR0/MR1/MR2 identification registers to confirm OPI PSRAM responds on CS1.
    const u32 mr0Probe =
        ExecPsramSpi1Cmd(kPsramCmdReadReg, kPsramMr0Addr, 32U, 6U, nullptr, 0U, 16U);
    if (mr0Probe == 0U || (mr0Probe & 0xFFFFU) == 0xFFFFU)
    {
        return false;
    }

    // Program MR0 (latency/drive), MR4 (refresh), and MR8 (OPI burst) before enabling MSPI0 cache.
    const u32 mr0Val = kPsramMr0DefaultVal;
    const u32 mr4Val = kPsramMr4DefaultVal;
    const u32 mr8Val = kPsramMr8DefaultVal;
    if (ExecPsramSpi1Cmd(kPsramCmdWriteReg, kPsramMr0Addr, 32U, 0U, &mr0Val, 16U, 0U) != 0)
        return false;
    if (ExecPsramSpi1Cmd(kPsramCmdWriteReg, kPsramMr4Addr, 32U, 0U, &mr4Val, 16U, 0U) != 0)
        return false;
    if (ExecPsramSpi1Cmd(kPsramCmdWriteReg, kPsramMr8Addr, 32U, 0U, &mr8Val, 16U, 0U) != 0)
        return false;

    // Configure MSPI0 cache SRAM channel for 80 MHz Octal DDR reads/writes.
    const u32 sramCmd = kSpi0SramCmdOpiReadEn | kSpi0SramCmdOpiWriteEn | kSpi0SramCmdOctAddrEn |
                        kSpi0SramCmdOctCmdEn | (5U << kSpi0SramCmdDummyCycleShift) |
                        (31U << kSpi0SramCmdAddrBitLenShift) | (15U << kSpi0SramCmdBitLenShift);
    regs::WriteReg(regs::kSpi0SramCmdReg, sramCmd);
    regs::WriteReg(regs::kSpi0SramDrdCmdReg, kPsramCmdSyncRead);
    regs::WriteReg(regs::kSpi0SramDwrCmdReg, kPsramCmdSyncWrite);
    regs::WriteReg(regs::kSpi0SramClkReg, regs::kSpiMemClockEquSysclk);
    regs::SetBits(regs::kSpi0DdrReg,
                  kSpi0DdrSmemDdrEn | kSpi0DdrSmemVarDummy | kSpi0DdrSmemDqsLoop);
    return true;
}

GBX_IRAM_SOC_FN bool ConfigureFlashQioPsramOpiIram(ExtMemStatus& status) noexcept
{
    // Flush dirty DCache lines BEFORE suspending cache to prevent data loss.
    Cache_WriteBack_All();
    const u32 iAuto = rom_Cache_Suspend_ICache();
    const u32 dAuto = rom_Cache_Suspend_DCache();

    // Preserve ROM's verified flash pin mux (never touch GPIO 0 / Trackball Click!).
    if (rom_spiflash_legacy_data != nullptr)
    {
        esp_rom_spiflash_wait_idle(rom_spiflash_legacy_data);
    }
    u32 spi0Ctrl = regs::ReadReg(regs::kSpi0CtrlReg);
    spi0Ctrl |=
        regs::kSpiMemCtrlFreadQio | regs::kSpiMemCtrlFreadQuad | regs::kSpiMemCtrlFastrdMode;
    regs::WriteReg(regs::kSpi0CtrlReg, spi0Ctrl);
    regs::WriteReg(regs::kSpi0ClockReg, regs::kSpiMemClockEquSysclk);

    // Initialize Octal PSRAM (APS6408L) if not already active in MSPI0 SRAM_CMD_REG.
    bool opiActive = (regs::ReadReg(regs::kSpi0SramCmdReg) & regs::kSpiMemSramOctMask) != 0U;
    if (!opiActive)
    {
        opiActive = InitOctalPsramAps6408Iram();
    }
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

    // Safe 32 KiB ICache + 32 KiB DCache geometry (avoids ROM globals at 0x3FCEFFAC..0x3FCEFFE8).
    Cache_Set_ICache_Mode(32U * 1024U, 8U, 32U);
    Cache_Set_DCache_Mode(32U * 1024U, 4U, 32U);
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
    status.dcacheSizeKb = 32U;
    status.cacheLineBytes = 32U;
    status.psramLinearBase = opiActive ? SocBringup::kPsramLinearBase : 0U;
    return status.icacheEnabled && status.dcacheEnabled && status.psramOpi80Mhz &&
           status.psramLinearMapped;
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
    const bool ok = ConfigureFlashQioPsramOpiIram(g_extMemStatus);
    g_extMemStatus.psramBytes = ProbeExternalPsramBytes();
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
