/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiHardwareIo
 * File:   I2cAddress.hpp
 *
 * Layer 2 GPIO, I2C, serial UART, and USB mode control API header for i2c address.
 * Primary types: I2cAddressRole, I2cAddress.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <compare>
#include <cstdint>
#include <string_view>

#include "gbx/Api/HardwareIo/SerialLineConfig.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::hardware_io {

// Classification of known devices sharing or exposed on the LilyGO T-Deck Plus I2C bus.
enum class I2cAddressRole : std::uint8_t {
  ReservedProtocolAddress = 0,  // 0x00..0x07 (General Call/CBUS/HS) & 0x78..0x7F (10-bit/DevID)
  OnboardQwertyController = 1,  // 0x55 ESP32-C3 physical 35-key QWERTY controller
  OnboardTouchGt911 = 2,        // 0x14 or 0x5D Goodix GT911 capacitive touchscreen
  OnboardAudioAdcEs7210 = 3,    // 0x40 Everest ES7210 microphone ADC
  ExternalExpansionTarget = 4,  // Safe user Grove / Qwiic external sensor or EEPROM
};

// Validated 7-bit I2C target address (`0x08..0x77`) with built-in protection metadata for
// on-board T-Deck Plus system controllers sharing the Grove I2C bus.
class I2cAddress {
 public:
  static constexpr std::uint8_t kMinValid7Bit = 0x08U;
  static constexpr std::uint8_t kMaxValid7Bit = 0x77U;

  constexpr I2cAddress() noexcept = default;

  [[nodiscard]] static constexpr foundation::Expected<I2cAddress> from_7bit(
      std::uint8_t raw_7bit) noexcept {
    if (raw_7bit < kMinValid7Bit || raw_7bit > kMaxValid7Bit) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }
    return I2cAddress{raw_7bit};
  }

  [[nodiscard]] static constexpr I2cAddress from_7bit_unchecked(std::uint8_t raw_7bit) noexcept {
    return I2cAddress{static_cast<std::uint8_t>(raw_7bit & 0x7FU)};
  }

  [[nodiscard]] constexpr std::uint8_t raw_7bit() const noexcept { return addr_7bit_; }

  [[nodiscard]] constexpr std::uint8_t wire_write_byte() const noexcept {
    return static_cast<std::uint8_t>(addr_7bit_ << 1U);
  }

  [[nodiscard]] constexpr std::uint8_t wire_read_byte() const noexcept {
    return static_cast<std::uint8_t>((addr_7bit_ << 1U) | 0x01U);
  }

  [[nodiscard]] constexpr bool is_valid_usable_7bit() const noexcept {
    return addr_7bit_ >= kMinValid7Bit && addr_7bit_ <= kMaxValid7Bit;
  }

  [[nodiscard]] constexpr I2cAddressRole classify_tdeck_role() const noexcept {
    if (!is_valid_usable_7bit()) {
      return I2cAddressRole::ReservedProtocolAddress;
    }
    switch (addr_7bit_) {
      case 0x55U:
        return I2cAddressRole::OnboardQwertyController;
      case 0x14U:
      case 0x5DU:
        return I2cAddressRole::OnboardTouchGt911;
      case 0x40U:
        return I2cAddressRole::OnboardAudioAdcEs7210;
      default:
        return I2cAddressRole::ExternalExpansionTarget;
    }
  }

  [[nodiscard]] constexpr bool is_protected_onboard_controller() const noexcept {
    const I2cAddressRole role = classify_tdeck_role();
    return role == I2cAddressRole::OnboardQwertyController ||
           role == I2cAddressRole::OnboardTouchGt911 ||
           role == I2cAddressRole::OnboardAudioAdcEs7210;
  }

  [[nodiscard]] constexpr std::string_view known_device_hint() const noexcept {
    switch (classify_tdeck_role()) {
      case I2cAddressRole::ReservedProtocolAddress:
        return "I2C Reserved";
      case I2cAddressRole::OnboardQwertyController:
        return "T-Deck QWERTY Keyboard MCU (Protected)";
      case I2cAddressRole::OnboardTouchGt911:
        return "T-Deck GT911 Touch Controller (Protected)";
      case I2cAddressRole::OnboardAudioAdcEs7210:
        return "T-Deck ES7210 Mic ADC (Protected)";
      case I2cAddressRole::ExternalExpansionTarget:
        return "External Grove Sensor";
    }
    return "Unknown";
  }

  [[nodiscard]] constexpr foundation::Status validate_user_mutation_allowed() const noexcept {
    if (!is_valid_usable_7bit()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (is_protected_onboard_controller()) {
      return make_hardware_io_error(HardwareIoError::ProtectedOnboardPeripheral);
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] constexpr auto operator<=>(const I2cAddress&) const noexcept = default;

 private:
  constexpr explicit I2cAddress(std::uint8_t addr) noexcept : addr_7bit_(addr) {}

  std::uint8_t addr_7bit_{0U};
};

static_assert(I2cAddress::from_7bit_unchecked(0x55U).is_protected_onboard_controller());
static_assert(!I2cAddress::from_7bit_unchecked(0x76U).is_protected_onboard_controller());

}  // namespace gbx::api::hardware_io
