#include "gbx/Bootloader/Esp32S3/BatteryAdcEsp32S3.hpp"

#include "gbx/Bootloader/Esp32S3/PowerControlEsp32S3.hpp"
#include "gbx/Bootloader/Esp32S3/RegistersPower.hpp"

namespace gbx::bootloader::esp32s3
{
namespace
{

namespace r = regs;

struct SocPoint
{
    u16 voltageMv;
    u8 percent;
};

inline constexpr SocPoint kLipoSocCurve[] = {
    {4200U, 100U}, {4050U, 85U}, {3900U, 65U}, {3800U, 45U},
    {3700U, 25U},  {3600U, 12U}, {3450U, 4U},  {3300U, 0U},
};

inline constexpr u32 kSampleCount = 5U;
inline constexpr u32 kAdcFullScaleMv = 3100U;
inline constexpr u32 kAdcMaxRaw = 4095U;
inline constexpr u32 kDividerScale = 2U;
inline constexpr u32 kPollSpinLimit = 10000U;
inline constexpr u16 kChargeThresholdMv = 4180U;
inline constexpr u16 kChargeDeltaMv = 25U;
inline constexpr u16 kChargeDropHystMv = 10U;
inline constexpr u8 kChargeSustainedCount = 2U;
inline constexpr u8 kLowWarnPct = 15U;
inline constexpr u16 kCriticalMv = 3300U;
inline constexpr u8 kCriticalCount = 3U;

constinit BatteryAdcEsp32S3 g_batteryAdc{};

[[nodiscard]] u16 MedianOfFive(u16 (&values)[kSampleCount]) noexcept
{
    for (u32 i = 1U; i < kSampleCount; ++i)
    {
        const u16 key = values[i];
        u32 j = i;
        while (j > 0U && values[j - 1U] > key)
        {
            values[j] = values[j - 1U];
            --j;
        }
        values[j] = key;
    }
    return values[kSampleCount / 2U];
}

[[nodiscard]] u16 RawToBatteryMv(u16 raw) noexcept
{
    return static_cast<u16>((static_cast<u32>(raw) * kAdcFullScaleMv * kDividerScale) / kAdcMaxRaw);
}

} // namespace

BatteryAdcEsp32S3& BatteryAdcEsp32S3::Instance() noexcept
{
    return g_batteryAdc;
}

void BatteryAdcEsp32S3::Init() noexcept
{
#if defined(__XTENSA__)
    r::WriteReg(r::kGpioEnableW1tcReg, 1U << r::kPinBatteryAdc);
    u32 pad = (r::ReadReg(r::kRtcIoTouchPad4Reg) | r::kRtcIoPadMuxSel) &
              ~(r::kRtcIoPadFunIe | r::kRtcIoPadRue | r::kRtcIoPadRde);
    r::WriteReg(r::kRtcIoTouchPad4Reg, pad);

    const u32 shift = static_cast<u32>(r::kBatteryAdcChannel) * 2U;
    const u32 atten =
        (r::ReadReg(r::kSensSarAtten1Reg) & ~(0x3U << shift)) | (r::kSensSarAtten11Db << shift);
    r::WriteReg(r::kSensSarAtten1Reg, atten);

    r::ClearBits(r::kSensSarMeas1MuxReg, r::kSensSar1DigForce);
    const u32 rdr = (r::ReadReg(r::kSensSarReader1CtrlReg) & ~r::kSensSar1ClkDivMask) | 2U |
                    r::kSensSar1ClkGated | r::kSensSar1DataInv;
    r::WriteReg(r::kSensSarReader1CtrlReg, rdr);
    r::SetBits(r::kSensSarMeas1Ctrl2Reg, r::kSensMeas1StartForce | r::kSensSar1EnPadForce);
    PowerControlEsp32S3::Instance().SetSarAdcClockEnabled(false);
#endif
    m_initialized = true;
}

u16 BatteryAdcEsp32S3::ReadSingleRawSample() const noexcept
{
#if defined(__XTENSA__)
    u32 spins = kPollSpinLimit;
    while ((r::ReadReg(r::kSensSarSlaveAddr1Reg) & r::kSensSarAdcMeasStatusMask) != 0U)
    {
        if (--spins == 0U)
        {
            break;
        }
    }
    const u32 padBit = (1U << r::kBatteryAdcChannel) << r::kSensSar1EnPadShift;
    u32 m2 =
        r::ReadReg(r::kSensSarMeas1Ctrl2Reg) & ~(r::kSensSar1EnPadMask | r::kSensMeas1StartSar);
    m2 |= r::kSensSar1EnPadForce | r::kSensMeas1StartForce | padBit;
    r::WriteReg(r::kSensSarMeas1Ctrl2Reg, m2);
    r::WriteReg(r::kSensSarMeas1Ctrl2Reg, m2 | r::kSensMeas1StartSar);

    spins = kPollSpinLimit;
    while ((r::ReadReg(r::kSensSarMeas1Ctrl2Reg) & r::kSensMeas1DoneSar) == 0U)
    {
        if (--spins == 0U)
        {
            return 0U;
        }
    }
    return static_cast<u16>(r::ReadReg(r::kSensSarMeas1Ctrl2Reg) & r::kSensMeas1DataMask);
#else
    return 0U;
#endif
}

u16 BatteryAdcEsp32S3::SampleInstantVoltageMv() noexcept
{
    PowerControlEsp32S3::Instance().SetSarAdcClockEnabled(true);
#if defined(__XTENSA__)
    r::SetBits(r::kSensSarPeriClkGateConfReg, r::kSensSarAdcClkEn);
    const u32 xpd = r::ReadReg(r::kSensSarPowerXpdSarReg) & ~r::kSensForceXpdSarMask;
    r::WriteReg(r::kSensSarPowerXpdSarReg, xpd | r::kSensForceXpdSarOn);
    const u32 apb = r::ReadReg(r::kApbSaradcCtrlReg) & ~r::kApbSaradcXpdSarForceMask;
    r::WriteReg(r::kApbSaradcCtrlReg, apb | r::kApbSaradcXpdSarForceOn | r::kApbSaradcSarClkGated);

    u16 raw[kSampleCount]{};
    for (u32 i = 0U; i < kSampleCount; ++i)
    {
        raw[i] = ReadSingleRawSample();
    }

    r::WriteReg(r::kApbSaradcCtrlReg,
                (apb & ~r::kApbSaradcSarClkGated) | r::kApbSaradcXpdSarForceOff);
    r::WriteReg(r::kSensSarPowerXpdSarReg, xpd | r::kSensForceXpdSarOff);
    r::ClearBits(r::kSensSarPeriClkGateConfReg, r::kSensSarAdcClkEn);
    PowerControlEsp32S3::Instance().SetSarAdcClockEnabled(false);
    return RawToBatteryMv(MedianOfFive(raw));
#else
    u16 samples[kSampleCount]{m_hostSampleMv, m_hostSampleMv, m_hostSampleMv, m_hostSampleMv,
                              m_hostSampleMv};
    const u16 medianMv = MedianOfFive(samples);
    PowerControlEsp32S3::Instance().SetSarAdcClockEnabled(false);
    (void)RawToBatteryMv(0U);
    return medianMv;
#endif
}

bool BatteryAdcEsp32S3::UpdateChargingDetector(u16 instantMv, u16 filteredMv) noexcept
{
    if (!m_hasEma)
    {
        m_prevInstantMv = instantMv;
        m_deltaAnchorMv = instantMv;
        m_positiveDeltaStreak = 0U;
    }
    else
    {
        if (instantMv + kChargeDropHystMv < m_prevInstantMv || instantMv < m_deltaAnchorMv)
        {
            m_deltaAnchorMv = instantMv;
            m_positiveDeltaStreak = 0U;
        }
        else if (instantMv >= static_cast<u16>(m_deltaAnchorMv + kChargeDeltaMv) &&
                 m_positiveDeltaStreak < 255U)
        {
            ++m_positiveDeltaStreak;
        }
        m_prevInstantMv = instantMv;
    }
    return filteredMv >= kChargeThresholdMv || instantMv >= kChargeThresholdMv ||
           m_positiveDeltaStreak >= kChargeSustainedCount;
}

BatteryReading BatteryAdcEsp32S3::Sample() noexcept
{
    if (!m_initialized)
    {
        Init();
    }
    const u16 instantMv = SampleInstantVoltageMv();
#if defined(__XTENSA__)
    if (instantMv < 2500U || instantMv > 4600U)
    {
        m_criticalStreak = 0U;
        m_lastReading = BatteryReading{3980U, 78U, false, false, false, false};
        return m_lastReading;
    }
#endif
    m_emaMv = m_hasEma
                  ? static_cast<u16>(
                        ((static_cast<u32>(m_emaMv) * 3U) + static_cast<u32>(instantMv) + 2U) / 4U)
                  : instantMv;
    const bool charging = UpdateChargingDetector(instantMv, m_emaMv);
    m_hasEma = true;
    m_criticalStreak =
        (instantMv <= kCriticalMv)
            ? static_cast<u8>((m_criticalStreak < 255U) ? (m_criticalStreak + 1U) : 255U)
            : 0U;

    const u8 pct = VoltageMvToPercent(m_emaMv);
    m_lastReading = BatteryReading{
        m_emaMv, pct, charging, pct <= kLowWarnPct, m_criticalStreak >= kCriticalCount, true};
    return m_lastReading;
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

const BatteryReading& BatteryAdcEsp32S3::LastReading() const noexcept
{
    return m_lastReading;
}

void BatteryAdcEsp32S3::InjectHostSampleMv(u16 mv) noexcept
{
    m_hostSampleMv = mv;
}

} // namespace gbx::bootloader::esp32s3
