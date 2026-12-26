/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Abstract
 * Module: GbxHardwareAbstract
 * File:   HardwareComponent.hpp
 *
 * Root lifecycle, classification, power-state, and health-reporting interface
 * inherited by every abstract bus controller and peripheral device registered in
 * a board's HardwareInventory. Zero dynamic allocation; non-ISR lifecycle calls.
 */
#pragma once

#include <cstdint>
#include <string_view>

#include "gbx/Foundation/Status.hpp"

namespace gbx::hardware::abstract
{

/// @brief Coarse functional class used for inventory discovery and diagnostics.
enum class HardwareClass : std::uint16_t
{
    BusController = 1,
    Display = 2,
    Keyboard = 3,
    Trackball = 4,
    TouchPanel = 5,
    LoraTransceiver = 6,
    BlockStorage = 7,
    AudioOutput = 8,
    AudioInput = 9,
    GnssReceiver = 10,
    BatteryFuelGauge = 11,
    UsbController = 12,
    CryptoAccelerator = 13,
    SerialPort = 14,
    PowerRail = 15,
    BatteryCharger = 16,
};

/// @brief Coarse power-management state shared by all hardware components.
enum class HardwarePowerState : std::uint8_t
{
    PoweredOff = 0,
    LowPowerStandby = 1,
    Active = 2,
};

/// @brief Self-reported operational health and error counters.
struct HardwareHealthReport
{
    bool operational{true};
    bool degraded{false};
    std::uint32_t recoverable_error_count{0};
    std::uint32_t fatal_error_count{0};
    std::int32_t last_error_status_raw{0};
};

/// @brief Base interface for every peripheral and bus controller in HardwareInventory.
class IHardwareComponent
{
public:
    virtual ~IHardwareComponent() = default;

    /// @brief Returns the component's functional hardware class.
    [[nodiscard]] virtual HardwareClass hardware_class() const noexcept = 0;

    /// @brief Returns a static human-readable identifier for this component.
    [[nodiscard]] virtual std::string_view component_name() const noexcept = 0;

    /// @brief Performs one-time hardware initialization and transitions to Active or Standby.
    [[nodiscard]] virtual foundation::Status initialize() noexcept = 0;

    /// @brief Transitions the component to target_state.
    [[nodiscard]] virtual foundation::Status
    set_power_state(HardwarePowerState target_state) noexcept = 0;

    /// @brief Returns the component's current power state.
    [[nodiscard]] virtual HardwarePowerState power_state() const noexcept = 0;

    /// @brief Returns a snapshot of operational health and accumulated error counts.
    [[nodiscard]] virtual HardwareHealthReport health_report() const noexcept
    {
        return HardwareHealthReport{};
    }
};

} // namespace gbx::hardware::abstract
