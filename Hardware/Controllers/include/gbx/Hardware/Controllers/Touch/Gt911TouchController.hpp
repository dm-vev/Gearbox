/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Controllers
 * Module: GbxHardwareControllers
 * File:   Gt911TouchController.hpp
 *
 * Goodix GT911 5-point capacitive touch controller protocol over I2C with
 * RST+INT address strapping (0x5D/0x14), configuration checksum validation,
 * contact tracking, wake gestures, and low-power sleep. Zero heap allocation.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/Buses.hpp"
#include "gbx/Hardware/Abstract/InputDevices.hpp"

namespace gbx::hardware::controllers
{

/// @brief Goodix GT911 7-bit I2C strapping addresses and 16-bit register map.
struct Gt911Registers
{
    static constexpr std::uint8_t kI2cAddressStrappedIntLow = 0x5DU;
    static constexpr std::uint8_t kI2cAddressStrappedIntHigh = 0x14U;

    static constexpr std::uint16_t kCommand = 0x8040U;
    static constexpr std::uint16_t kConfigVersion = 0x8047U;
    static constexpr std::uint16_t kXOutputMaxLow = 0x8048U;
    static constexpr std::uint16_t kYOutputMaxLow = 0x804AU;
    static constexpr std::uint16_t kTouchNumberLimit = 0x804CU;
    static constexpr std::uint16_t kModuleSwitch1 = 0x804DU;
    static constexpr std::uint16_t kRefreshRate = 0x8056U;
    static constexpr std::uint16_t kConfigChecksum = 0x80FFU;
    static constexpr std::uint16_t kConfigFreshFlag = 0x8100U;
    static constexpr std::uint16_t kProductId = 0x8140U; // 4 ASCII bytes ("911\0") + 2B FW ver
    static constexpr std::uint16_t kVendorId = 0x814AU;
    static constexpr std::uint16_t kGestureStatus = 0x814BU;
    static constexpr std::uint16_t kPointBufferStatus = 0x814EU;
    static constexpr std::uint16_t kFirstTrackPoint = 0x814FU; // Up to 5 * 8-byte contact records

    static constexpr std::size_t kConfigRegisterSpanBytes = 184; // 0x8047 .. 0x80FE inclusive
    static constexpr std::size_t kBytesPerContactRecord = 8;
};

/// @brief Goodix GT911 I2C 5-point capacitive touch controller driver.
class Gt911TouchController
{
public:
    explicit Gt911TouchController(
        abstract::II2cDeviceChannel& i2c, abstract::IGpioPin* interrupt_pin = nullptr,
        abstract::IGpioPin* reset_pin = nullptr,
        std::uint8_t preferred_address_7bit = Gt911Registers::kI2cAddressStrappedIntLow) noexcept
        : i2c_(i2c)
        , interrupt_pin_(interrupt_pin)
        , reset_pin_(reset_pin)
        , preferred_address_7bit_(preferred_address_7bit)
    {
    }

    // Exact Goodix GT911 two's-complement configuration checksum across registers 0x8047..0x80FE.
    [[nodiscard]] static constexpr std::uint8_t
    compute_config_checksum(std::span<const std::uint8_t> config_registers_8047_to_80fe) noexcept
    {
        std::uint8_t sum = 0;
        for (const std::uint8_t byte_val : config_registers_8047_to_80fe)
        {
            sum = static_cast<std::uint8_t>(sum + byte_val);
        }
        return static_cast<std::uint8_t>((~sum) + 1U);
    }

    // Executes RST+INT strapping (if both GPIOs are wired) and probes 0x5D / 0x14 with 9-clock I2C
    // recovery fallback, verifying the "911" ASCII product signature at 0x8140.
    [[nodiscard]] foundation::Status strap_and_reset_hardware() noexcept;
    [[nodiscard]] foundation::Status probe_and_initialize() noexcept;

    [[nodiscard]] foundation::Status
    query_identity(abstract::TouchControllerIdentity& out_identity) noexcept;

    // Reads 0x8047..0x80FE, updates X/Y max resolution and touch point ceiling (1..5), recomputes
    // `compute_config_checksum()`, and commits `0x80FF` + `0x8100 = 1`.
    [[nodiscard]] foundation::Status
    update_resolution_and_commit_config(std::uint16_t max_x, std::uint16_t max_y,
                                        std::uint8_t max_contacts = 5) noexcept;

    [[nodiscard]] foundation::Expected<std::size_t>
    read_raw_contacts(std::span<abstract::RawTouchPoint> out_contacts) noexcept;

    [[nodiscard]] foundation::Expected<abstract::TouchWakeGesture> poll_wake_gesture() noexcept;
    [[nodiscard]] foundation::Status
    configure_wake_mode(const abstract::TouchWakeConfiguration& wake_config) noexcept;

    [[nodiscard]] foundation::Status recalibrate_baseline() noexcept;
    [[nodiscard]] foundation::Status enter_sleep() noexcept;
    [[nodiscard]] foundation::Status wake_from_sleep() noexcept;

    [[nodiscard]] std::uint8_t active_i2c_address_7bit() const noexcept
    {
        return i2c_.device_address_7bit();
    }

private:
    abstract::II2cDeviceChannel& i2c_;
    abstract::IGpioPin* interrupt_pin_{nullptr};
    abstract::IGpioPin* reset_pin_{nullptr};
    std::uint8_t preferred_address_7bit_{Gt911Registers::kI2cAddressStrappedIntLow};
    abstract::TouchControllerIdentity cached_identity_{};
    std::uint8_t active_pointer_bitmap_{0};
    bool sleeping_{false};
};

} // namespace gbx::hardware::controllers
