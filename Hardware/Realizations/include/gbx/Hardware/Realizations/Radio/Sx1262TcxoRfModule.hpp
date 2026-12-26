/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Sx1262TcxoRfModule.hpp
 *
 * Concrete SX1262 sub-GHz LoRa module realization with 1.8 V DIO3 TCXO,
 * DIO2 RF switch control, DC-DC regulator, and +22 dBm high-power PA.
 */

#pragma once

#include "gbx/Hardware/Abstract/Buses.hpp"
#include "gbx/Hardware/Abstract/LoraTransceiver.hpp"
#include "gbx/Hardware/Controllers/Radio/Sx126xLoraController.hpp"

namespace gbx::hardware::realizations {

// Layer 3 (Concrete Hardware Realization): Physical SX1262 sub-GHz LoRa module wired with
// 1.8V TCXO on DIO3, internal RF switch on DIO2, DC-DC regulator, and +22 dBm high-power PA.
// Exposes the Layer 1 virtual ILoraTransceiver API.
class Sx1262TcxoRfModule final : public abstract::ILoraTransceiver {
 public:
  Sx1262TcxoRfModule(abstract::ISpiDeviceChannel& spi, abstract::IGpioPin& reset_pin,
                     abstract::IGpioPin& busy_pin, std::int8_t max_board_tx_dbm = 22) noexcept
      : controller_(spi, reset_pin, busy_pin,
                    controllers::Sx126xRfFrontendConfig{
                        /*has_dio3_tcxo=*/true, /*dio3_tcxo_voltage_code=*/0x02U,
                        /*use_dio2_as_rf_switch=*/true, /*use_dcdc_regulator=*/true,
                        /*high_power_pa_sx1262=*/true}),
        max_board_tx_dbm_(max_board_tx_dbm) {}

  [[nodiscard]] std::string_view component_name() const noexcept override {
    return "SX1262 TCXO Sub-GHz LoRa Module";
  }
  [[nodiscard]] foundation::Status initialize() noexcept override;
  [[nodiscard]] foundation::Status set_power_state(
      abstract::HardwarePowerState target_state) noexcept override;
  [[nodiscard]] abstract::HardwarePowerState power_state() const noexcept override {
    return power_state_;
  }
  [[nodiscard]] abstract::LoraTransceiverCapabilities capabilities() const noexcept override {
    return abstract::LoraTransceiverCapabilities{
        150'000'000U, 960'000'000U, -9, max_board_tx_dbm_, true, true, true, true};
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
  [[nodiscard]] std::int32_t estimated_frequency_error_hz() noexcept override;
  [[nodiscard]] std::uint64_t compute_airtime_microseconds(
      std::size_t payload_bytes) const noexcept override;
  [[nodiscard]] foundation::Status start_continuous_wave_test(
      std::uint32_t frequency_hz, std::int8_t tx_power_dbm) noexcept override;
  [[nodiscard]] foundation::Status start_infinite_preamble_test() noexcept override;

 private:
  controllers::Sx126xLoraController controller_;
  std::int8_t max_board_tx_dbm_{22};
  abstract::HardwarePowerState power_state_{abstract::HardwarePowerState::PoweredOff};
};

}  // namespace gbx::hardware::realizations
