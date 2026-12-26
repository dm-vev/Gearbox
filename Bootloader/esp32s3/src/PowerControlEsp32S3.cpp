#include "gbx/Bootloader/Esp32S3/PowerControlEsp32S3.hpp"

#include "gbx/Bootloader/Esp32S3/BoardConfig.hpp"
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/RegistersPower.hpp"
#include "gbx/Bootloader/Esp32S3/RomApi.hpp"

namespace gbx::bootloader::esp32s3
{
namespace
{

namespace r = regs;

inline constexpr u8 kMaxGpio = 49U;
inline constexpr u64 kRtcSlowTicksPerMs = 150ULL; // 150 kHz RC_SLOW

inline constexpr u32 kUnusedClkMask0 =
    r::kSystemI2s0ClkEn | r::kSystemUart1ClkEn | r::kSystemUhci0ClkEn | r::kSystemRmtClkEn |
    r::kSystemPcntClkEn | r::kSystemLedcClkEn | r::kSystemUhci1ClkEn | r::kSystemSpi3ClkEn |
    r::kSystemMcpwm0ClkEn | r::kSystemI2cExt1ClkEn | r::kSystemTwaiClkEn | r::kSystemMcpwm1ClkEn |
    r::kSystemI2s1ClkEn | r::kSystemUsbClkEn | r::kSystemApbSaradcClkEn;

inline constexpr u32 kUnusedClkMask1 = r::kSystemCryptoAllClkEn | r::kSystemGdmaClkEn |
                                       r::kSystemSdioHostClkEn | r::kSystemLcdCamClkEn |
                                       r::kSystemUart2ClkEn;

constinit PowerControlEsp32S3 g_powerControl{};

[[nodiscard]] u32 CpuPeriodFieldFor(CpuFreqProfileMhz profile) noexcept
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

void PowerControlEsp32S3::SetSpi2ClockEnabled(bool enabled) noexcept
{
    SetClockGate(false, r::kSystemSpi2ClkEn, enabled);
}

void PowerControlEsp32S3::SetI2c0ClockEnabled(bool enabled) noexcept
{
    SetClockGate(false, r::kSystemI2cExt0ClkEn, enabled);
}

void PowerControlEsp32S3::SetCryptoClocksEnabled(bool enabled) noexcept
{
    SetClockGate(true, r::kSystemCryptoAllClkEn, enabled);
}

void PowerControlEsp32S3::SetLedcClockEnabled(bool enabled) noexcept
{
    SetClockGate(false, r::kSystemLedcClkEn, enabled);
}

void PowerControlEsp32S3::SetUart1ClockEnabled(bool enabled) noexcept
{
    SetClockGate(false, r::kSystemUart1ClkEn, enabled);
}

void PowerControlEsp32S3::SetSarAdcClockEnabled(bool enabled) noexcept
{
    SetClockGate(false, r::kSystemApbSaradcClkEn, enabled);
}

bool PowerControlEsp32S3::SetCpuFrequency(CpuFreqProfileMhz profile) noexcept
{
#if defined(__XTENSA__)
    if (!m_pllChecked)
    {
        const u32 sysclk = r::ReadReg(r::kSystemSysclkConfReg);
        m_pllAvailableAtBoot = (sysclk & r::kSystemSocClkSelMask) == r::kSystemSocClkSelPll;
        m_pllChecked = true;
    }
    if (!m_pllAvailableAtBoot && profile != CpuFreqProfileMhz::Xtal40)
    {
        return false;
    }
    if (profile == CpuFreqProfileMhz::Xtal40)
    {
        const u32 sys = r::ReadReg(r::kSystemSysclkConfReg) & ~r::kSystemSocClkSelMask;
        r::WriteReg(r::kSystemSysclkConfReg, sys | r::kSystemSocClkSelXtal);
    }
    else
    {
        u32 cfg = r::ReadReg(r::kSystemCpuPerConfReg);
        cfg &= ~(r::kSystemCpuPeriodSelMask | r::kSystemPllFreqSel480Mhz);
        r::WriteReg(r::kSystemCpuPerConfReg,
                    cfg | r::kSystemPllFreqSel480Mhz | CpuPeriodFieldFor(profile));
        const u32 sys = r::ReadReg(r::kSystemSysclkConfReg) & ~r::kSystemSocClkSelMask;
        r::WriteReg(r::kSystemSysclkConfReg, sys | r::kSystemSocClkSelPll);
    }
    ets_update_cpu_frequency(static_cast<u32>(profile));
#else
    (void)CpuPeriodFieldFor(profile);
#endif
    if (profile != m_currentFreq)
    {
        ++m_stats.dfsTransitions;
    }
    m_currentFreq = profile;
    return true;
}

void PowerControlEsp32S3::ArmRtcSleepTimer(u32 durationMs) noexcept
{
#if defined(__XTENSA__)
    r::SetBits(r::kRtcCntlTimeUpdateReg, r::kRtcCntlTimeUpdate);
    const u32 lo = r::ReadReg(r::kRtcCntlTimeLow0Reg);
    const u32 hi = r::ReadReg(r::kRtcCntlTimeHigh0Reg) & r::kRtcCntlTimeHighMask;
    const u64 target =
        ((static_cast<u64>(hi) << 32U) | lo) + (static_cast<u64>(durationMs) * kRtcSlowTicksPerMs);
    r::WriteReg(r::kRtcCntlSlpTimer0Reg, static_cast<u32>(target & 0xFFFFFFFFULL));
    r::WriteReg(r::kRtcCntlSlpTimer1Reg,
                static_cast<u32>((target >> 32U) & r::kRtcCntlSlpValHiMask) |
                    r::kRtcCntlMainTimerAlarmEn);
#else
    (void)durationMs;
#endif
}

void PowerControlEsp32S3::ConfigureGpioWakePins(u64 lowMask, u64 highMask, bool enable) noexcept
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
        const u32 cfg = (r::ReadReg(r::GpioPinReg(pin)) & ~r::kGpioPinIntTypeMask) |
                        (lv << r::kGpioPinIntTypeShift) | r::kGpioPinWakeupEnable;
        r::WriteReg(r::GpioPinReg(pin), cfg);
    }
#else
    (void)lowMask;
    (void)highMask;
    (void)enable;
#endif
}

