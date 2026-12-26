/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Controllers
 * Module: GbxHardwareControllers
 * File:   WakeSourceCoordinator.cpp
 *
 * Implementation of EXT0/EXT1 and RTC wake-mask evaluation, low-battery veto
 * filtering, and wake-cause decoding across board GPIO assignments.
 */

#include "gbx/Hardware/Controllers/WakeSourceCoordinator.hpp"

#include <array>

namespace gbx::hardware::controllers
{

WakeSourceCoordinator::WakeSourceCoordinator(const WakePinMapping& pins,
                                             const WakePolicyConfig& policy) noexcept
    : m_pins(pins)
    , m_policy(policy)
{
}

foundation::Status WakeSourceCoordinator::ConfigurePins(const WakePinMapping& pins) noexcept
{
    m_pins = pins;
    return foundation::Status::ok();
}

foundation::Status WakeSourceCoordinator::ConfigurePolicy(const WakePolicyConfig& policy) noexcept
{
    if (policy.criticalShutdownMv > policy.lowBatteryVetoMv)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_policy = policy;
    return foundation::Status::ok();
}

WakePinMapping WakeSourceCoordinator::PinMapping() const noexcept
{
    return m_pins;
}

WakePolicyConfig WakeSourceCoordinator::PolicyConfig() const noexcept
{
    return m_policy;
}

WakeEvaluationResult WakeSourceCoordinator::Evaluate(std::uint16_t batteryMv,
                                                     bool batteryReadingValid) const noexcept
{
    WakeEvaluationResult result{};
    if (batteryReadingValid && batteryMv <= m_policy.criticalShutdownMv)
    {
        result.sleepAllowed = false;
        result.lowBatteryVetoActive = true;
        result.criticalShutdownRequired = true;
        return result;
    }

    const bool lowBatteryVeto = batteryReadingValid && (batteryMv <= m_policy.lowBatteryVetoMv);
    result.lowBatteryVetoActive = lowBatteryVeto;

    CandidatePin radio{WakeTriggerId::RadioDio1, m_pins.radioDio1Gpio, m_pins.radioDio1ActiveHigh,
                       m_policy.enableRadioDio1 && IsValidGpioPin(m_pins.radioDio1Gpio)};
    CandidatePin trackball{
        WakeTriggerId::TrackballClick, m_pins.trackballClickGpio, m_pins.trackballClickActiveHigh,
        m_policy.enableTrackballClick && IsValidGpioPin(m_pins.trackballClickGpio)};
    CandidatePin keyboard{WakeTriggerId::KeyboardIrq, m_pins.keyboardIrqGpio,
                          m_pins.keyboardIrqActiveHigh,
                          m_policy.enableKeyboardIrq && IsValidGpioPin(m_pins.keyboardIrqGpio)};
    CandidatePin touch{WakeTriggerId::TouchIrq, m_pins.touchIrqGpio, m_pins.touchIrqActiveHigh,
                       m_policy.enableTouchIrq && IsValidGpioPin(m_pins.touchIrqGpio)};

    if (lowBatteryVeto)
    {
        if (radio.enabled)
        {
            radio.enabled = false;
            ++result.vetoedSourceCount;
        }
        if (keyboard.enabled)
        {
            keyboard.enabled = false;
            ++result.vetoedSourceCount;
        }
        if (touch.enabled)
        {
            touch.enabled = false;
            ++result.vetoedSourceCount;
        }
    }

    AssignWakeMasks(radio, trackball, keyboard, touch, result);

    if (m_policy.rtcTimerUs > 0U && !lowBatteryVeto)
    {
        result.maskConfig.enabled_sources.set(abstract::BoardWakeSourceBit::RtcScheduledTimer);
        result.maskConfig.rtc_timer_wakeup_microseconds = m_policy.rtcTimerUs;
    }
    else if (m_policy.rtcTimerUs > 0U && lowBatteryVeto)
    {
        ++result.vetoedSourceCount;
    }

    return result;
}

WakeTriggerId
WakeSourceCoordinator::DecodeWakeCause(const abstract::BoardWakeupMaskConfig& maskConfig,
                                       abstract::BoardWakeSourceMask latchedSources,
                                       std::uint64_t latchedExt1Mask) const noexcept
{
    if (latchedSources.has(abstract::BoardWakeSourceBit::Ext0SingleGpio) &&
        maskConfig.enabled_sources.has(abstract::BoardWakeSourceBit::Ext0SingleGpio))
    {
        const std::uint8_t ext0Pin = maskConfig.ext0_gpio_pin;
        if (ext0Pin == m_pins.radioDio1Gpio && IsValidGpioPin(ext0Pin))
        {
            return WakeTriggerId::RadioDio1;
        }
        if (ext0Pin == m_pins.trackballClickGpio && IsValidGpioPin(ext0Pin))
        {
            return WakeTriggerId::TrackballClick;
        }
        if (ext0Pin == m_pins.keyboardIrqGpio && IsValidGpioPin(ext0Pin))
        {
            return WakeTriggerId::KeyboardIrq;
        }
        if (ext0Pin == m_pins.touchIrqGpio && IsValidGpioPin(ext0Pin))
        {
            return WakeTriggerId::TouchIrq;
        }
    }

    if (latchedSources.has(abstract::BoardWakeSourceBit::Ext1GpioBitmask))
    {
        const std::uint64_t activeMask = latchedExt1Mask & maskConfig.ext1_gpio_bitmask;
        if (IsValidGpioPin(m_pins.radioDio1Gpio) &&
            (activeMask & (1ULL << m_pins.radioDio1Gpio)) != 0ULL)
        {
            return WakeTriggerId::RadioDio1;
        }
        if (IsValidGpioPin(m_pins.trackballClickGpio) &&
            (activeMask & (1ULL << m_pins.trackballClickGpio)) != 0ULL)
        {
            return WakeTriggerId::TrackballClick;
        }
        if (IsValidGpioPin(m_pins.keyboardIrqGpio) &&
            (activeMask & (1ULL << m_pins.keyboardIrqGpio)) != 0ULL)
        {
            return WakeTriggerId::KeyboardIrq;
        }
        if (IsValidGpioPin(m_pins.touchIrqGpio) &&
            (activeMask & (1ULL << m_pins.touchIrqGpio)) != 0ULL)
        {
            return WakeTriggerId::TouchIrq;
        }
    }

    if (latchedSources.has(abstract::BoardWakeSourceBit::RtcScheduledTimer))
    {
        return WakeTriggerId::RtcTimer;
    }
    return WakeTriggerId::None;
}

bool WakeSourceCoordinator::IsValidGpioPin(std::uint8_t gpio) noexcept
{
    return gpio < 64U;
}

void WakeSourceCoordinator::AssignWakeMasks(const CandidatePin& radio,
                                            const CandidatePin& trackball,
                                            const CandidatePin& keyboard, const CandidatePin& touch,
                                            WakeEvaluationResult& result) const noexcept
{
    const std::array<CandidatePin, 4> ordered =
        m_policy.preferExt0ForRadio
            ? std::array<CandidatePin, 4>{radio, trackball, keyboard, touch}
            : std::array<CandidatePin, 4>{trackball, radio, keyboard, touch};

    for (const CandidatePin& cand : ordered)
    {
        if (!cand.enabled)
        {
            continue;
        }
        if (!result.ext0Assigned)
        {
            result.ext0Assigned = true;
            result.ext0AssignedTrigger = cand.trigger;
            result.maskConfig.enabled_sources.set(abstract::BoardWakeSourceBit::Ext0SingleGpio);
            result.maskConfig.ext0_gpio_pin = cand.gpio;
            result.maskConfig.ext0_active_high = cand.activeHigh;
            continue;
        }

        const bool firstExt1 = (result.maskConfig.ext1_gpio_bitmask == 0ULL);
        if (firstExt1 || result.maskConfig.ext1_wake_on_any_high == cand.activeHigh)
        {
            result.maskConfig.enabled_sources.set(abstract::BoardWakeSourceBit::Ext1GpioBitmask);
            result.maskConfig.ext1_wake_on_any_high = cand.activeHigh;
            result.maskConfig.ext1_gpio_bitmask |= (1ULL << cand.gpio);
        }
    }
}

} // namespace gbx::hardware::controllers
