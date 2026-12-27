/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloaderEsp32S3Drivers
 * File:   BatteryAdcEsp32S3.cpp
 *
 * Hardware ADC1_CH3 sampling (median-of-5 + EMA), USB VBUS SOF detection,
 * charging detector, warning levels, and pre-cutoff FS sync invocation.
 */

#include "gbx/Bootloader/Esp32S3/BatteryAdcEsp32S3.hpp"

#include "gbx/Bootloader/Esp32S3/PowerControlEsp32S3.hpp"
#include "gbx/Bootloader/Esp32S3/RegistersPower.hpp"
#include "gbx/Bootloader/Esp32S3/RegistersSocDma.hpp"

namespace gbx::bootloader::esp32s3
{
namespace
{

namespace r = regs;

inline constexpr u32 kSampleCount = 5U;
inline constexpr u16 kChargeThresholdMv = 4180U;
inline constexpr u16 kChargeDeltaMv = 25U;
inline constexpr u16 kChargeDropHystMv = 10U;
inline constexpr u8 kChargeSustainedCount = 2U;
inline constexpr u8 kCriticalCount = 3U;

constinit BatteryAdcEsp32S3 g_batteryAdc{};
#if defined(__XTENSA__)
inline constexpr u32 kPollSpinLimit = 10000U;
inline constexpr u32 kUsbOtgDstsReg = r::kUsbOtgBase + 0x808U;
inline constexpr u32 kUsbOtgDstsSuspStsBit = 1U << 0U;
inline constexpr u32 kUsbOtgDstsSofFnShift = 8U;
inline constexpr u32 kUsbOtgDstsSofFnMask = 0x3FFFU;
constinit u16 g_lastUsbOtgSofFrame = 0U;
constinit bool g_usbOtgSofPrimed = false;
#endif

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

} // namespace

BatteryAdcEsp32S3& BatteryAdcEsp32S3::Instance() noexcept
{
    return g_batteryAdc;
}

void BatteryAdcEsp32S3::LoadEfuseCalibration() noexcept
{
#if defined(__XTENSA__)
    u32 words[r::kEfuseSysPart1WordCount]{};
    for (u32 i = 0U; i < r::kEfuseSysPart1WordCount; ++i)
    {
        words[i] = r::ReadReg(r::kEfuseRdSysPart1Data0Reg + (i * 4U));
    }
    m_cal = DecodeEfuseAdc1Calibration(words);
#else
    m_cal = AdcCalibrationParams{};
#endif
}

void BatteryAdcEsp32S3::Init() noexcept
{
    LoadEfuseCalibration();
#if defined(__XTENSA__)
    r::WriteReg(r::kGpioEnableW1tcReg, 1U << r::kPinBatteryAdc);
    const u32 pad = (r::ReadReg(r::kRtcIoTouchPad4Reg) | r::kRtcIoPadMuxSel) &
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
    m_lastUsbFrameNum = static_cast<u16>(r::ReadReg(r::kUsbSerialJtagFramNumReg) & 0x7FFU);
#endif
    m_initialized = true;
}

void BatteryAdcEsp32S3::SetPreCutoffSyncCallback(PreCutoffSyncCallback cb, void* ctx) noexcept
{
    m_preCutoffCb = cb;
    m_preCutoffCtx = ctx;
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
    return RawToCalibratedBatteryMv(MedianOfFive(raw), m_cal);
#else
    u16 samples[kSampleCount]{m_hostSampleMv, m_hostSampleMv, m_hostSampleMv, m_hostSampleMv,
                              m_hostSampleMv};
    const u16 medianMv = MedianOfFive(samples);
    PowerControlEsp32S3::Instance().SetSarAdcClockEnabled(false);
    return medianMv;
#endif
}

bool BatteryAdcEsp32S3::DetectUsbVbusActivity() noexcept
{
#if defined(__XTENSA__)
    const u16 frameNow = static_cast<u16>(r::ReadReg(r::kUsbSerialJtagFramNumReg) & 0x7FFU);
    const bool serialJtagSofTicked = (frameNow != m_lastUsbFrameNum);
    m_lastUsbFrameNum = frameNow;

    bool otgActive = false;
    if ((r::ReadReg(r::kSystemPeripClkEn0Reg) & r::kSystemUsbClkEn) != 0U)
    {
        // Note: GOTGCTL.B_SESS_VLD is tied to CONST_ONE on T-Deck Plus (no VBUS sense pin).
        // Detect a live USB-OTG host strictly via non-suspended DSTS and advancing SOF frame.
        const u32 dsts = r::ReadReg(kUsbOtgDstsReg);
        const bool notSuspended = (dsts & kUsbOtgDstsSuspStsBit) == 0U;
        const u16 otgFrameNow =
            static_cast<u16>((dsts >> kUsbOtgDstsSofFnShift) & kUsbOtgDstsSofFnMask);
        const bool otgSofTicked = g_usbOtgSofPrimed && (otgFrameNow != g_lastUsbOtgSofFrame);
        g_lastUsbOtgSofFrame = otgFrameNow;
        g_usbOtgSofPrimed = true;
        otgActive = notSuspended && otgSofTicked;
    }
    else
    {
        g_usbOtgSofPrimed = false;
    }
    return serialJtagSofTicked || otgActive;
#else
    return m_hostUsbPresent;
#endif
}

bool BatteryAdcEsp32S3::UpdateChargingDetector(u16 instantMv, u16 filteredMv,
                                               bool usbPresent) noexcept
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
    return usbPresent || filteredMv >= kChargeThresholdMv || instantMv >= kChargeThresholdMv ||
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
        m_lastReading = BatteryReading{};
        return m_lastReading;
    }
