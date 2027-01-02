/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloaderEsp32S3Drivers
 * File:   BatteryAdcEsp32S3.hpp
 *
 * eFuse BLOCK2-calibrated ADC1 battery gauge, nonlinear LiPo OCV -> SoC curve,
 * USB activity and voltage-trend charging inference, 15%/5% warning states, and one-shot pre-cutoff
 * filesystem sync callback prior to 3.30 V auto-cutoff.
 */

#pragma once

#include <cstdint>

#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader::esp32s3
{

enum class BatteryWarningLevel : u8
{
    Normal = 0U,
    Low15Pct = 1U,
    Critical5Pct = 2U,
    AutoCutoff = 3U,
};

struct AdcCalibrationParams
{
    u16 initCodeAtten3{0U};
    u16 calVolAtten3Mv{2000U};
    u16 fullScaleMv{3100U};
    std::int16_t offsetMv{0};
    bool efuseValid{false};
};

struct BatteryReading
{
    u16 voltageMv{};
    u8 percent{};
    bool charging{false};
    bool lowWarning{false};
    bool criticalShutdown{false};
    bool valid{false};
    bool criticalWarning{false};
    bool usbPresent{false};
    BatteryWarningLevel warningLevel{BatteryWarningLevel::Normal};
};

class BatteryAdcEsp32S3
{
public:
    using PreCutoffSyncCallback = void (*)(void* ctx) noexcept;

    static constexpr u8 kLowWarnPct = 15U;
    static constexpr u8 kCriticalWarnPct = 5U;
    static constexpr u16 kAutoCutoffMv = 3300U;

    constexpr BatteryAdcEsp32S3() noexcept = default;

    static BatteryAdcEsp32S3& Instance() noexcept;

    void Init() noexcept;
    [[nodiscard]] BatteryReading Sample() noexcept;

    /// @brief Registers a flush/sync hook invoked once before 3.30 V auto-cutoff.
    void SetPreCutoffSyncCallback(PreCutoffSyncCallback cb, void* ctx) noexcept;

    /// @brief Decodes ESP32-S3 BLOCK2 (`EFUSE_RD_SYS_PART1_DATA0..7`) ADC1 11 dB calibration.
    [[nodiscard]] static AdcCalibrationParams
    DecodeEfuseAdc1Calibration(const u32 sysPart1Words[8]) noexcept;

    /// @brief Converts a 12-bit ADC1 raw sample to calibrated battery millivolts (2:1 divider).
    [[nodiscard]] static u16 RawToCalibratedBatteryMv(u16 raw,
                                                      const AdcCalibrationParams& cal) noexcept;

    /// @brief Maps LiPo open-circuit voltage (mV) to nonlinear state-of-charge percentage.
    [[nodiscard]] static u8 VoltageMvToPercent(u16 mv) noexcept;

    [[nodiscard]] const BatteryReading& LastReading() const noexcept;
    [[nodiscard]] const AdcCalibrationParams& Calibration() const noexcept { return m_cal; }
    [[nodiscard]] bool PreCutoffSyncInvoked() const noexcept { return m_preCutoffSynced; }

    void InjectHostSampleMv(u16 mv) noexcept;
    void SetHostUsbPresent(bool present) noexcept;
    void ResetHostState() noexcept;

private:
    [[nodiscard]] BatteryReading Classify(u16 instantMv, bool usbPresent) noexcept;
    void LoadEfuseCalibration() noexcept;
    [[nodiscard]] u16 ReadSingleRawSample() const noexcept;
    [[nodiscard]] u16 SampleInstantVoltageMv() noexcept;
    [[nodiscard]] bool DetectUsbVbusActivity() noexcept;
    [[nodiscard]] bool UpdateChargingDetector(u16 instantMv, u16 filteredMv,
                                              bool usbPresent) noexcept;

    BatteryReading m_lastReading{};
    AdcCalibrationParams m_cal{};
    PreCutoffSyncCallback m_preCutoffCb{nullptr};
    void* m_preCutoffCtx{nullptr};
    u16 m_emaMv{};
    u16 m_prevInstantMv{};
    u16 m_deltaAnchorMv{};
    u16 m_hostSampleMv{};
    u16 m_lastUsbFrameNum{0U};
    u8 m_positiveDeltaStreak{};
    u8 m_trendSamples{};
    bool m_rising{};
    bool m_full{};
    bool m_low{};
    bool m_critical{};
    u8 m_criticalStreak{0U};
    bool m_initialized{false};
    bool m_hasEma{false};
    bool m_hostUsbPresent{false};
    bool m_preCutoffSynced{false};
};

} // namespace gbx::bootloader::esp32s3
