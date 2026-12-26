/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (Host Simulator)
 * Module: GbxHardwareRealizations
 * File:   HostVirtualPeripherals.hpp
 *
 * Virtualized host realizations of display, UDP LoRa transceiver, and block
 * storage devices implementing the same abstract hardware contracts on Linux.
 */

#pragma once

#include "gbx/Hardware/Abstract/AudioInputDevice.hpp"
#include "gbx/Hardware/Abstract/AudioOutputDevice.hpp"
#include "gbx/Hardware/Abstract/BatteryFuelGauge.hpp"
#include "gbx/Hardware/Abstract/BlockStorageDevice.hpp"
#include "gbx/Hardware/Abstract/ChargerController.hpp"
#include "gbx/Hardware/Abstract/DisplayDevice.hpp"
#include "gbx/Hardware/Abstract/GnssReceiver.hpp"
#include "gbx/Hardware/Abstract/InputDevices.hpp"
#include "gbx/Hardware/Abstract/LoraTransceiver.hpp"
#include "gbx/Hardware/Abstract/PowerRailLatch.hpp"

namespace gbx::hardware::realizations::virtual_hw {

// Layer 3 (Virtual Realizations for HostSimulatorDevice): Implement the exact same Layer 1
// Hardware/Abstract interfaces over SDL2 / headless framebuffer, host folder SD, and UDP LoRa pipe.
class VirtualRgb565Display final : public abstract::IDisplayDevice {
 public:
  [[nodiscard]] std::string_view component_name() const noexcept override {
    return "Virtual 320x240 RGB565 Display (SDL2/Headless)";
  }
  [[nodiscard]] foundation::Status initialize() noexcept override;
  [[nodiscard]] foundation::Status set_power_state(
      abstract::HardwarePowerState target_state) noexcept override;
  [[nodiscard]] abstract::HardwarePowerState power_state() const noexcept override {
    return state_;
  }
  [[nodiscard]] abstract::DisplayCapabilities capabilities() const noexcept override {
    return abstract::DisplayCapabilities{
        320, 240, abstract::DisplayPixelFormat::Rgb565LittleEndian, true, true};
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
  abstract::HardwarePowerState state_{abstract::HardwarePowerState::Active};
  std::uint16_t backlight_{800};
};

class VirtualUdpLoraTransceiver final : public abstract::ILoraTransceiver {
 public:
  [[nodiscard]] std::string_view component_name() const noexcept override {
    return "Virtual LoRa Transceiver (UDP Multicast Pipe)";
  }
  [[nodiscard]] foundation::Status initialize() noexcept override;
  [[nodiscard]] foundation::Status set_power_state(
      abstract::HardwarePowerState target_state) noexcept override;
  [[nodiscard]] abstract::HardwarePowerState power_state() const noexcept override {
    return state_;
  }
  [[nodiscard]] abstract::LoraTransceiverCapabilities capabilities() const noexcept override {
    return abstract::LoraTransceiverCapabilities{};
  }
  [[nodiscard]] foundation::Status enter_standby() noexcept override;
  [[nodiscard]] foundation::Status enter_frequency_synthesis() noexcept override;
  [[nodiscard]] foundation::Status configure_modulation(
      const abstract::LoraModulationParameters& params) noexcept override;
  [[nodiscard]] foundation::Status configure_regulator_mode(
      abstract::LoraRegulatorMode regulator_mode) noexcept override;
  [[nodiscard]] foundation::Status configure_power_amplifier(
      const abstract::LoraPowerAmplifierConfig& pa_config) noexcept override;
  [[nodiscard]] foundation::Status set_rx_boosted_gain(bool boosted_enabled) noexcept override;
  [[nodiscard]] foundation::Status start_receive(bool low_power_duty_cycle) noexcept override;
  [[nodiscard]] foundation::Status start_receive_window(
      std::uint32_t timeout_microseconds) noexcept override;
  [[nodiscard]] foundation::Status start_receive_duty_cycle(
      const abstract::LoraRxDutyCycleWindow& window) noexcept override;
  [[nodiscard]] foundation::Status start_cad(
      const abstract::LoraCadParams& cad_params) noexcept override;
  [[nodiscard]] foundation::Status transmit_frame(
      std::span<const std::uint8_t> payload) noexcept override;
  [[nodiscard]] foundation::Status transmit_frame_async(
      std::span<const std::uint8_t> payload,
      std::uint32_t tx_timeout_microseconds) noexcept override;
  [[nodiscard]] foundation::Expected<std::size_t> read_received_frame(
      std::span<std::uint8_t> out_buffer,
      abstract::LoraReceivedPacketStatus& out_status) noexcept override;
  [[nodiscard]] foundation::Expected<abstract::LoraIrqMask> read_and_clear_irq_flags(
      abstract::LoraIrqMask flags_to_clear) noexcept override;
  [[nodiscard]] foundation::Status configure_irq_mask(
      abstract::LoraIrqMask enabled_flags, abstract::LoraDioIrqCallback callback,
      void* callback_context) noexcept override;
  [[nodiscard]] std::int16_t instantaneous_rssi_dbm() noexcept override;
  [[nodiscard]] std::int32_t estimated_frequency_error_hz() noexcept override { return 0; }
  [[nodiscard]] std::uint64_t compute_airtime_microseconds(
      std::size_t payload_bytes) const noexcept override {
    return abstract::calculate_lora_airtime_microseconds(modulation_, payload_bytes);
  }
  [[nodiscard]] foundation::Status start_continuous_wave_test(
      std::uint32_t frequency_hz, std::int8_t tx_power_dbm) noexcept override;
  [[nodiscard]] foundation::Status start_infinite_preamble_test() noexcept override;

