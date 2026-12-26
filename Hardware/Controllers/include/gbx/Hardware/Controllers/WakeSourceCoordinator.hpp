/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Controllers
 * Module: GbxHardwareControllers
 * File:   WakeSourceCoordinator.hpp
 *
 * Deterministic EXT0/EXT1 and RTC-timer wakeup mask synthesizer with battery
 * brownout veto logic. Decouples logical wake triggers (radio DIO1, keyboard
 * IRQ, trackball click, touch IRQ, scheduled timer) from board GPIO wiring.
 *
 * Invariants:
 *   - `criticalShutdownMv <= lowBatteryVetoMv` enforced by `ConfigurePolicy()`.
 *   - Zero dynamic allocation; pure policy evaluation over value structs.
 *
 * Concurrency:
 *   - `Evaluate()` and `DecodeWakeCause()` are `const` and reentrant.
 */

#pragma once

#include <cstdint>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/PowerRailLatch.hpp"

namespace gbx::hardware::controllers
{

/// @brief Logical wake trigger identifiers independent of board GPIO wiring.
enum class WakeTriggerId : std::uint8_t
{
    None = 0,           ///< Unknown or unmapped wake cause.
    RadioDio1 = 1,      ///< Sub-GHz radio packet/CAD interrupt.
    KeyboardIrq = 2,    ///< Keyboard controller interrupt.
    TrackballClick = 3, ///< User center-button press.
    TouchIrq = 4,       ///< Capacitive touch panel interrupt.
    RtcTimer = 5,       ///< Scheduled RTC alarm wakeup.
};

/// @brief Board-supplied GPIO assignments and active polarity for wakeup routing.
///
/// Set a GPIO pin to `kUnmappedGpio` (`0xFF`) if the board lacks that wake wire.
struct WakePinMapping
{
    static constexpr std::uint8_t kUnmappedGpio = 0xFFU;

    std::uint8_t radioDio1Gpio{45U};             ///< Radio DIO1 wake pin.
    std::uint8_t keyboardIrqGpio{kUnmappedGpio}; ///< Optional keyboard IRQ pin.
    std::uint8_t trackballClickGpio{0U};         ///< Center-button wake pin.
    std::uint8_t touchIrqGpio{16U};              ///< Capacitive touch INT pin.
    bool radioDio1ActiveHigh{true};              ///< Radio DIO1 active polarity.
    bool keyboardIrqActiveHigh{false};           ///< Keyboard IRQ active polarity.
    bool trackballClickActiveHigh{false};        ///< Trackball click active polarity.
    bool touchIrqActiveHigh{false};              ///< Touch INT active polarity.
};

/// @brief Sleep policy and battery voltage thresholds governing wakeup veto behavior.
struct WakePolicyConfig
{
    bool enableRadioDio1{true};               ///< Allow radio packet wakes.
    bool enableKeyboardIrq{true};             ///< Allow keyboard wakes if wired.
    bool enableTrackballClick{true};          ///< Allow manual click wake.
    bool enableTouchIrq{false};               ///< Allow touch wake (default off).
    bool preferExt0ForRadio{true};            ///< Assign EXT0 to radio before button.
    std::uint64_t rtcTimerUs{0U};             ///< Optional RTC wake delay (0 = off).
    std::uint16_t lowBatteryVetoMv{3'300U};   ///< Suppress non-manual wakes below this.
    std::uint16_t criticalShutdownMv{3'150U}; ///< Disallow sleep; trigger power-off.
};

/// @brief Computed EXT0/EXT1 wake mask configuration and power-gate verdict.
struct WakeEvaluationResult
{
    abstract::BoardWakeupMaskConfig maskConfig{}; ///< Hardware wake mask to program.
    bool sleepAllowed{true};                      ///< False when critical shutdown required.
    bool lowBatteryVetoActive{false};             ///< True when battery vetoed wakes.
    bool criticalShutdownRequired{false};         ///< True when battery <= critical threshold.
    bool ext0Assigned{false};                     ///< True if EXT0 pin was selected.
    WakeTriggerId ext0AssignedTrigger{WakeTriggerId::None}; ///< Trigger owning EXT0.
    std::uint8_t vetoedSourceCount{0U}; ///< Number of sources suppressed by veto.
};

/// @brief Computes deterministic EXT0/EXT1 and RTC wakeup masks with battery veto rules.
class WakeSourceCoordinator
{
public:
    /// @brief Constructs a coordinator with board pin mapping and sleep policy.
    WakeSourceCoordinator(const WakePinMapping& pins = {},
                          const WakePolicyConfig& policy = {}) noexcept;

    /// @brief Updates board GPIO wake pin assignments.
    [[nodiscard]] foundation::Status ConfigurePins(const WakePinMapping& pins) noexcept;

    /// @brief Validates and updates wake policy (`criticalShutdownMv <= lowBatteryVetoMv`).
    [[nodiscard]] foundation::Status ConfigurePolicy(const WakePolicyConfig& policy) noexcept;

    /// @brief Returns the active GPIO wake pin mapping.
    [[nodiscard]] WakePinMapping PinMapping() const noexcept;

    /// @brief Returns the active wake policy configuration.
    [[nodiscard]] WakePolicyConfig PolicyConfig() const noexcept;

    /// @brief Evaluates active wake sources under the given battery millivolt reading.
    ///
    /// When `batteryReadingValid` is false, battery voltage veto checks are skipped.
    [[nodiscard]] WakeEvaluationResult Evaluate(std::uint16_t batteryMv,
                                                bool batteryReadingValid = true) const noexcept;

    /// @brief Identifies the highest-priority wake trigger matching latched hardware flags.
    [[nodiscard]] WakeTriggerId DecodeWakeCause(const abstract::BoardWakeupMaskConfig& maskConfig,
                                                abstract::BoardWakeSourceMask latchedSources,
                                                std::uint64_t latchedExt1Mask) const noexcept;

private:
    struct CandidatePin
    {
        WakeTriggerId trigger{WakeTriggerId::None};
        std::uint8_t gpio{WakePinMapping::kUnmappedGpio};
        bool activeHigh{false};
        bool enabled{false};
    };

    [[nodiscard]] static bool IsValidGpioPin(std::uint8_t gpio) noexcept;
    void AssignWakeMasks(const CandidatePin& radio, const CandidatePin& trackball,
                         const CandidatePin& keyboard, const CandidatePin& touch,
                         WakeEvaluationResult& result) const noexcept;

    WakePinMapping m_pins{};
    WakePolicyConfig m_policy{};
};

} // namespace gbx::hardware::controllers
