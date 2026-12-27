/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloaderEsp32S3Drivers
 * File:   PowerControlEsp32S3.cpp
 *
 * Implements peripheral clock gating, DFS transitions, and real hardware
 * RTC Light Sleep (GPIO + RTC timer wake, pad hold, WDT pause/restore).
 */

#include "gbx/Bootloader/Esp32S3/PowerControlEsp32S3.hpp"

#include "gbx/Bootloader/Esp32S3/BoardConfig.hpp"
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/RegistersPower.hpp"
#include "gbx/Bootloader/Esp32S3/RegistersSocDma.hpp"
#include "gbx/Bootloader/Esp32S3/RomApi.hpp"

namespace gbx::bootloader::esp32s3
{
namespace
{

namespace r = regs;

inline constexpr u8 kMaxGpio = 49U, kDigPadHoldOffset = 22U;
inline constexpr u32 kUnusedClkMask0 =
    r::kSystemI2s0ClkEn | r::kSystemUart1ClkEn | r::kSystemUhci0ClkEn | r::kSystemRmtClkEn |
    r::kSystemPcntClkEn | r::kSystemLedcClkEn | r::kSystemUhci1ClkEn | r::kSystemSpi3ClkEn |
    r::kSystemMcpwm0ClkEn | r::kSystemI2cExt1ClkEn | r::kSystemTwaiClkEn | r::kSystemMcpwm1ClkEn |
    r::kSystemI2s1ClkEn | r::kSystemApbSaradcClkEn;
inline constexpr u32 kUnusedClkMask1 =
    r::kSystemSdioHostClkEn | r::kSystemLcdCamClkEn | r::kSystemUart2ClkEn;
constinit PowerControlEsp32S3 g_powerControl{};

[[nodiscard]] constexpr u32 CpuPeriodFieldFor(CpuFreqProfileMhz profile) noexcept
{
    return (profile == CpuFreqProfileMhz::Pll240)
               ? r::kSystemCpuPeriodSel240Mhz
               : ((profile == CpuFreqProfileMhz::Pll160) ? r::kSystemCpuPeriodSel160Mhz
                                                         : r::kSystemCpuPeriodSel80Mhz);
}

} // namespace

PowerControlEsp32S3& PowerControlEsp32S3::Instance() noexcept
{
    return g_powerControl;
}

DfsClockPlan PowerControlEsp32S3::ComputeDfsClockPlan(CpuFreqProfileMhz requested, bool pllLocked,
                                                      bool highSpeedExtMemActive) noexcept
{
    if (!pllLocked)
    {
        const bool ok = (requested == CpuFreqProfileMhz::Xtal40);
        return DfsClockPlan{CpuFreqProfileMhz::Xtal40, 0U, 40U, 40U, false, ok};
    }
    if (requested == CpuFreqProfileMhz::Xtal40 && !highSpeedExtMemActive)
    {
        return DfsClockPlan{CpuFreqProfileMhz::Xtal40, 0U, 40U, 40U, false, true};
    }
    const CpuFreqProfileMhz hwProfile =
        (requested == CpuFreqProfileMhz::Xtal40) ? CpuFreqProfileMhz::Pll80 : requested;
    return DfsClockPlan{
        hwProfile, CpuPeriodFieldFor(hwProfile), static_cast<u32>(hwProfile), 80U, true, true};
}

LightSleepWakeConfig PowerControlEsp32S3::BuildLightSleepWakeConfig(
    u32 durationMs, u64 wakeGpioLowMask, u64 wakeGpioHighMask, bool holdPeripheralRail) noexcept
{
    LightSleepWakeConfig cfg{};
    cfg.effectiveLowMask = wakeGpioLowMask;
    cfg.effectiveHighMask = wakeGpioHighMask;
    if ((cfg.effectiveLowMask | cfg.effectiveHighMask) != 0ULL)
    {
        cfg.wakeupEnableMask |= r::kRtcWakeGpio;
    }
    if (durationMs > 0U)
    {
        cfg.wakeupEnableMask |= r::kRtcWakeTimer;
        cfg.rtcSleepTicks = static_cast<u64>(durationMs) * kRtcSlowTicksPerMs;
    }
    if (holdPeripheralRail)
    {
        cfg.rtcPadHoldMask =
            (1U << r::kPinPowerOn) | (1U << r::kPinLoraCs) | (1U << r::kPinDisplayCs);
        cfg.digPadHoldMask = 1U << (r::kPinMicroSdCs - kDigPadHoldOffset);
    }
    return cfg;
}

void PowerControlEsp32S3::SetClockGate(bool bank1, u32 bit, bool enabled) noexcept
{
    const u32 clkReg = bank1 ? r::kSystemPeripClkEn1Reg : r::kSystemPeripClkEn0Reg;
    const u32 rstReg = bank1 ? r::kSystemPeripRstEn1Reg : r::kSystemPeripRstEn0Reg;
    u32& gatedMask = bank1 ? m_stats.gatedPeripheralMask1 : m_stats.gatedPeripheralMask0;
    if (enabled)
    {
#if defined(__XTENSA__)
        r::SetBits(clkReg, bit);
        r::ClearBits(rstReg, bit);
#endif
        gatedMask &= ~bit;
    }
    else
    {
#if defined(__XTENSA__)
        r::ClearBits(clkReg, bit);
#endif
        gatedMask |= bit;
    }
    (void)clkReg;
    (void)rstReg;
}

void PowerControlEsp32S3::GateUnusedPeripherals() noexcept
{
#if defined(__XTENSA__)
    r::ClearBits(r::kSystemPeripClkEn0Reg, kUnusedClkMask0);
    r::ClearBits(r::kSystemPeripClkEn1Reg, kUnusedClkMask1);
#endif
    m_stats.gatedPeripheralMask0 |= kUnusedClkMask0;
    m_stats.gatedPeripheralMask1 |= kUnusedClkMask1;
}

bool PowerControlEsp32S3::SetCpuFrequency(CpuFreqProfileMhz profile) noexcept
{
#if defined(__XTENSA__)
    if (!m_pllChecked || !m_pllAvailableAtBoot)
    {
        const u32 sysclk = r::ReadReg(r::kSystemSysclkConfReg);
        m_pllAvailableAtBoot = (sysclk & r::kSystemSocClkSelMask) == r::kSystemSocClkSelPll;
        m_pllChecked = true;
    }
    const DfsClockPlan plan = ComputeDfsClockPlan(profile, m_pllAvailableAtBoot, true);
    if (!plan.valid)
    {
        return false;
    }
    u32 cfg = r::ReadReg(r::kSystemCpuPerConfReg);
    cfg &= ~(r::kSystemCpuPeriodSelMask | r::kSystemPllFreqSel480Mhz);
    r::WriteReg(r::kSystemCpuPerConfReg, cfg | r::kSystemPllFreqSel480Mhz | plan.cpuPeriodField);
    __asm__ volatile("memw; isync" ::: "memory");
    ets_update_cpu_frequency(plan.cpuFreqMhz);
#endif
    if (profile != m_currentFreq)
    {
        ++m_stats.dfsTransitions;
    }
    m_currentFreq = profile;
    return true;
}

void PowerControlEsp32S3::ArmRtcSleepTimer([[maybe_unused]] u64 sleepTicks) noexcept
{
#if defined(__XTENSA__)
    r::SetBits(r::kRtcCntlTimeUpdateReg, r::kRtcCntlTimeUpdate);
    const u32 lo = r::ReadReg(r::kRtcCntlTimeLow0Reg);
    const u32 hi = r::ReadReg(r::kRtcCntlTimeHigh0Reg) & r::kRtcCntlTimeHighMask;
    const u64 target = ((static_cast<u64>(hi) << 32U) | lo) + sleepTicks;
    r::WriteReg(r::kRtcCntlSlpTimer0Reg, static_cast<u32>(target & 0xFFFFFFFFULL));
    r::WriteReg(r::kRtcCntlSlpTimer1Reg,
                static_cast<u32>((target >> 32U) & r::kRtcCntlSlpValHiMask) |
                    r::kRtcCntlMainTimerAlarmEn);
#endif
}

void PowerControlEsp32S3::DisarmRtcSleepTimer() noexcept
{
#if defined(__XTENSA__)
    r::ClearBits(r::kRtcCntlSlpTimer1Reg, r::kRtcCntlMainTimerAlarmEn);
#endif
}

void PowerControlEsp32S3::ConfigureGpioWakePins([[maybe_unused]] u64 lowMask,
                                                [[maybe_unused]] u64 highMask,
                                                [[maybe_unused]] bool enable) noexcept
{
#if defined(__XTENSA__)
    for (u8 pin = 0U; pin < kMaxGpio; ++pin)
    {
        const u64 bit = 1ULL << pin;
        if (((lowMask | highMask) & bit) == 0ULL)
        {
            continue;
        }
        if (!enable)
        {
            r::ClearBits(r::GpioPinReg(pin), r::kGpioPinWakeupEnable | r::kGpioPinIntTypeMask);
            continue;
        }
        const u32 lv =
            ((lowMask & bit) != 0ULL) ? r::kGpioPinIntTypeLowLevel : r::kGpioPinIntTypeHighLevel;
        r::WriteReg(r::GpioPinReg(pin), (r::ReadReg(r::GpioPinReg(pin)) & ~r::kGpioPinIntTypeMask) |
                                            (lv << r::kGpioPinIntTypeShift) |
                                            r::kGpioPinWakeupEnable);
    }
#endif
}

void PowerControlEsp32S3::ApplyPadHoldMasks([[maybe_unused]] u32 rtcHoldMask,
                                            [[maybe_unused]] u32 digHoldMask,
                                            [[maybe_unused]] bool hold) noexcept
{
#if defined(__XTENSA__)
    if (rtcHoldMask != 0U)
    {
        (hold ? r::SetBits : r::ClearBits)(r::kRtcCntlPadHoldReg, rtcHoldMask);
    }
    if (digHoldMask != 0U)
    {
        (hold ? r::SetBits : r::ClearBits)(r::kRtcCntlDigPadHoldReg, digHoldMask);
    }
#endif
}

u32 PowerControlEsp32S3::PauseTimg1Watchdog() noexcept
{
#if defined(__XTENSA__)
    constexpr u32 kTimgWdtConfUpdateEn = 1U << 22U;
    const u32 saved = r::ReadReg(r::kTimg1WdtConfig0Reg);
    r::WriteReg(r::kTimg1WdtWProtectReg, r::kTimgWdtWKey);
    r::WriteReg(r::kTimg1WdtConfig0Reg, kTimgWdtConfUpdateEn);
    r::WriteReg(r::kTimg1WdtWProtectReg, 0U);
    return saved;
#else
    return 0U;
#endif
}

void PowerControlEsp32S3::RestoreTimg1Watchdog([[maybe_unused]] u32 savedCfg0) noexcept
{
#if defined(__XTENSA__)
    if ((savedCfg0 & r::kTimgWdtEn) != 0U)
    {
        constexpr u32 kTimgWdtConfUpdateEn = 1U << 22U;
        r::WriteReg(r::kTimg1WdtWProtectReg, r::kTimgWdtWKey);
        r::WriteReg(r::kTimg1WdtConfig0Reg, savedCfg0 | kTimgWdtConfUpdateEn);
        r::WriteReg(r::kTimg1Base + 0x60U, 1U);
        r::WriteReg(r::kTimg1WdtWProtectReg, 0U);
    }
#endif
}

u32 PowerControlEsp32S3::EnterLightSleep(u32 durationMs, u64 wakeGpioLowMask, u64 wakeGpioHighMask,
                                         bool holdPeripheralRail) noexcept
{
    const LightSleepWakeConfig wakeCfg = BuildLightSleepWakeConfig(
        durationMs, wakeGpioLowMask, wakeGpioHighMask, holdPeripheralRail);
    u32 wakeCause = 0U;
#if defined(__XTENSA__)
    if (wakeCfg.wakeupEnableMask == 0U)
    {
        return 0U;
    }
    HardwareBringup& hw = HardwareBringup::Instance();
    const CpuFreqProfileMhz savedFreq = m_currentFreq;
    hw.DisableActiveWatchdog();
    const u32 savedTimg1 = PauseTimg1Watchdog();
    uart_tx_wait_idle(0U);
    (void)SetCpuFrequency(CpuFreqProfileMhz::Pll80);
    if ((wakeCfg.wakeupEnableMask & r::kRtcWakeTimer) != 0U)
    {
        ArmRtcSleepTimer(wakeCfg.rtcSleepTicks);
    }
    if ((wakeCfg.wakeupEnableMask & r::kRtcWakeGpio) != 0U)
    {
        ConfigureGpioWakePins(wakeCfg.effectiveLowMask, wakeCfg.effectiveHighMask, true);
        r::SetBits(r::kRtcCntlExtWakeupConfReg, r::kRtcCntlGpioWakeupFilter);
    }
    ApplyPadHoldMasks(wakeCfg.rtcPadHoldMask, wakeCfg.digPadHoldMask, true);
    r::ClearBits(r::kRtcCntlDigPwcReg, r::kRtcCntlDgWrapPdEn);
    const u32 st = r::ReadReg(r::kRtcCntlWakeupStateReg) & ~r::kRtcCntlWakeupEnaMask;
    r::WriteReg(
        r::kRtcCntlWakeupStateReg,
        st | ((wakeCfg.wakeupEnableMask << r::kRtcCntlWakeupEnaShift) & r::kRtcCntlWakeupEnaMask));
    r::SetBits(
        r::kRtcCntlSlpRejectConfReg,
        r::kRtcCntlLightSlpRejectEn |
            (((wakeCfg.wakeupEnableMask & r::kRtcWakeGpio) != 0U) ? r::kRtcCntlGpioRejectEn : 0U));
    r::WriteReg(r::kRtcCntlIntClrReg, r::kRtcCntlSlpWakeupIntClr | r::kRtcCntlSlpRejectIntClr);
    r::SetBits(r::kRtcCntlState0Reg, r::kRtcCntlSleepEn);
    // RTC_CNTL_SLEEP_EN stalls CPU clock via RTC FSM (avoid waiti 0 with INTENABLE == 0).
    __asm__ volatile("memw; isync" ::: "memory");
    constexpr u32 kWakeOrReject = r::kRtcCntlSlpWakeupIntRaw | r::kRtcCntlSlpRejectIntRaw;
    for (u32 spins = 40000U; spins > 0U && (r::ReadReg(r::kRtcCntlIntRawReg) & kWakeOrReject) == 0U;
         --spins)
    {
    }
    const u32 intRaw = r::ReadReg(r::kRtcCntlIntRawReg);
    wakeCause = r::ReadReg(r::kRtcCntlSlpWakeupCauseReg) & r::kRtcCntlWakeupCauseMask;
    if ((intRaw & r::kRtcCntlSlpRejectIntRaw) != 0U)
    {
        ++m_stats.sleepRejectCount;
        wakeCause = (wakeCause == 0U) ? r::kRtcWakeGpio : wakeCause;
    }
    r::WriteReg(r::kRtcCntlIntClrReg, r::kRtcCntlSlpWakeupIntClr | r::kRtcCntlSlpRejectIntClr);
    DisarmRtcSleepTimer();
    ApplyPadHoldMasks(wakeCfg.rtcPadHoldMask, wakeCfg.digPadHoldMask, false);
    ConfigureGpioWakePins(wakeCfg.effectiveLowMask, wakeCfg.effectiveHighMask, false);
    (void)SetCpuFrequency(savedFreq);
    RestoreTimg1Watchdog(savedTimg1);
    hw.ConfigureWatchdog(board::kBootWatchdogTimeoutMs);
    hw.FeedWatchdog();
#else
    wakeCause = ((wakeCfg.wakeupEnableMask & r::kRtcWakeTimer) != 0U)
                    ? r::kRtcWakeTimer
                    : (((wakeCfg.wakeupEnableMask & r::kRtcWakeGpio) != 0U) ? r::kRtcWakeGpio : 0U);
#endif
    ++m_stats.lightSleepEntries;
    m_stats.totalLightSleepMs += static_cast<u64>(durationMs);
    m_stats.lastWakeCause = wakeCause;
    return wakeCause;
}

void PowerControlEsp32S3::EnterDeepStandbyClickWake() noexcept
{
    auto& hw = HardwareBringup::Instance();
    hw.DisableActiveWatchdog();
    hw.WriteGpio(r::kPinDisplayBacklight, false);
    hw.WriteGpio(r::kPinPowerOn, false);
#if defined(__XTENSA__)
    uart_tx_wait_idle(0U);
    const u32 pinSel = static_cast<u32>(r::kPinTrackballClick) << r::kRtcIoExtWakeup0SelShift;
    r::WriteReg(r::kRtcIoExtWakeup0Reg,
                (r::ReadReg(r::kRtcIoExtWakeup0Reg) & ~r::kRtcIoExtWakeup0SelMask) | pinSel);
    r::ClearBits(r::kRtcCntlExtWakeupConfReg, r::kRtcCntlExtWakeup0Lv);
    const u32 st = r::ReadReg(r::kRtcCntlWakeupStateReg) & ~r::kRtcCntlWakeupEnaMask;
    r::WriteReg(r::kRtcCntlWakeupStateReg, st | (r::kRtcWakeExt0 << r::kRtcCntlWakeupEnaShift));
    r::SetBits(r::kRtcCntlDigPwcReg, r::kRtcCntlDgWrapPdEn);
    r::WriteReg(r::kRtcCntlIntClrReg, r::kRtcCntlSlpWakeupIntClr | r::kRtcCntlSlpRejectIntClr);
    r::SetBits(r::kRtcCntlState0Reg, r::kRtcCntlSleepEn);
    for (;;)
    {
    }
#else
    m_stats.lastWakeCause = r::kRtcWakeExt0;
#endif
}

void PowerControlEsp32S3::ResetHostState() noexcept
{
    *this = PowerControlEsp32S3{};
}

} // namespace gbx::bootloader::esp32s3
