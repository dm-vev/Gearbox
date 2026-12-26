/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Abstract
 * Module: GbxHardwareAbstract
 * File:   ChargerController.hpp
 *
 * Abstract battery charger control and telemetry interface covering charge phase,
 * VBUS status, charge-current limits, and input-current limits. Zero dynamic
 * allocation; callable from non-ISR contexts only.
 */
#pragma once

#include <cstdint>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/HardwareComponent.hpp"

namespace gbx::hardware::abstract
{

/// @brief Active charging state-machine phase reported by the charger IC.
enum class BatteryChargePhase : std::uint8_t
{
    NotCharging = 0,
    TricklePrecharge = 1,
    FastConstantCurrent = 2,
    ConstantVoltageTaper = 3,
    ChargeComplete = 4,
    ThermalOrSafetyFault = 5,
};

/// @brief Point-in-time charger status and configured current limits.
struct ChargerTelemetry
{
    BatteryChargePhase phase{BatteryChargePhase::NotCharging};
    bool vbus_power_good{false};
    bool charging_enabled{true};
    std::uint16_t configured_charge_current_ma{500};
    std::uint16_t configured_input_limit_ma{500};
    std::uint16_t termination_voltage_mv{4200};
};

/// @brief Abstract hardware contract for Li-Ion/Li-Po battery charger controllers.
class IChargerController : public IHardwareComponent
{
public:
    [[nodiscard]] HardwareClass hardware_class() const noexcept final
    {
        return HardwareClass::BatteryCharger;
    }

    /// @brief Reads current charge phase, VBUS presence, and active current limits.
    [[nodiscard]] virtual foundation::Expected<ChargerTelemetry> read_telemetry() noexcept = 0;

    /// @brief Enables or disables battery charging output.
    [[nodiscard]] virtual foundation::Status set_charging_enabled(bool enabled) noexcept = 0;

    /// @brief Configures the constant-current battery charge limit in milliamps.
    [[nodiscard]] virtual foundation::Status
    set_charge_current_limit_ma(std::uint16_t current_ma) noexcept = 0;

    /// @brief Configures the external input (VBUS) current limit in milliamps.
    [[nodiscard]] virtual foundation::Status
    set_input_current_limit_ma(std::uint16_t current_ma) noexcept = 0;
};

} // namespace gbx::hardware::abstract
