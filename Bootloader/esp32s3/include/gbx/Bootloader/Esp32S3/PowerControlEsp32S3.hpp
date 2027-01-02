/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloaderEsp32S3Drivers
 * File:   PowerControlEsp32S3.hpp
 *
 * Dynamic frequency scaling (240 / 160 / 80 MHz), peripheral clock gating,
 * real hardware RTC Light Sleep (GPIO + timer wake, pad hold, WDT pause/restore),
 * and Deep Standby click-to-wake control for ESP32-S3.
 *
 * Invariants:
 *   - APB clock stays locked at 80 MHz when high-speed external Flash/PSRAM is active.
 *   - Light Sleep uses hardware `RTC_CNTL_SLEEP_EN` + `waiti 0` (no busy-poll sleep loops).
 */

#pragma once

#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader::esp32s3
{

enum class CpuFreqProfileMhz : u16
{
    Xtal40 = 40U,
    Pll80 = 80U,
    Pll160 = 160U,
    Pll240 = 240U,
};

struct DfsClockPlan
{
    CpuFreqProfileMhz hardwareProfile{CpuFreqProfileMhz::Pll80};
    u32 cpuPeriodField{0U};
    u32 cpuFreqMhz{80U};
    u32 apbFreqMhz{80U};
    bool usePll{true};
    bool valid{false};
};

struct LightSleepWakeConfig
{
    u32 wakeupEnableMask{0U};
    u32 rtcPadHoldMask{0U};
    u32 digPadHoldMask{0U};
    u64 rtcSleepTicks{0ULL};
    u64 effectiveLowMask{0ULL};
    u64 effectiveHighMask{0ULL};
};

struct SleepWakeStats
{
    u32 lightSleepEntries{0U};
    u64 totalLightSleepMs{0ULL};
    u32 lastWakeCause{0U};
    u64 lastWakePins{};
    u32 dfsTransitions{0U};
    u32 gatedPeripheralMask0{0U};
    u32 gatedPeripheralMask1{0U};
    u32 sleepRejectCount{0U};
};

class PowerControlEsp32S3
{
public:
    static constexpr u64 kRtcSlowTicksPerMs = 150ULL; // 150 kHz RC_SLOW

    constexpr PowerControlEsp32S3() noexcept = default;

    static PowerControlEsp32S3& Instance() noexcept;

    void GateUnusedPeripherals() noexcept;
    void SetSpi2ClockEnabled(bool enabled) noexcept { SetClockGate(false, 1U << 6U, enabled); }
    void SetI2c0ClockEnabled(bool enabled) noexcept { SetClockGate(false, 1U << 7U, enabled); }
    void SetCryptoClocksEnabled(bool enabled) noexcept { SetClockGate(true, 0x3EU, enabled); }
    void SetLedcClockEnabled(bool enabled) noexcept { SetClockGate(false, 1U << 11U, enabled); }
    void SetUart1ClockEnabled(bool enabled) noexcept { SetClockGate(false, 1U << 5U, enabled); }
    void SetSarAdcClockEnabled(bool enabled) noexcept { SetClockGate(false, 1U << 28U, enabled); }

    /// @brief Computes silicon-verified DFS settings (APB locked at 80 MHz during XIP/PSRAM).
    [[nodiscard]] static DfsClockPlan ComputeDfsClockPlan(CpuFreqProfileMhz requested,
                                                          bool pllLocked,
                                                          bool highSpeedExtMemActive) noexcept;

    /// @brief Builds RTC Light Sleep wakeup masks, sleep timer ticks, and pad-hold bitmaps.
    [[nodiscard]] static LightSleepWakeConfig
    BuildLightSleepWakeConfig(u32 durationMs, u64 wakeGpioLowMask, u64 wakeGpioHighMask,
                              bool holdPeripheralRail) noexcept;

    [[nodiscard]] bool SetCpuFrequency(CpuFreqProfileMhz profile) noexcept;
    [[nodiscard]] u32 EnterLightSleep(u32 durationMs, u64 wakeGpioLowMask, u64 wakeGpioHighMask,
                                      bool holdPeripheralRail) noexcept;
    void EnterDeepStandbyClickWake() noexcept;

    [[nodiscard]] CpuFreqProfileMhz CurrentFrequency() const noexcept { return m_currentFreq; }
    [[nodiscard]] const SleepWakeStats& Stats() const noexcept { return m_stats; }
    void ResetHostState() noexcept;
#if !defined(__XTENSA__)
    void InjectHostWakePins(u64 pins) noexcept { m_hostWakePins = pins; }
#endif

private:
    static u32 PauseTimg1Watchdog() noexcept;
    static void RestoreTimg1Watchdog(u32 savedCfg0) noexcept;
    void SetClockGate(bool bank1, u32 bit, bool enabled) noexcept;
    void ArmRtcSleepTimer(u64 sleepTicks) noexcept;
    void DisarmRtcSleepTimer() noexcept;
    void ApplyPadHoldMasks(u32 rtcHoldMask, u32 digHoldMask, bool hold) noexcept;

#if !defined(__XTENSA__)
    u64 m_hostWakePins{};
#endif
    CpuFreqProfileMhz m_currentFreq{CpuFreqProfileMhz::Pll240};
    SleepWakeStats m_stats{};
    bool m_pllChecked{false};
    bool m_pllAvailableAtBoot{true};
};

} // namespace gbx::bootloader::esp32s3
