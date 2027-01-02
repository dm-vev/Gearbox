// Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
// Layer: Bootloader. Preserve GPIO interrupt configuration across RTC light sleep.
#pragma once
#include "gbx/Bootloader/Esp32S3/PowerControlEsp32S3.hpp"
#include "gbx/Bootloader/Esp32S3/RegistersPower.hpp"
namespace gbx::bootloader::esp32s3
{
class LightSleepGpio
{
public:
    static constexpr u8 kMaxGpio = 49U;
    void Configure([[maybe_unused]] u64 lowMask, [[maybe_unused]] u64 highMask,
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
            constexpr u32 fields = regs::kGpioPinWakeupEnable | regs::kGpioPinIntTypeMask;
            const auto cfg = regs::ReadReg(regs::GpioPinReg(pin));
            if (!enable)
            {
                // Restore the original edge latch after temporary level wake.
                regs::WriteReg(regs::GpioPinReg(pin),
                               (cfg & ~fields) | (static_cast<u32>(m_savedPinConfig[pin])
                                                  << regs::kGpioPinIntTypeShift));
                continue;
            }
            m_savedPinConfig[pin] = static_cast<u8>((cfg & fields) >> regs::kGpioPinIntTypeShift);
            const u32 lv = ((lowMask & bit) != 0ULL) ? regs::kGpioPinIntTypeLowLevel
                                                     : regs::kGpioPinIntTypeHighLevel;
            regs::WriteReg(regs::GpioPinReg(pin),
                           (regs::ReadReg(regs::GpioPinReg(pin)) & ~regs::kGpioPinIntTypeMask) |
                               (lv << regs::kGpioPinIntTypeShift) | regs::kGpioPinWakeupEnable);
        }
#endif
    }

    [[nodiscard]] static u32 ReadWakeCause(const LightSleepWakeConfig& wakeCfg, u64& pins) noexcept
    {
        u32 wakeCause = 0U;
        constexpr u32 kWakeOrReject = regs::kRtcCntlSlpWakeupIntRaw | regs::kRtcCntlSlpRejectIntRaw;
        for (u32 spins = 40000U;
             spins > 0U && (regs::ReadReg(regs::kRtcCntlIntRawReg) & kWakeOrReject) == 0U; --spins)
        {
        }
        const u32 intRaw = regs::ReadReg(regs::kRtcCntlIntRawReg);
        if ((intRaw & kWakeOrReject) == regs::kRtcCntlSlpWakeupIntRaw)
        {
            wakeCause = regs::ReadReg(regs::kRtcCntlSlpWakeupCauseReg) & wakeCfg.wakeupEnableMask;
            if (wakeCause & regs::kRtcWakeGpio)
            {
                const u64 levels = regs::ReadReg(regs::kGpioInReg) |
                                   (static_cast<u64>(regs::ReadReg(regs::kGpioIn1Reg)) << 32U);
                pins = (~levels & wakeCfg.effectiveLowMask) | (levels & wakeCfg.effectiveHighMask);
            }
        }
        return wakeCause;
    }

private:
    u8 m_savedPinConfig[kMaxGpio]{};
};
} // namespace gbx::bootloader::esp32s3
