/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Abstract
 * Module: GbxHardwareAbstract
 * File:   BatteryFuelGauge.hpp
 *
 * Abstract battery telemetry interface exposing voltage, current, state of
 * charge, thermal state, and low-voltage alert thresholds. Zero allocation;
 * intended for non-ISR polling contexts.
 */
#pragma once

#include <cstdint>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/HardwareComponent.hpp"

namespace gbx::hardware::abstract
{

/// @brief Point-in-time battery measurement snapshot.
struct BatteryReading
{
    std::uint16_t voltage_mv{0};
    std::int16_t current_ma{0};
    std::uint8_t state_of_charge_percent{0};
    bool external_power_present{false};
    bool charging{false};
    std::int16_t temperature_deci_celsius{250};
    std::uint16_t estimated_remaining_minutes{0};
};

/// @brief Abstract hardware contract for battery fuel-gauge sensors and ADC estimators.
class IBatteryFuelGauge : public IHardwareComponent
{
public:
    [[nodiscard]] HardwareClass hardware_class() const noexcept final
    {
        return HardwareClass::BatteryFuelGauge;
    }

    /// @brief Samples current battery voltage, current, SOC, and temperature.
    [[nodiscard]] virtual foundation::Expected<BatteryReading> sample() noexcept = 0;

    /// @brief Configures the low-voltage warning threshold in millivolts.
    [[nodiscard]] virtual foundation::Status
    set_low_voltage_warning_mv(std::uint16_t threshold_mv) noexcept = 0;

    /// @brief Returns the active low-voltage warning threshold in millivolts.
    [[nodiscard]] virtual std::uint16_t low_voltage_warning_mv() const noexcept = 0;
};

} // namespace gbx::hardware::abstract
