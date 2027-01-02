/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   PowerGovernor.hpp
 *
 * Dynamic power governor mapping idle duration, profile, battery state, and
 * workload hints onto MCU frequency, display, radio, and light-sleep targets.
 */
#pragma once

#include <cstdint>

#include "gbx/Environment/PowerProfileService/PowerProfileManager.hpp"

namespace gbx::environment::power_profile_service
{

/// Progressive power-saving tier selected by PowerGovernor::Evaluate().
enum class PowerTier : std::uint8_t
{
    Active = 0U,
    ReadingIdle = 1U,
    Dimmed = 2U,
    ScreenOffLightSleep = 3U,
    DeepStandby = 4U,
    Standby = 5U,
};

/// Requested LoRa radio duty-cycle mode for the current power tier.
enum class GovernorLoraMode : std::uint8_t
{
    Off = 0U,
    WarmSleep = 1U,
    RxDutyCycle = 2U,
    PowerSaveRx = 3U,
    BoostedRx = 4U,
};

/// Caller-supplied snapshot of idle timing, workload, and battery telemetry.
struct PowerGovernorInputs
{
    std::uint64_t nowMs{0ULL};
    std::uint64_t lastUserInputMs{0ULL};
    PowerProfileKind profile{PowerProfileKind::Normal};
    bool hasActiveAnimation{false};
    bool needsContinuousTick{false};
    bool needsGpsFix{false};
    bool usbCharging{false};
    std::uint16_t batteryMv{};
    std::uint8_t batteryPercent{};
    bool criticalBatteryShutdown{false};
    bool batteryValid{batteryMv != 0U};
    bool lowWarning{};
    bool manualSleep{};
    bool usbPresent{};
};

/// Hardware target recommendations computed for a single governor evaluation.
struct PowerTargetState
{
    PowerTier tier{PowerTier::Active};
    std::uint16_t targetCpuFreqMhz{160U};
    std::uint8_t targetBacklightPercent{65U};
    std::uint8_t targetKeyboardBacklight{0U};
    std::uint16_t inputPollIntervalMs{15U};
    bool displayIdle8Color{false};
    bool displaySleep{false};
    bool gpsEnabled{false};
    bool wifiAllowed{false};
    GovernorLoraMode loraMode{GovernorLoraMode::PowerSaveRx};
    bool enterLightSleep{false};
    std::uint32_t lightSleepSliceMs{0U};
    bool criticalShutdown{false};
    std::uint16_t estimatedCurrentMa{48U};
    std::uint32_t estimatedRemainingMinutes{};
};

/// Cumulative time spent in each power tier and wake transition counter.
struct PowerAutonomyStats
{
    std::uint64_t activeMs{0ULL};
    std::uint64_t readingIdleMs{0ULL};
    std::uint64_t dimmedMs{0ULL};
    std::uint64_t sleepMs{0ULL};
    std::uint32_t wakeTransitions{0U};
};

/// Dynamic power governor mapping idle duration, profile, battery, and workload
/// onto MCU frequency, display, radio, and light-sleep targets.
class PowerGovernor
{
public:
    [[nodiscard]] PowerTargetState Evaluate(const PowerGovernorInputs& inputs) noexcept;
    [[nodiscard]] static std::uint16_t EstimateCurrentMa(const PowerTargetState& state) noexcept;
    [[nodiscard]] static std::uint32_t EstimateRemainingMinutes(std::uint8_t batteryPercent,
                                                                std::uint16_t currentMa) noexcept;
    [[nodiscard]] static const char* TierShortLabel(PowerTier tier) noexcept;
    [[nodiscard]] const PowerAutonomyStats& Stats() const noexcept { return m_stats; }
    [[nodiscard]] PowerTier CurrentTier() const noexcept { return m_currentTier; }
    void Reset() noexcept;

private:
    PowerTier m_currentTier{PowerTier::Active};
    std::uint64_t m_lastEvalMs{0ULL};
    bool m_hasEvaluated{false};
    PowerAutonomyStats m_stats{};
};

} // namespace gbx::environment::power_profile_service
