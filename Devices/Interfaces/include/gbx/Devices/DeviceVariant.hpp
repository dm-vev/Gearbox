/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Devices
 * Module: GbxDevicesInterfaces
 * File:   DeviceVariant.hpp
 *
 * Top-level board assembly contract pairing an IArchitectureRealization (SoC)
 * with its populated HardwareInventory. Portable kernel code boots exclusively
 * against this interface with zero board-specific conditionals.
 */
#pragma once

#include <string_view>

#include "gbx/Devices/HardwareInventory.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/Architecture/ArchitectureRealization.hpp"

namespace gbx::devices
{

/// @brief Abstract board variant uniting SoC realization and wired peripheral inventory.
class IDeviceVariant
{
public:
    virtual ~IDeviceVariant() = default;

    /// @brief Returns the human-readable board name.
    [[nodiscard]] virtual std::string_view device_name() const noexcept = 0;

    /// @brief Returns the board revision string.
    [[nodiscard]] virtual std::string_view device_revision() const noexcept = 0;

    /// @brief Returns the SoC architecture realization for this board.
    [[nodiscard]] virtual kernel::architecture::IArchitectureRealization&
    architecture_realization() noexcept = 0;

    /// @brief Returns the mutable hardware inventory populated during boot.
    [[nodiscard]] virtual HardwareInventory& hardware_inventory() noexcept = 0;

    /// @brief Returns the read-only hardware inventory.
    [[nodiscard]] virtual const HardwareInventory& hardware_inventory() const noexcept = 0;

    /// @brief Latches board power rails, initializes bus arbiters, and populates HardwareInventory.
    [[nodiscard]] virtual foundation::Status initialize_board() noexcept = 0;
};

} // namespace gbx::devices
