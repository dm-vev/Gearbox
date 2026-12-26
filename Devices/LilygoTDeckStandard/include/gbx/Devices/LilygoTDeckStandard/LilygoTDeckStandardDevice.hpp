/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Devices
 * Module: GbxDeviceLilygoTDeckStandard
 * File:   LilygoTDeckStandardDevice.hpp
 *
 * Board assembly for the LilyGO T-Deck Standard variant (without GNSS receiver).
 * Demonstrates runtime capability discovery via HardwareInventory with zero
 * board-specific preprocessor conditionals. Zero heap allocation.
 */
#pragma once

#include "gbx/Devices/DeviceVariant.hpp"
#include "gbx/Kernel/Architecture/Realizations/EspressifEsp32S3/EspressifEsp32S3Realization.hpp"

namespace gbx::devices::lilygo_tdeck_standard
{

/// @brief LilyGO T-Deck Standard device variant (gnss_receiver remains nullptr).
class LilygoTDeckStandardDevice final : public IDeviceVariant
{
public:
    /// @brief Returns the human-readable board name.
    [[nodiscard]] std::string_view device_name() const noexcept override
    {
        return "LilyGO T-Deck (Standard)";
    }

    /// @brief Returns the board revision identifier.
    [[nodiscard]] std::string_view device_revision() const noexcept override { return "Std-v1"; }

    /// @brief Returns the ESP32-S3 architecture realization.
    [[nodiscard]] kernel::architecture::IArchitectureRealization&
    architecture_realization() noexcept override
    {
        return soc_;
    }

    /// @brief Returns the mutable hardware inventory populated by initialize_board().
    [[nodiscard]] HardwareInventory& hardware_inventory() noexcept override { return inventory_; }

    /// @brief Returns the read-only hardware inventory.
    [[nodiscard]] const HardwareInventory& hardware_inventory() const noexcept override
    {
        return inventory_;
    }

    /// @brief Initializes board rails, buses, and present peripherals.
    [[nodiscard]] foundation::Status initialize_board() noexcept override;

private:
    kernel::architecture::realizations::esp32s3::EspressifEsp32S3Realization soc_{};
    HardwareInventory inventory_{};
};

} // namespace gbx::devices::lilygo_tdeck_standard
