/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Devices
 * Module: GbxDeviceHostSimulator
 * File:   HostSimulatorDevice.hpp
 *
 * Host simulator board assembly binding HostPosixRealization with virtual display,
 * UDP-backed LoRa, and file-backed block storage peripherals. All members are
 * statically embedded with zero dynamic allocation.
 */
#pragma once

#include "gbx/Devices/DeviceVariant.hpp"
#include "gbx/Hardware/Realizations/Virtual/HostVirtualPeripherals.hpp"
#include "gbx/Kernel/Architecture/Realizations/HostPosixSoC/HostPosixRealization.hpp"

namespace gbx::devices::host_simulator
{

/// @brief Linux host simulator device variant with virtual peripherals.
class HostSimulatorDevice final : public IDeviceVariant
{
public:
    /// @brief Returns the human-readable simulator board name.
    [[nodiscard]] std::string_view device_name() const noexcept override
    {
        return "Gearbox6 Host Simulator";
    }

    /// @brief Returns the simulator revision identifier.
    [[nodiscard]] std::string_view device_revision() const noexcept override { return "Host-v1"; }

    /// @brief Returns the POSIX host architecture realization.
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

    /// @brief Initializes virtual peripherals and registers them in the inventory.
    [[nodiscard]] foundation::Status initialize_board() noexcept override;

private:
    kernel::architecture::realizations::host::HostPosixRealization soc_{};
    hardware::realizations::virtual_hw::VirtualRgb565Display display_{};
    hardware::realizations::virtual_hw::VirtualUdpLoraTransceiver lora_{};
    hardware::realizations::virtual_hw::VirtualFileBlockStorage sd_storage_{};
    hardware::realizations::virtual_hw::VirtualFileBlockStorage flash_storage_{};
    HardwareInventory inventory_{};
};

} // namespace gbx::devices::host_simulator