 private:
  abstract::HardwarePowerState state_{abstract::HardwarePowerState::Active};
  abstract::LoraModulationParameters modulation_{};
};

class VirtualFileBlockStorage final : public abstract::IBlockStorageDevice {
 public:
  [[nodiscard]] std::string_view component_name() const noexcept override {
    return "Virtual Image Block Storage";
  }
  [[nodiscard]] foundation::Status initialize() noexcept override;
  [[nodiscard]] foundation::Status set_power_state(
      abstract::HardwarePowerState target_state) noexcept override;
  [[nodiscard]] abstract::HardwarePowerState power_state() const noexcept override {
    return state_;
  }
  [[nodiscard]] bool is_media_present() const noexcept override { return true; }
  [[nodiscard]] bool is_write_protected() const noexcept override { return false; }
  [[nodiscard]] std::uint32_t media_generation() const noexcept override { return generation_; }
  [[nodiscard]] foundation::Expected<std::uint32_t> probe_media() noexcept override {
    return generation_;
  }
  [[nodiscard]] abstract::BlockStorageGeometry geometry() const noexcept override {
    return abstract::BlockStorageGeometry{512, 65536, true, false};
  }
  [[nodiscard]] foundation::Status read_card_identification(
      abstract::BlockCardIdentification& out_identification) const noexcept override;
  [[nodiscard]] foundation::Status read_blocks(
      std::uint64_t first_block, std::size_t block_count,
      std::span<std::uint8_t> destination) noexcept override;
  [[nodiscard]] foundation::Status write_blocks(
      std::uint64_t first_block, std::size_t block_count,
      std::span<const std::uint8_t> source) noexcept override;
  [[nodiscard]] foundation::Status erase_blocks(std::uint64_t first_block,
                                                std::size_t block_count) noexcept override;
  [[nodiscard]] foundation::Status flush() noexcept override;
  [[nodiscard]] abstract::BlockStorageStatistics statistics() const noexcept override {
    return stats_;
  }

 private:
  abstract::HardwarePowerState state_{abstract::HardwarePowerState::Active};
  std::uint32_t generation_{1};
  abstract::BlockStorageStatistics stats_{};
};

}  // namespace gbx::hardware::realizations::virtual_hw