#endif
    m_emaMv = m_hasEma
                  ? static_cast<u16>(
                        ((static_cast<u32>(m_emaMv) * 3U) + static_cast<u32>(instantMv) + 2U) / 4U)
                  : instantMv;
    const bool usbPresent = DetectUsbVbusActivity();
    const bool charging = UpdateChargingDetector(instantMv, m_emaMv, usbPresent);
    m_hasEma = true;
    m_criticalStreak =
        (instantMv <= kAutoCutoffMv)
            ? static_cast<u8>((m_criticalStreak < 255U) ? (m_criticalStreak + 1U) : 255U)
            : 0U;

    const u8 pct = VoltageMvToPercent(m_emaMv);
    const bool lowWarn = (pct <= kLowWarnPct);
    const bool critWarn = (pct <= kCriticalWarnPct);
    const bool cutoff = (m_criticalStreak >= kCriticalCount) && !charging;
    if (cutoff && !m_preCutoffSynced)
    {
        m_preCutoffSynced = true;
        if (m_preCutoffCb != nullptr)
        {
            m_preCutoffCb(m_preCutoffCtx);
        }
    }
    else if (!cutoff)
    {
        m_preCutoffSynced = false;
    }

    BatteryWarningLevel level = BatteryWarningLevel::Normal;
    if (cutoff)
    {
        level = BatteryWarningLevel::AutoCutoff;
    }
    else if (critWarn)
    {
        level = BatteryWarningLevel::Critical5Pct;
    }
    else if (lowWarn)
    {
        level = BatteryWarningLevel::Low15Pct;
    }

    m_lastReading =
        BatteryReading{m_emaMv, pct, charging, lowWarn, cutoff, true, critWarn, usbPresent, level};
    return m_lastReading;
}

const BatteryReading& BatteryAdcEsp32S3::LastReading() const noexcept
{
    return m_lastReading;
}

void BatteryAdcEsp32S3::InjectHostSampleMv(u16 mv) noexcept
{
    m_hostSampleMv = mv;
}

void BatteryAdcEsp32S3::SetHostUsbPresent(bool present) noexcept
{
    m_hostUsbPresent = present;
}

void BatteryAdcEsp32S3::ResetHostState() noexcept
{
    *this = BatteryAdcEsp32S3{};
}

} // namespace gbx::bootloader::esp32s3
