/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   PowerGovernor.cpp
 *
 * Implementation of tiered power target evaluation, current draw estimation,
 * and remaining runtime calculation for PowerGovernor. Zero heap.
 */
#include "gbx/Environment/PowerProfileService/PowerGovernor.hpp"

#include <array>

namespace gbx::environment::power_profile_service
{
namespace
{

constexpr std::uint64_t kActiveIdleThresholdMs = 3'000ULL;
constexpr std::uint64_t kDeepStandbyExtraMs = 300'000ULL;
constexpr std::uint64_t kStandbyMs = 3'000ULL;
constexpr std::uint8_t kLowBatterySaverPercent = 15U;
constexpr std::uint8_t kDimBacklightPercent = 12U;
constexpr std::uint8_t kActiveKeyboardBacklight = 120U;
constexpr std::uint64_t kBatteryCapacityMah = 2'000ULL;

struct ProfileTimings
{
    std::uint64_t dimTimeoutMs;
    std::uint64_t sleepTimeoutMs;
    std::uint8_t backlightPercent;
};

constexpr std::array<ProfileTimings, PowerProfileManager::kProfileCount> kProfileTimings{{
    {20'000ULL, 60'000ULL, 65U}, // Normal
    {15'000ULL, 45'000ULL, 50U}, // Silent
    {12'000ULL, 30'000ULL, 40U}, // Meeting
    {30'000ULL, 90'000ULL, 85U}, // FieldMesh
    {12'000ULL, 30'000ULL, 50U}, // Airplane
    {8'000ULL, 20'000ULL, 25U},  // BatterySaver
}};

[[nodiscard]] const ProfileTimings& TimingsFor(PowerProfileKind profile) noexcept
{
    const auto idx = static_cast<std::size_t>(profile);
    return (idx < kProfileTimings.size()) ? kProfileTimings[idx] : kProfileTimings[0];
}

[[nodiscard]] PowerProfileKind ResolveEffectiveProfile(const PowerGovernorInputs& inputs) noexcept
{
    // Low battery forces BatterySaver unless Airplane mode already enforces silence.
    if (inputs.batteryValid && !inputs.usbCharging &&
        (inputs.lowWarning || inputs.batteryPercent <= kLowBatterySaverPercent) &&
        inputs.profile != PowerProfileKind::Airplane)
    {
        return PowerProfileKind::BatterySaver;
    }
    return inputs.profile;
}

[[nodiscard]] GovernorLoraMode StandardLoraModeFor(PowerProfileKind profile) noexcept
{
    return (profile == PowerProfileKind::Airplane)
               ? GovernorLoraMode::Off
               : ((profile == PowerProfileKind::FieldMesh) ? GovernorLoraMode::PowerSaveRx
                                                           : GovernorLoraMode::RxDutyCycle);
}

[[nodiscard]] bool IsSleepTier(PowerTier tier) noexcept
{
    return tier == PowerTier::ScreenOffLightSleep || tier == PowerTier::DeepStandby;
}

void AccumulateTierTime(PowerAutonomyStats& stats, PowerTier tier, std::uint64_t deltaMs) noexcept
{
    switch (tier)
    {
    case PowerTier::Active:
        stats.activeMs += deltaMs;
        break;
    case PowerTier::ReadingIdle:
        stats.readingIdleMs += deltaMs;
        break;
    case PowerTier::Dimmed:
        stats.dimmedMs += deltaMs;
        break;
    case PowerTier::Standby:
    case PowerTier::ScreenOffLightSleep:
    case PowerTier::DeepStandby:
        stats.sleepMs += deltaMs;
        break;
    }
}

void PopulateAwakeTier(PowerTargetState& state, const PowerGovernorInputs& inputs,
                       PowerProfileKind effective, const ProfileTimings& timings,
                       std::uint64_t idleMs) noexcept
{
    state.gpsEnabled = inputs.needsGpsFix && (effective != PowerProfileKind::Airplane);
    state.wifiAllowed =
        (effective != PowerProfileKind::Airplane) && (effective != PowerProfileKind::BatterySaver);
    state.loraMode = StandardLoraModeFor(effective);

    if (idleMs < kActiveIdleThresholdMs || inputs.hasActiveAnimation || inputs.needsContinuousTick)
    {
        state.tier = PowerTier::Active;
        const bool isSaver = (effective == PowerProfileKind::BatterySaver);
        state.targetCpuFreqMhz = isSaver ? 160U : 240U;
        state.targetBacklightPercent = timings.backlightPercent;
        state.targetKeyboardBacklight = isSaver ? 0U : kActiveKeyboardBacklight;
        state.inputPollIntervalMs = inputs.hasActiveAnimation ? 4U : 15U;
        state.displayIdle8Color = false;
        return;
    }

    state.targetCpuFreqMhz = 40U;
    state.targetKeyboardBacklight = 0U;
    if (idleMs < timings.dimTimeoutMs)
    {
        state.tier = PowerTier::ReadingIdle;
        state.targetBacklightPercent = timings.backlightPercent;
        state.inputPollIntervalMs = 45U;
        state.displayIdle8Color = false;
        return;
    }

    state.tier = PowerTier::Dimmed;
    state.targetBacklightPercent = kDimBacklightPercent;
    state.inputPollIntervalMs = 80U;
    state.displayIdle8Color = true;
}

void PopulateSleepTier(PowerTargetState& state, const PowerGovernorInputs& inputs,
                       PowerProfileKind effective, std::uint64_t idleMs,
                       std::uint64_t sleepTimeoutMs) noexcept
{
    state.targetCpuFreqMhz = 40U;
    state.targetBacklightPercent = 0U;
    state.displaySleep = true;
    state.loraMode = StandardLoraModeFor(effective);
    // A dark, awake interval allows a short interruption without suspending either core.
    if (inputs.usbCharging || inputs.usbPresent ||
        (!inputs.manualSleep && idleMs < sleepTimeoutMs + kStandbyMs))
    {
        state.tier = PowerTier::Standby;
        state.inputPollIntervalMs = 40U;
        return;
    }
    state.enterLightSleep = true;
    const bool deepEligible =
        effective == PowerProfileKind::Airplane || effective == PowerProfileKind::BatterySaver;
    if (deepEligible && idleMs >= (sleepTimeoutMs + kDeepStandbyExtraMs))
    {
        state.tier = PowerTier::DeepStandby;
        state.loraMode = (effective == PowerProfileKind::Airplane) ? GovernorLoraMode::Off
                                                                   : GovernorLoraMode::WarmSleep;
        state.lightSleepSliceMs = 250U;
        state.inputPollIntervalMs = 250U;
        return;
    }

    state.tier = PowerTier::ScreenOffLightSleep;
    // GPIO46 is not a reliable keyboard IRQ. Cap RTC sleep at the I2C poll deadline.
    state.lightSleepSliceMs = 150U;
    state.inputPollIntervalMs = 150U;
}

} // namespace

PowerTargetState PowerGovernor::Evaluate(const PowerGovernorInputs& inputs) noexcept
{
    if (m_hasEvaluated && inputs.nowMs > m_lastEvalMs)
    {
        AccumulateTierTime(m_stats, m_currentTier, inputs.nowMs - m_lastEvalMs);
    }

    const PowerProfileKind effective = ResolveEffectiveProfile(inputs);
    const ProfileTimings& timings = TimingsFor(effective);
    const std::uint64_t idleMs =
        (inputs.nowMs >= inputs.lastUserInputMs) ? (inputs.nowMs - inputs.lastUserInputMs) : 0ULL;
    const std::uint64_t sleepTimeoutMs =
        inputs.usbCharging ? (timings.sleepTimeoutMs * 2ULL) : timings.sleepTimeoutMs;

    PowerTargetState state{};
    // The ADC has already checked three consecutive valid samples. Never bypass its debounce.
    state.criticalShutdown = inputs.batteryValid && inputs.criticalBatteryShutdown &&
                             !inputs.usbCharging && !inputs.usbPresent;

    const bool forceAwake =
        idleMs < kActiveIdleThresholdMs || inputs.hasActiveAnimation || inputs.needsContinuousTick;
    if (!inputs.manualSleep && (forceAwake || idleMs < sleepTimeoutMs))
    {
        PopulateAwakeTier(state, inputs, effective, timings, idleMs);
    }
    else
    {
        PopulateSleepTier(state, inputs, effective, idleMs, sleepTimeoutMs);
    }

    state.estimatedCurrentMa = EstimateCurrentMa(state);
    state.estimatedRemainingMinutes =
        inputs.batteryValid && !inputs.usbCharging
            ? EstimateRemainingMinutes(inputs.batteryPercent, state.estimatedCurrentMa)
            : 0U;

    if (m_hasEvaluated && IsSleepTier(m_currentTier) && !IsSleepTier(state.tier))
    {
        m_stats.wakeTransitions += 1U;
    }
    m_currentTier = state.tier;
    m_lastEvalMs = inputs.nowMs;
    m_hasEvaluated = true;
    return state;
}

std::uint16_t PowerGovernor::EstimateCurrentMa(const PowerTargetState& state) noexcept
{
    std::uint32_t totalMa = 0U;
    if (IsSleepTier(state.tier))
    {
        totalMa += 1U;
    }
    else if (state.targetCpuFreqMhz <= 40U)
    {
        totalMa += 14U;
    }
    else if (state.targetCpuFreqMhz <= 80U)
    {
        totalMa += 28U;
    }
    else if (state.targetCpuFreqMhz <= 160U)
    {
        totalMa += 44U;
    }
    else
    {
        totalMa += 65U;
    }

    if (!state.displaySleep)
    {
        const std::uint32_t bl =
            (state.targetBacklightPercent > 100U) ? 100U : state.targetBacklightPercent;
        totalMa += (state.displayIdle8Color ? 6U : 14U) + ((bl * 70U) / 100U);
    }

    static constexpr std::array<std::uint16_t, 5> kLoraCurrentMa{0U, 0U, 1U, 5U, 8U};
    const auto loraIdx = static_cast<std::size_t>(state.loraMode);
    if (loraIdx < kLoraCurrentMa.size())
    {
        totalMa += kLoraCurrentMa[loraIdx];
    }

    totalMa += state.gpsEnabled ? 24U : 0U;
    totalMa += (state.wifiAllowed && state.tier == PowerTier::Active) ? 35U : 0U;
    return static_cast<std::uint16_t>(totalMa);
}

std::uint32_t PowerGovernor::EstimateRemainingMinutes(std::uint8_t batteryPercent,
                                                      std::uint16_t currentMa) noexcept
{
    const std::uint64_t pct =
        (batteryPercent > 100U) ? 100ULL : static_cast<std::uint64_t>(batteryPercent);
    // Clamp denominator to 1 mA so remaining-time math can never divide by zero.
    const std::uint64_t denomMa = (currentMa == 0U) ? 1ULL : static_cast<std::uint64_t>(currentMa);
    return static_cast<std::uint32_t>((kBatteryCapacityMah * pct * 60ULL) / (100ULL * denomMa));
}

const char* PowerGovernor::TierShortLabel(PowerTier tier) noexcept
{
    static constexpr std::array<const char*, 6> kLabels{"Act", "Idle", "Dim",
                                                        "Slp", "Deep", "Standby"};
    const auto idx = static_cast<std::size_t>(tier);
    return (idx < kLabels.size()) ? kLabels[idx] : "Act";
}

void PowerGovernor::Reset() noexcept
{
    m_currentTier = PowerTier::Active;
    m_lastEvalMs = 0ULL;
    m_hasEvaluated = false;
    m_stats = PowerAutonomyStats{};
}

} // namespace gbx::environment::power_profile_service
