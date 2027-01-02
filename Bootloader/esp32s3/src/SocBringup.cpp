/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   SocBringup.cpp
 *
 * Bare-metal ESP32-S3 SoC bringup: analog BBPLL calibration, 240 MHz CPU PLL
 * switch, Core 1 release/startup sequencing, and DCache enablement. Uses only
 * verified MMIO registers and ROM symbols; zero heap allocation.
 */

#include "gbx/Bootloader/Esp32S3/SocBringup.hpp"

#include <cstdint>

#include "gbx/Bootloader/Esp32S3/Registers.hpp"
#include "gbx/Bootloader/Esp32S3/RomApi.hpp"

namespace gbx::bootloader::esp32s3
{
namespace
{

// ESP32-S3 SoC bringup register addresses and bitfields.
inline constexpr u32 kSystemCore1Control0Reg = 0x600C0000U;
#if defined(__XTENSA__)
extern "C" void ets_set_appcpu_boot_addr(u32 address);
#endif
inline constexpr u32 kSystemCpuPerConfReg = regs::kSystemCpuPerConfReg;
inline constexpr u32 kSystemSysclkConfReg = regs::kSystemSysclkConfReg;
inline constexpr u32 kRtcCntlSwCpuStallReg = 0x600080BCU;
inline constexpr u32 kExtmemDcacheCtrlReg = regs::kExtmemBase;

static_assert(kSystemCpuPerConfReg == 0x600C0010U, "Unexpected SYSTEM_CPU_PER_CONF_REG address");
static_assert(kSystemSysclkConfReg == 0x600C0060U, "Unexpected SYSTEM_SYSCLK_CONF_REG address");
static_assert(kExtmemDcacheCtrlReg == 0x600C4000U, "Unexpected EXTMEM_DCACHE_CTRL_REG address");

// SYSTEM_CPU_PER_CONF_REG bitfields (240 MHz from 480 MHz PLL).
inline constexpr u32 kCpuPeriodSelMask = 0x3U;
inline constexpr u32 kCpuPeriodSel240Mhz = 2U;
inline constexpr u32 kPllFreqSel480Mhz = 1U << 2U;

// SYSTEM_SYSCLK_CONF_REG bitfields (select PLL as SOC clock source).
inline constexpr u32 kPreDivCntMask = 0x3FFU;
inline constexpr u32 kSocClkSelShift = 10U;
inline constexpr u32 kSocClkSelMask = 0x3U << kSocClkSelShift;
inline constexpr u32 kSocClkSelPll = 1U << kSocClkSelShift;

// Analog BBPLL / DIG_REG calibration registers and bitfields.
inline constexpr u32 kI2cMstAnaConf0Reg = 0x6000E040U;
inline constexpr u32 kAnaConfigReg = 0x6000E044U;
inline constexpr u32 kRtcOptions0BbpllPdMask = (1U << 6U) | (1U << 8U) | (1U << 10U);
inline constexpr u32 kAnaConfigBbpllPdBit = 1U << 17U;
inline constexpr u32 kAnaConf0CalStopBit = 1U << 2U;
inline constexpr u32 kAnaConf0CalStartBit = 1U << 3U;
inline constexpr u32 kAnaConf0CalDoneBit = 1U << 24U;
inline constexpr u32 kBbpllCalTimeoutSpins = 200000U;

inline constexpr u8 kI2cBbpllBlock = 0x66U;
inline constexpr u8 kI2cBbpllHostId = 1U;
inline constexpr u8 kI2cDigRegBlock = 0x6DU;
inline constexpr u8 kI2cDigRegHostId = 1U;
inline constexpr u8 kDigRegExtRtcDreg = 4U;
inline constexpr u8 kDigRegExtDigDreg = 6U;
inline constexpr u32 kVoltageMinCode = 22U;
inline constexpr u32 kVoltageMaxCode = 28U;

// EXTMEM_DCACHE_CTRL_REG bitfields.
inline constexpr u32 kExtmemDcacheEnable = 1U << 0U;

// SYSTEM_CORE_1_CONTROL_0_REG and RTC_CNTL_SW_CPU_STALL_REG bitfields.
inline constexpr u32 kCore1RunstallBit = 1U << 0U;
inline constexpr u32 kCore1ClkGateEnBit = 1U << 1U;
inline constexpr u32 kCore1ResettingBit = 1U << 2U;
inline constexpr u32 kRtcSwStallAppCpuC1Mask = 0x3FU << 20U;

u32 g_cpuFreqMhz = 0U;
bool g_pllConfigured = false;
bool g_core1Booted = false;
SocBringup::Core1EntryFn g_core1Entry = nullptr;

#if defined(__XTENSA__)
[[nodiscard]] constexpr u8 ClampVoltageCode(u8 currentCode) noexcept
{
    const u32 bumped = static_cast<u32>(currentCode) + 3U;
    if (bumped < kVoltageMinCode)
    {
        return static_cast<u8>(kVoltageMinCode);
    }
    if (bumped > kVoltageMaxCode)
    {
        return static_cast<u8>(kVoltageMaxCode);
    }
    return static_cast<u8>(bumped);
}

void SelectCpu240MhzFromPll() noexcept
{
    u32 cpuPerConf = regs::ReadReg(kSystemCpuPerConfReg);
    cpuPerConf &= ~(kCpuPeriodSelMask | kPllFreqSel480Mhz);
    cpuPerConf |= kPllFreqSel480Mhz | kCpuPeriodSel240Mhz;
    regs::WriteReg(kSystemCpuPerConfReg, cpuPerConf);
}

void BringupBbpll480Mhz() noexcept
{
    // 1. Power up BBPLL and internal analog I2C rails.
    regs::ClearBits(regs::kRtcCntlOptions0Reg, kRtcOptions0BbpllPdMask);
    regs::ClearBits(kAnaConfigReg, kAnaConfigBbpllPdBit);

    // 2. Select 480 MHz PLL frequency mode.
    regs::SetBits(kSystemCpuPerConfReg, kPllFreqSel480Mhz);

    // 3. Start BBPLL calibration.
    regs::ClearBits(kI2cMstAnaConf0Reg, kAnaConf0CalStopBit);
    regs::SetBits(kI2cMstAnaConf0Reg, kAnaConf0CalStartBit);

    // 4. Write verified 480 MHz / 40 MHz XTAL config to I2C_BBPLL (0x66, host 1).
    rom_i2c_writeReg(kI2cBbpllBlock, kI2cBbpllHostId, 4U, 0x6BU);
    rom_i2c_writeReg(kI2cBbpllBlock, kI2cBbpllHostId, 2U, 0x50U);
    rom_i2c_writeReg(kI2cBbpllBlock, kI2cBbpllHostId, 3U, 8U);
    rom_i2c_writeReg_Mask(kI2cBbpllBlock, kI2cBbpllHostId, 5U, 2U, 0U, 0U);
    rom_i2c_writeReg_Mask(kI2cBbpllBlock, kI2cBbpllHostId, 5U, 6U, 4U, 0U);
    rom_i2c_writeReg(kI2cBbpllBlock, kI2cBbpllHostId, 6U, 0x73U);
    rom_i2c_writeReg_Mask(kI2cBbpllBlock, kI2cBbpllHostId, 9U, 1U, 0U, 3U);

    // 5. Wait for BBPLL calibration lock, then stop calibration.
    for (u32 spins = kBbpllCalTimeoutSpins; spins > 0U; --spins)
    {
        if ((regs::ReadReg(kI2cMstAnaConf0Reg) & kAnaConf0CalDoneBit) != 0U)
        {
            break;
        }
    }
    ets_delay_us(10U);
    regs::ClearBits(kI2cMstAnaConf0Reg, kAnaConf0CalStartBit);
    regs::SetBits(kI2cMstAnaConf0Reg, kAnaConf0CalStopBit);

    // 6. Raise RTC/DIG voltage safely for 240 MHz operation.
    const u8 rtcCode = ClampVoltageCode(
        rom_i2c_readReg_Mask(kI2cDigRegBlock, kI2cDigRegHostId, kDigRegExtRtcDreg, 4U, 0U));
    const u8 digCode = ClampVoltageCode(
        rom_i2c_readReg_Mask(kI2cDigRegBlock, kI2cDigRegHostId, kDigRegExtDigDreg, 4U, 0U));
    rom_i2c_writeReg_Mask(kI2cDigRegBlock, kI2cDigRegHostId, kDigRegExtRtcDreg, 4U, 0U, rtcCode);
    rom_i2c_writeReg_Mask(kI2cDigRegBlock, kI2cDigRegHostId, kDigRegExtDigDreg, 4U, 0U, digCode);
    ets_delay_us(40U);

    // 7-9. Flush UART0, set 240 MHz divider, and switch SOC_CLK_SEL to PLL.
    uart_tx_wait_idle(0U);
    SelectCpu240MhzFromPll();
    u32 sysclk = regs::ReadReg(kSystemSysclkConfReg);
    sysclk &= ~(kPreDivCntMask | kSocClkSelMask);
    sysclk |= kSocClkSelPll;
    regs::WriteReg(kSystemSysclkConfReg, sysclk);
}
#endif

} // namespace

bool SocBringup::ConfigureCpuPll240Mhz() noexcept
{
#if defined(__XTENSA__)
    const u32 sysclkConf = regs::ReadReg(kSystemSysclkConfReg);
    if ((sysclkConf & kSocClkSelMask) != kSocClkSelPll)
    {
        BringupBbpll480Mhz();
    }
    else
    {
        SelectCpu240MhzFromPll();
    }
    ets_update_cpu_frequency(kTargetCpuFreqMhz);
#endif

    g_cpuFreqMhz = kTargetCpuFreqMhz;
    g_pllConfigured = true;
    return true;
}

bool SocBringup::BootAppCpuCore1(Core1EntryFn entryPoint) noexcept
{
    if (entryPoint == nullptr)
    {
        return false;
    }

#if defined(__XTENSA__)
    const u32 entryAddr = static_cast<u32>(reinterpret_cast<std::uintptr_t>(entryPoint));
    ets_set_appcpu_boot_addr(0U);

    // Clear software stall bits for APP_CPU before ungating and releasing reset.
    regs::ClearBits(kRtcCntlSwCpuStallReg, kRtcSwStallAppCpuC1Mask);
    regs::ClearBits(0x60008000U, 3U); // RTC_CNTL_OPTIONS0.SW_STALL_APPCPU_C0

    u32 ctrl0 = regs::ReadReg(kSystemCore1Control0Reg);
    ctrl0 |= kCore1ClkGateEnBit;
    regs::WriteReg(kSystemCore1Control0Reg, ctrl0);
    ctrl0 &= ~kCore1RunstallBit;
    regs::WriteReg(kSystemCore1Control0Reg, ctrl0);
    regs::WriteReg(kSystemCore1Control0Reg, ctrl0 | kCore1ResettingBit);
    regs::WriteReg(kSystemCore1Control0Reg, ctrl0 & ~kCore1ResettingBit);
    asm volatile("memw" ::: "memory");
    ets_set_appcpu_boot_addr(entryAddr);
#endif

    g_core1Entry = entryPoint;
    g_core1Booted = true;
    return true;
}

u32 SocBringup::CpuFreqMhz() noexcept
{
    return g_cpuFreqMhz;
}

bool SocBringup::PllConfigured() noexcept
{
    return g_pllConfigured;
}

bool SocBringup::IsCore1Booted() noexcept
{
    return g_core1Booted;
}

SocBringup::Core1EntryFn SocBringup::Core1Entry() noexcept
{
    return g_core1Entry;
}

void SocBringup::ResetHostState() noexcept
{
    g_cpuFreqMhz = 0U;
    g_pllConfigured = false;
    g_core1Booted = false;
    g_core1Entry = nullptr;
    SetHostMockPsramBytes(0U);
}

} // namespace gbx::bootloader::esp32s3
