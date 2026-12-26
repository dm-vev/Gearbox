/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Ips28_320x240_St7789Display.hpp
 *
 * Concrete 2.8-inch IPS 320x240 TFT LCD realization driven by an ST7789
 * controller with IPS color inversion, landscape MADCTL, and PWM backlight.
 */

#pragma once

#include "gbx/Hardware/Abstract/Buses.hpp"
#include "gbx/Hardware/Abstract/DisplayDevice.hpp"
#include "gbx/Hardware/Controllers/Display/St7789DisplayController.hpp"

namespace gbx::hardware::realizations {

// Layer 3 (Concrete Hardware Realization): Physical 2.8" IPS 320x240 TFT LCD module driven by
// an ST7789 controller with IPS inversion, landscape MADCTL orientation, and PWM backlight.
// Implements the Layer 1 virtual IDisplayDevice API.
class Ips28_320x240_St7789Display final : public abstract::IDisplayDevice {
 public:
  Ips28_320x240_St7789Display(abstract::IDisplayCommandBus& command_bus,
                              abstract::IPwmChannel& backlight_pwm) noexcept
      : controller_(command_bus,
                    controllers::St7789PanelCharacteristics{
                        240, 320, 0, 0, /*invert_colors_ips=*/true,
                        /*bgr_subpixel_order=*/false, /*base_madctl=*/0x60U}),
        backlight_pwm_(backlight_pwm) {}

  [[nodiscard]] std::string_view component_name() const noexcept override {
    return "2.8-inch IPS 320x240 TFT (ST7789)";
  }
  [[nodiscard]] foundation::Status initialize() noexcept override;
  [[nodiscard]] foundation::Status set_power_state(
      abstract::HardwarePowerState target_state) noexcept override;
  [[nodiscard]] abstract::HardwarePowerState power_state() const noexcept override {
    return power_state_;
  }

  [[nodiscard]] abstract::DisplayCapabilities capabilities() const noexcept override {
    return abstract::DisplayCapabilities{
        320, 240, abstract::DisplayPixelFormat::Rgb565BigEndianSpi, true, true};
  }
  [[nodiscard]] foundation::Status set_orientation(
      abstract::DisplayOrientation orientation) noexcept override;
  [[nodiscard]] foundation::Status present_rectangle(
      abstract::DisplayRectangle region,
      std::span<const std::uint8_t> pixel_bytes) noexcept override;
  [[nodiscard]] foundation::Status present_rectangle_async(
      abstract::DisplayRectangle region, std::span<const std::uint8_t> pixel_bytes,
      abstract::DisplayPresentAsyncCallback callback, void* callback_context) noexcept override;
  [[nodiscard]] foundation::Status wait_present_complete(
      foundation::Duration timeout) noexcept override;
  [[nodiscard]] foundation::Status set_vertical_scroll_area(
      std::uint16_t top_fixed_lines, std::uint16_t scroll_area_lines,
      std::uint16_t bottom_fixed_lines) noexcept override;
  [[nodiscard]] foundation::Status set_vertical_scroll_offset(
      std::uint16_t scroll_start_line) noexcept override;
  [[nodiscard]] foundation::Status configure_tearing_effect(
      abstract::DisplayTearingEffectMode mode) noexcept override;
  [[nodiscard]] foundation::Status wait_for_vsync(
      foundation::Duration timeout) noexcept override;
  [[nodiscard]] foundation::Status set_gamma_preset(
      abstract::DisplayGammaPreset preset) noexcept override;
  [[nodiscard]] foundation::Status set_color_inversion(bool inverted) noexcept override;
  [[nodiscard]] foundation::Status set_backlight_permille(
      std::uint16_t permille) noexcept override;
  [[nodiscard]] std::uint16_t backlight_permille() const noexcept override { return backlight_; }
  [[nodiscard]] foundation::Status set_blanked(bool blanked) noexcept override;
  [[nodiscard]] foundation::Status read_gram_rectangle(
      abstract::DisplayRectangle region,
      std::span<std::uint8_t> out_rgb888_bytes) noexcept override;
  [[nodiscard]] foundation::Expected<abstract::DisplaySelfTestDiagnostics>
  run_self_test() noexcept override;

 private:
  controllers::St7789DisplayController controller_;
  abstract::IPwmChannel& backlight_pwm_;
  abstract::HardwarePowerState power_state_{abstract::HardwarePowerState::PoweredOff};
  std::uint16_t backlight_{800};
};

}  // namespace gbx::hardware::realizations
