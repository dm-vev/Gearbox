/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   TDeckInputRealizations.hpp
 *
 * Concrete input device realizations for handheld QWERTY keyboards (I2C),
 * 4-way optical/hall GPIO trackballs, and calibrated GT911 capacitive touch.
 */

#pragma once

#include "gbx/Hardware/Abstract/Buses.hpp"
#include "gbx/Hardware/Abstract/InputDevices.hpp"
#include "gbx/Hardware/Controllers/Touch/Gt911TouchController.hpp"

namespace gbx::hardware::realizations {

// Layer 3 (Concrete Realization): T-Deck ESP32-C3 I2C 35-key physical QWERTY keyboard slave (0x55).
class TDeckEsp32C3Keyboard final : public abstract::IKeyboardDevice {
 public:
  explicit TDeckEsp32C3Keyboard(abstract::II2cDeviceChannel& i2c_slave) noexcept
      : i2c_slave_(i2c_slave) {}

  [[nodiscard]] std::string_view component_name() const noexcept override {
    return "T-Deck 35-Key QWERTY (I2C C3 Controller)";
  }
  [[nodiscard]] foundation::Status initialize() noexcept override;
  [[nodiscard]] foundation::Status set_power_state(
      abstract::HardwarePowerState target_state) noexcept override;
  [[nodiscard]] abstract::HardwarePowerState power_state() const noexcept override {
    return power_state_;
  }
  [[nodiscard]] foundation::Expected<bool> poll_key_event(
      abstract::RawKeyScanEvent& out_event) noexcept override;
  [[nodiscard]] foundation::Status set_keyboard_backlight_permille(
      std::uint16_t permille) noexcept override;

 private:
  abstract::II2cDeviceChannel& i2c_slave_;
  abstract::HardwarePowerState power_state_{abstract::HardwarePowerState::PoweredOff};
};

// Layer 3 (Concrete Realization): 4-way hall/optical pulse GPIO trackball + center push switch.
class GpioPulseTrackball final : public abstract::ITrackballDevice {
 public:
  GpioPulseTrackball(abstract::IGpioPin& up, abstract::IGpioPin& down, abstract::IGpioPin& left,
                     abstract::IGpioPin& right, abstract::IGpioPin& click) noexcept
      : up_(up), down_(down), left_(left), right_(right), click_(click) {}

  [[nodiscard]] std::string_view component_name() const noexcept override {
    return "4-Way Optical/Hall GPIO Trackball";
  }
  [[nodiscard]] foundation::Status initialize() noexcept override;
  [[nodiscard]] foundation::Status set_power_state(
      abstract::HardwarePowerState target_state) noexcept override;
  [[nodiscard]] abstract::HardwarePowerState power_state() const noexcept override {
    return power_state_;
  }
  [[nodiscard]] foundation::Status read_accumulated_delta(
      abstract::RawTrackballDelta& out_delta) noexcept override;

 private:
  abstract::IGpioPin& up_;
  abstract::IGpioPin& down_;
  abstract::IGpioPin& left_;
  abstract::IGpioPin& right_;
  abstract::IGpioPin& click_;
  abstract::HardwarePowerState power_state_{abstract::HardwarePowerState::Active};
};

// Layer 3 (Concrete Realization): Landscape 320x240 capacitive touch glass over Gt911TouchController
// applying panel-specific X/Y axis swap and mirror calibration.
class Gt911Landscape320x240Touch final : public abstract::ITouchPanelDevice {
 public:
  explicit Gt911Landscape320x240Touch(abstract::II2cDeviceChannel& i2c) noexcept
      : controller_(i2c) {}

  [[nodiscard]] std::string_view component_name() const noexcept override {
    return "GT911 2.8-inch Landscape 320x240 Capacitive Touch";
  }
  [[nodiscard]] foundation::Status initialize() noexcept override;
  [[nodiscard]] foundation::Status set_power_state(
      abstract::HardwarePowerState target_state) noexcept override;
  [[nodiscard]] abstract::HardwarePowerState power_state() const noexcept override {
    return power_state_;
  }
  [[nodiscard]] foundation::Expected<std::size_t> read_touch_points(
      std::span<abstract::RawTouchPoint> out_points) noexcept override;

 private:
  controllers::Gt911TouchController controller_;
  abstract::HardwarePowerState power_state_{abstract::HardwarePowerState::PoweredOff};
};

}  // namespace gbx::hardware::realizations
