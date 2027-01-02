/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloaderEsp32S3Drivers
 * File:   BatteryCalibrationEsp32S3.cpp
 *
 * Pure ESP32-S3 BLOCK2 eFuse ADC1 11 dB calibration decoder and nonlinear
 * LiPo open-circuit voltage (OCV) -> state-of-charge percentage mapping.
 */

#include "gbx/Bootloader/Esp32S3/BatteryAdcEsp32S3.hpp"

namespace gbx::bootloader::esp32s3
{
namespace
{

struct SocPoint
{
    u16 voltageMv;
    u8 percent;
};

inline constexpr SocPoint kLipoSocCurve[] = {
    {4200U, 100U}, {4150U, 95U}, {4050U, 85U}, {3980U, 76U}, {3900U, 65U},
    {3850U, 55U},  {3800U, 45U}, {3750U, 35U}, {3700U, 25U}, {3650U, 18U},
    {3600U, 12U},  {3550U, 8U},  {3450U, 4U},  {3400U, 2U},  {3300U, 0U},
};

// Interpolation requires a strictly descending, single-cell discharge curve.
static_assert(
    []
    {
        SocPoint previous{4201U, 101U};
        for (const auto point : kLipoSocCurve)
        {
            if (point.voltageMv >= previous.voltageMv || point.percent >= previous.percent)
                return false;
            previous = point;
        }
        return previous.voltageMv == BatteryAdcEsp32S3::kAutoCutoffMv && previous.percent == 0U;
    }());

inline constexpr u32 kNominalFullScaleMv = 3100U;
inline constexpr u32 kAdcMaxRaw = 4095U;
inline constexpr u32 kDividerScale = 2U;

inline constexpr u32 kEfuseInitCodeAtten3Bit = 182U;
inline constexpr u32 kEfuseCalVolAtten3Bit = 222U;
inline constexpr i32 kInitCodeBaseAtten3 = 1600;
inline constexpr i32 kCalVolBaseAtten3Mv = 2000;
inline constexpr i32 kCalRefRawAtten3 = 2750;

[[nodiscard]] u32 ExtractBitField(const u32 words[8], u32 bitOffset, u32 width) noexcept
{
    u32 result = 0U;
    for (u32 i = 0U; i < width; ++i)
    {
        const u32 bitPos = bitOffset + i;
        const u32 wordIdx = bitPos / 32U;
        const u32 bitInWord = bitPos % 32U;
        if (wordIdx < 8U && ((words[wordIdx] >> bitInWord) & 1U) != 0U)
        {
            result |= (1U << i);
        }
    }
    return result;
}

[[nodiscard]] i32 DecodeSignMag10(u32 raw10) noexcept
{
    const i32 mag = static_cast<i32>(raw10 & 0x1FFU);
    return ((raw10 & 0x200U) != 0U) ? -mag : mag;
}

} // namespace

AdcCalibrationParams
BatteryAdcEsp32S3::DecodeEfuseAdc1Calibration(const u32 sysPart1Words[8]) noexcept
{
    AdcCalibrationParams params{};
    if (sysPart1Words == nullptr)
    {
        return params;
    }
    const u32 blkVerMinor = (sysPart1Words[4] >> 1U) & 0x7U;
    const u32 blkVerMajor = (sysPart1Words[4] >> 4U) & 0x3U;
    const u32 rawInit = ExtractBitField(sysPart1Words, kEfuseInitCodeAtten3Bit, 10U);
    const u32 rawCalVol = ExtractBitField(sysPart1Words, kEfuseCalVolAtten3Bit, 10U);
    if (blkVerMinor == 0U && blkVerMajor == 0U && rawInit == 0U && rawCalVol == 0U)
    {
        return params;
    }
    const i32 initCode = kInitCodeBaseAtten3 + (DecodeSignMag10(rawInit) * 4);
    const i32 calVolMv = kCalVolBaseAtten3Mv + (DecodeSignMag10(rawCalVol) * 4);
    if (initCode < 800 || initCode > 2400 || calVolMv < 1400 || calVolMv > 2600)
    {
        return params;
    }
    const i32 derivedFsMv = (calVolMv * static_cast<i32>(kAdcMaxRaw)) / kCalRefRawAtten3;
    if (derivedFsMv < 2400 || derivedFsMv > 3500)
    {
        return params;
    }
    const i32 offsetMv = ((kInitCodeBaseAtten3 - initCode) * 200) / 1000;
    params.initCodeAtten3 = static_cast<u16>(initCode);
    params.calVolAtten3Mv = static_cast<u16>(calVolMv);
    params.fullScaleMv = static_cast<u16>(derivedFsMv);
    params.offsetMv = static_cast<std::int16_t>(offsetMv);
    params.efuseValid = true;
    return params;
}

u16 BatteryAdcEsp32S3::RawToCalibratedBatteryMv(u16 raw, const AdcCalibrationParams& cal) noexcept
{
    const u32 clampedRaw = (raw > kAdcMaxRaw) ? kAdcMaxRaw : static_cast<u32>(raw);
    const u32 fsMv = cal.efuseValid ? static_cast<u32>(cal.fullScaleMv) : kNominalFullScaleMv;
    i32 pinMv = static_cast<i32>((clampedRaw * fsMv) / kAdcMaxRaw);
    if (cal.efuseValid)
    {
        pinMv += static_cast<i32>(cal.offsetMv);
    }
    if (pinMv < 0)
    {
        pinMv = 0;
    }
    const u32 battMv = static_cast<u32>(pinMv) * kDividerScale;
    return (battMv > 65535U) ? 65535U : static_cast<u16>(battMv);
}

u8 BatteryAdcEsp32S3::VoltageMvToPercent(u16 mv) noexcept
{
    constexpr usize kLen = sizeof(kLipoSocCurve) / sizeof(kLipoSocCurve[0]);
    if (mv >= kLipoSocCurve[0].voltageMv)
    {
        return kLipoSocCurve[0].percent;
    }
    if (mv <= kLipoSocCurve[kLen - 1U].voltageMv)
    {
        return kLipoSocCurve[kLen - 1U].percent;
    }
    for (usize i = 0U; i + 1U < kLen; ++i)
    {
        const SocPoint hi = kLipoSocCurve[i];
        const SocPoint lo = kLipoSocCurve[i + 1U];
        if (mv >= lo.voltageMv)
        {
            const u32 spanMv = static_cast<u32>(hi.voltageMv - lo.voltageMv);
            const u32 deltaMv = static_cast<u32>(mv - lo.voltageMv);
            const u32 spanPct = static_cast<u32>(hi.percent - lo.percent);
            return static_cast<u8>(static_cast<u32>(lo.percent) + ((deltaMv * spanPct) / spanMv));
        }
    }
    return 0U;
}

} // namespace gbx::bootloader::esp32s3
