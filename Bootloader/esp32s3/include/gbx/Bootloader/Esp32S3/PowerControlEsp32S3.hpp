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

struct SleepWakeStats
{
    u32 lightSleepEntries{0U};
    u64 totalLightSleepMs{0ULL};
    u32 lastWakeCause{0U};
    u32 dfsTransitions{0U};
    u32 gatedPeripheralMask0{0U};
    u32 gatedPeripheralMask1{0U};
};

class PowerControlEsp32S3
{
public:
    constexpr PowerControlEsp32S3() noexcept = default;

    static PowerControlEsp32S3& Instance() noexcept;

    void GateUnusedPeripherals() noexcept;
    void SetSpi2ClockEnabled(bool enabled) noexcept;
    void SetI2c0ClockEnabled(bool enabled) noexcept;
    void SetCryptoClocksEnabled(bool enabled) noexcept;
    void SetLedcClockEnabled(bool enabled) noexcept;
    void SetUart1ClockEnabled(bool enabled) noexcept;
    void SetSarAdcClockEnabled(bool enabled) noexcept;

    [[nodiscard]] bool SetCpuFrequency(CpuFreqProfileMhz profile) noexcept;
    [[nodiscard]] u32 EnterLightSleep(u32 durationMs, u64 wakeGpioLowMask, u64 wakeGpioHighMask,
                                      bool holdPeripheralRail) noexcept;
    void EnterDeepStandbyClickWake() noexcept;

    [[nodiscard]] CpuFreqProfileMhz CurrentFrequency() const noexcept { return m_currentFreq; }
    [[nodiscard]] const SleepWakeStats& Stats() const noexcept { return m_stats; }
    void ResetHostState() noexcept;

private:
    void SetClockGate(bool bank1, u32 bit, bool enabled) noexcept;
    void ArmRtcSleepTimer(u32 durationMs) noexcept;
    void ConfigureGpioWakePins(u64 lowMask, u64 highMask, bool enable) noexcept;

    CpuFreqProfileMhz m_currentFreq{CpuFreqProfileMhz::Pll240};
    SleepWakeStats m_stats{};
    bool m_pllChecked{false};
    bool m_pllAvailableAtBoot{true};
};

} // namespace gbx::bootloader::esp32s3