u32 PowerControlEsp32S3::EnterLightSleep(u32 durationMs, u64 wakeGpioLowMask, u64 wakeGpioHighMask,
                                         bool holdPeripheralRail) noexcept
{
    const u64 gpioMask = wakeGpioLowMask | wakeGpioHighMask;
    const u32 wakeEna =
        ((durationMs > 0U) ? r::kRtcWakeTimer : 0U) | ((gpioMask != 0ULL) ? r::kRtcWakeGpio : 0U);
    u32 wakeCause = 0U;
#if defined(__XTENSA__)
    auto& hw = HardwareBringup::Instance();
    hw.DisableActiveWatchdog();
    uart_tx_wait_idle(0U);
    if (durationMs > 0U)
    {
        ArmRtcSleepTimer(durationMs);
    }
    if (gpioMask != 0ULL)
    {
        ConfigureGpioWakePins(wakeGpioLowMask, wakeGpioHighMask, true);
    }
    if (holdPeripheralRail)
    {
        r::SetBits(r::kRtcCntlPadHoldReg, 1U << r::kPinPowerOn);
    }
    r::ClearBits(r::kRtcCntlDigPwcReg, r::kRtcCntlDgWrapPdEn);
    const u32 st = r::ReadReg(r::kRtcCntlWakeupStateReg) & ~r::kRtcCntlWakeupEnaMask;
    r::WriteReg(r::kRtcCntlWakeupStateReg, st | (wakeEna << r::kRtcCntlWakeupEnaShift));
    const u32 clrMask = r::kRtcCntlSlpWakeupIntClr | r::kRtcCntlSlpRejectIntClr;
    const u32 rawMask = r::kRtcCntlSlpWakeupIntRaw | r::kRtcCntlSlpRejectIntRaw;
    r::WriteReg(r::kRtcCntlIntClrReg, clrMask);
    r::SetBits(r::kRtcCntlState0Reg, r::kRtcCntlSleepEn);
    while ((r::ReadReg(r::kRtcCntlIntRawReg) & rawMask) == 0U)
    {
    }
    r::WriteReg(r::kRtcCntlIntClrReg, clrMask);
    wakeCause = r::ReadReg(r::kRtcCntlSlpWakeupCauseReg) & r::kRtcCntlWakeupCauseMask;
    r::ClearBits(r::kRtcCntlWakeupStateReg, r::kRtcCntlWakeupEnaMask);
    if (gpioMask != 0ULL)
    {
        ConfigureGpioWakePins(wakeGpioLowMask, wakeGpioHighMask, false);
    }
    if (holdPeripheralRail)
    {
        r::ClearBits(r::kRtcCntlPadHoldReg, 1U << r::kPinPowerOn);
    }
    hw.ConfigureWatchdog(board::kBootWatchdogTimeoutMs);
    hw.FeedWatchdog();
#else
    (void)holdPeripheralRail;
    (void)wakeEna;
    wakeCause = (durationMs > 0U) ? r::kRtcWakeTimer : ((gpioMask != 0ULL) ? r::kRtcWakeGpio : 0U);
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
