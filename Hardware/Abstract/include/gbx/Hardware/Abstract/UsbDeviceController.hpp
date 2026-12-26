/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Abstract
 * Module: GbxHardwareAbstract
 * File:   UsbDeviceController.hpp
 *
 * Abstract USB device controller contract supporting VBUS sensing, CDC-ACM
 * virtual serial console, and Mass Storage block bridging. Zero heap
 * allocation; VBUS callbacks may fire from interrupt context.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Hardware/Abstract/BlockStorageDevice.hpp"
#include "gbx/Hardware/Abstract/HardwareComponent.hpp"

namespace gbx::hardware::abstract
{

/// @brief Operating personality exposed by the USB device controller.
enum class UsbDeviceMode : std::uint8_t
{
    Disabled = 0,
    ChargingOnly = 1,
    CdcAcmSerial = 2,
    MassStorageBlockBridge = 3,
    CompositeConsoleMassStorage = 4,
};

/// @brief USB bus enumeration and link state.
enum class UsbLinkState : std::uint8_t
{
    DetachedNoVbus = 0,
    VbusPresentUnattached = 1,
    AttachedDefault = 2,
    Addressed = 3,
    ConfiguredActive = 4,
    BusSuspended = 5,
};

/// @brief Backing block storage binding for USB Mass Storage Class exposure.
struct UsbMassStorageLunBinding
{
    IBlockStorageDevice* backing_storage{nullptr};
    bool read_only{false};
    std::uint32_t expected_media_generation{0};
};

/// @brief Cumulative USB event, byte, block, and error counters.
struct UsbControllerStatistics
{
    std::uint32_t vbus_insertion_events{0};
    std::uint32_t bus_reset_events{0};
    std::uint32_t suspend_events{0};
    std::uint64_t cdc_rx_bytes{0};
    std::uint64_t cdc_tx_bytes{0};
    std::uint64_t mass_storage_blocks_read{0};
    std::uint64_t mass_storage_blocks_written{0};
    std::uint32_t endpoint_stall_or_protocol_errors{0};
};

/// @brief Callback invoked when VBUS power presence changes.
using UsbVbusChangeCallback = void (*)(void* context, bool vbus_present) noexcept;

/// @brief Abstract hardware contract for USB device-mode controllers.
class IUsbDeviceController : public IHardwareComponent
{
public:
    [[nodiscard]] HardwareClass hardware_class() const noexcept final
    {
        return HardwareClass::UsbController;
    }

    /// @brief Returns true when external USB VBUS power is detected.
    [[nodiscard]] virtual bool is_vbus_present() const noexcept = 0;

    /// @brief Returns the current USB link/enumeration state.
    [[nodiscard]] virtual UsbLinkState link_state() const noexcept = 0;

    /// @brief Returns the currently active USB device personality.
    [[nodiscard]] virtual UsbDeviceMode active_mode() const noexcept = 0;

    /// @brief Reconfigures the USB device mode and optional mass-storage LUN binding.
    [[nodiscard]] virtual foundation::Status
    configure_mode(UsbDeviceMode mode,
                   const UsbMassStorageLunBinding* mass_storage_lun = nullptr) noexcept = 0;

    /// @brief Services pending SCSI commands when operating in mass-storage mode.
    [[nodiscard]] virtual foundation::Status poll_mass_storage_io() noexcept = 0;

    /// @brief Returns true if the USB host issued an eject command for the LUN.
    [[nodiscard]] virtual bool was_mass_storage_ejected_by_host() const noexcept = 0;

    /// @brief Returns true when a host terminal has opened the CDC-ACM serial port.
    [[nodiscard]] virtual bool is_cdc_terminal_connected() const noexcept = 0;

    /// @brief Returns the line coding baud rate negotiated by the CDC-ACM host.
    [[nodiscard]] virtual std::uint32_t cdc_host_baud_rate() const noexcept = 0;

    /// @brief Writes bytes to the CDC-ACM TX endpoint up to timeout.
    [[nodiscard]] virtual foundation::Expected<std::size_t>
    cdc_write(std::span<const std::uint8_t> data, foundation::Duration timeout) noexcept = 0;

    /// @brief Reads bytes from the CDC-ACM RX endpoint up to timeout.
    [[nodiscard]] virtual foundation::Expected<std::size_t>
    cdc_read(std::span<std::uint8_t> out_buffer, foundation::Duration timeout) noexcept = 0;

    /// @brief Flushes pending CDC-ACM TX data to the host up to timeout.
    [[nodiscard]] virtual foundation::Status cdc_flush(foundation::Duration timeout) noexcept = 0;

    /// @brief Registers a callback notified on VBUS attachment or removal.
    [[nodiscard]] virtual foundation::Status
    register_vbus_callback(UsbVbusChangeCallback callback, void* callback_context) noexcept = 0;

    /// @brief Returns cumulative USB link and throughput counters.
    [[nodiscard]] virtual UsbControllerStatistics statistics() const noexcept = 0;
};

} // namespace gbx::hardware::abstract
