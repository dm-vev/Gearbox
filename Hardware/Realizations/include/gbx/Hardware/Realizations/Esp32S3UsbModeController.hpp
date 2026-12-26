/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3UsbModeController.hpp
 *
 * OS-runtime switchable USB-C controller supporting Charge-Only isolation,
 * USB Mass Storage (BOT+SCSI), CDC-ACM Serial Shell, Composite mode, and
 * decoupled one-shot Fastboot Boot Control Block (BCB) handoff.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero FreeRTOS, zero heap.
 *   - Uses native USB D- (GPIO 19) / D+ (GPIO 20); never touches GPIO 26..37.
 *   - Fastboot BCB latching is injected via callback to avoid coupling Hardware/
 *     to Bootloader/.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/UsbDeviceController.hpp"
#include "gbx/Hardware/Realizations/UsbCdcSerial.hpp"
#include "gbx/Hardware/Realizations/UsbMassStorageBot.hpp"

namespace gbx::hardware::realizations
{

/// @brief Platform callback writing a one-shot Fastboot latch into persistent BCB storage.
using FastbootBcbLatchCallback = foundation::Status (*)(void* context,
                                                        std::uint32_t reasonCode) noexcept;

/// @brief ESP32-S3 runtime USB-C mode controller implementing `IUsbDeviceController`.
class Esp32S3UsbModeController final : public abstract::IUsbDeviceController
{
public:
    static constexpr std::uint8_t kUsbDmGpio = 19U;
    static constexpr std::uint8_t kUsbDpGpio = 20U;
    static constexpr std::uint16_t kVendorId = 0x303AU;
    static constexpr std::uint16_t kProductIdCdc = 0x4001U;
    static constexpr std::uint16_t kProductIdMsc = 0x4002U;
    static constexpr std::uint16_t kProductIdComposite = 0x4003U;

    Esp32S3UsbModeController() noexcept = default;

    /// @brief Binds the caller-supplied 512-byte sector bounce buffer required for MSC mode.
    [[nodiscard]] foundation::Status
    BindMscBounceBuffer(std::span<std::uint8_t> bounceBuffer) noexcept;

    /// @brief Registers a platform hook that persists a one-shot Fastboot BCB request.
    void RegisterFastbootLatchCallback(FastbootBcbLatchCallback cb, void* context) noexcept;

    [[nodiscard]] std::string_view component_name() const noexcept override
    {
        return "esp32s3.usb.mode";
    }
    [[nodiscard]] foundation::Status initialize() noexcept override;
    [[nodiscard]] foundation::Status Shutdown() noexcept;
    [[nodiscard]] foundation::Status
    set_power_state(abstract::HardwarePowerState targetState) noexcept override;
    [[nodiscard]] abstract::HardwarePowerState power_state() const noexcept override;
    [[nodiscard]] abstract::HardwareHealthReport health_report() const noexcept override;

    [[nodiscard]] bool is_vbus_present() const noexcept override { return m_vbusPresent; }
    [[nodiscard]] abstract::UsbLinkState link_state() const noexcept override
    {
        return m_linkState;
    }
    [[nodiscard]] abstract::UsbDeviceMode active_mode() const noexcept override { return m_mode; }

    [[nodiscard]] foundation::Status configure_mode(
        abstract::UsbDeviceMode mode,
        const abstract::UsbMassStorageLunBinding* massStorageLun = nullptr) noexcept override;

    [[nodiscard]] foundation::Status poll_mass_storage_io() noexcept override;
    [[nodiscard]] bool was_mass_storage_ejected_by_host() const noexcept override
    {
        return m_msc.WasEjectedByHost();
    }

    [[nodiscard]] bool is_cdc_terminal_connected() const noexcept override
    {
        return m_cdc.IsDtrAsserted();
    }
    [[nodiscard]] std::uint32_t cdc_host_baud_rate() const noexcept override
    {
        return m_cdc.BaudRate();
    }
    [[nodiscard]] foundation::Expected<std::size_t>
    cdc_write(std::span<const std::uint8_t> data, foundation::Duration timeout) noexcept override;
    [[nodiscard]] foundation::Expected<std::size_t>
    cdc_read(std::span<std::uint8_t> outBuffer, foundation::Duration timeout) noexcept override;
    [[nodiscard]] foundation::Status cdc_flush(foundation::Duration timeout) noexcept override;

    [[nodiscard]] foundation::Status
    register_vbus_callback(abstract::UsbVbusChangeCallback callback,
                           void* callbackContext) noexcept override;
    [[nodiscard]] abstract::UsbControllerStatistics statistics() const noexcept override;

    /// @brief Updates simulated or sensed VBUS presence and triggers registered callback.
    void NotifyVbusState(bool vbusPresent) noexcept;

    /// @brief Requests a clean switch into bootloader USB Fastboot mode via the BCB hook.
    [[nodiscard]] foundation::Status RequestFastbootHandoff(std::uint32_t reasonCode) noexcept;

    /// @brief Builds the USB device descriptor for the currently active mode.
    void BuildDeviceDescriptor(std::span<std::uint8_t, 18U> out) const noexcept;

    /// @brief Accessor for the embedded BOT+SCSI Mass Storage protocol engine.
    [[nodiscard]] UsbMassStorageBot& MassStorage() noexcept { return m_msc; }
    [[nodiscard]] const UsbMassStorageBot& MassStorage() const noexcept { return m_msc; }

    /// @brief Accessor for the embedded CDC-ACM virtual serial engine.
    [[nodiscard]] UsbCdcSerial& CdcSerial() noexcept { return m_cdc; }
    [[nodiscard]] const UsbCdcSerial& CdcSerial() const noexcept { return m_cdc; }

    /// @brief Returns true if a one-shot Fastboot BCB handoff has been latched.
    [[nodiscard]] bool IsFastbootHandoffPending() const noexcept { return m_fastbootPending; }

private:
    void ApplyHardwarePhyMode(abstract::UsbDeviceMode mode) noexcept;

    UsbMassStorageBot m_msc{};
    UsbCdcSerial m_cdc{};
    std::span<std::uint8_t> m_mscBounce{};
    abstract::HardwarePowerState m_powerState{abstract::HardwarePowerState::PoweredOff};
    abstract::UsbDeviceMode m_mode{abstract::UsbDeviceMode::Disabled};
    abstract::UsbLinkState m_linkState{abstract::UsbLinkState::DetachedNoVbus};
    abstract::UsbVbusChangeCallback m_vbusCb{nullptr};
    void* m_vbusCtx{nullptr};
    FastbootBcbLatchCallback m_fastbootCb{nullptr};
    void* m_fastbootCtx{nullptr};
    bool m_vbusPresent{false};
    bool m_initialized{false};
    bool m_fastbootPending{false};
    std::uint32_t m_modeSwitches{0U};
    abstract::UsbControllerStatistics m_stats{};
};

static_assert(Esp32S3UsbModeController::kUsbDmGpio < 26U &&
                  Esp32S3UsbModeController::kUsbDpGpio < 26U,
              "USB D-/D+ pins must not collide with Octal Flash/PSRAM GPIO 26..37");

} // namespace gbx::hardware::realizations
