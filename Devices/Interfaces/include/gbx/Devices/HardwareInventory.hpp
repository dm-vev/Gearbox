/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Devices
 * Module: GbxDevicesInterfaces
 * File:   HardwareInventory.hpp
 *
 * Fixed-capacity, typed peripheral registry populated by an IDeviceVariant at boot.
 * Enables portable kernel subsystems to discover optional hardware dynamically without
 * conditional compilation macros. Zero heap allocation; non-owning raw pointers.
 */
#pragma once

#include <cstddef>
#include <span>

#include "gbx/Foundation/FixedVector.hpp"
#include "gbx/Hardware/Abstract/AudioInputDevice.hpp"
#include "gbx/Hardware/Abstract/AudioOutputDevice.hpp"
#include "gbx/Hardware/Abstract/BatteryFuelGauge.hpp"
#include "gbx/Hardware/Abstract/BlockStorageDevice.hpp"
#include "gbx/Hardware/Abstract/ChargerController.hpp"
#include "gbx/Hardware/Abstract/DisplayDevice.hpp"
#include "gbx/Hardware/Abstract/GnssReceiver.hpp"
#include "gbx/Hardware/Abstract/HardwareComponent.hpp"
#include "gbx/Hardware/Abstract/InputDevices.hpp"
#include "gbx/Hardware/Abstract/LoraTransceiver.hpp"
#include "gbx/Hardware/Abstract/PowerRailLatch.hpp"

namespace gbx::devices
{

/// @brief Typed, queryable list of hardware components exposed by a board variant.
/// @note Populated single-threaded during board initialization; slots are nullable when absent.
class HardwareInventory
{
public:
    /// @brief Maximum number of generic components stored in the flat registry.
    static constexpr std::size_t kMaxComponents = 24;

    hardware::abstract::IDisplayDevice* primary_display{nullptr};
    hardware::abstract::IKeyboardDevice* primary_keyboard{nullptr};
    hardware::abstract::ITrackballDevice* primary_trackball{nullptr};
    hardware::abstract::ITouchPanelDevice* primary_touch_panel{nullptr};
    hardware::abstract::ILoraTransceiver* primary_lora_transceiver{nullptr};
    hardware::abstract::IBlockStorageDevice* removable_sd_storage{nullptr};
    hardware::abstract::IBlockStorageDevice* internal_flash_storage{nullptr};
    hardware::abstract::IAudioOutputDevice* audio_output{nullptr};
    hardware::abstract::IAudioInputDevice* audio_input{nullptr};
    hardware::abstract::IGnssReceiver* gnss_receiver{nullptr};
    hardware::abstract::IBatteryFuelGauge* battery_fuel_gauge{nullptr};

    /// @brief Appends a non-owning component pointer to the inventory.
    /// @return false when kMaxComponents capacity has been reached.
    bool register_component(hardware::abstract::IHardwareComponent& component) noexcept
    {
        return all_components_.push_back(&component);
    }

    /// @brief Returns a read-only span over all registered hardware components.
    [[nodiscard]] std::span<hardware::abstract::IHardwareComponent* const>
    components() const noexcept
    {
        return std::span<hardware::abstract::IHardwareComponent* const>{all_components_.data(),
                                                                        all_components_.size()};
    }

private:
    foundation::FixedVector<hardware::abstract::IHardwareComponent*, kMaxComponents>
        all_components_{};
};

} // namespace gbx::devices
