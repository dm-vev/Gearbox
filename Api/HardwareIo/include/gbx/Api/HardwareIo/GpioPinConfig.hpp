/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiHardwareIo
 * File:   GpioPinConfig.hpp
 *
 * Layer 2 GPIO, I2C, serial UART, and USB mode control API header for gpio pin config.
 * Primary types: ExpansionPinTag, GpioElectricalMode, GpioEdgeTrigger, GpioDriveStrength.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <compare>
#include <cstdint>

#include "gbx/Api/HardwareIo/SerialLineConfig.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"

namespace gbx::api::hardware_io {

struct ExpansionPinTag {};
using ExpansionPin = foundation::StrongId<ExpansionPinTag, std::uint8_t>;

enum class GpioElectricalMode : std::uint8_t {
  InputHighZ = 0,
  InputPullUp = 1,
  InputPullDown = 2,
  OutputPushPull = 3,
  OpenDrain = 4,
};

enum class GpioEdgeTrigger : std::uint8_t {
  Disabled = 0,
  RisingEdge = 1,
  FallingEdge = 2,
  BothEdges = 3,
  ActiveLowLevel = 4,
  ActiveHighLevel = 5,
};

enum class GpioDriveStrength : std::uint8_t {
  Weak5mA = 0,
  Default10mA = 1,
  Medium20mA = 2,
  Strong40mA = 3,
};

// Arbitration contract for GPIOs 43 (TX) and 44 (RX) which connect to the 4-pin Grove connector
// AND the onboard u-blox GNSS receiver on LilyGO T-Deck Plus:
//   - `DisallowSharedGnssPins` (default): treats GPIOs 43/44 as reserved onboard pins.
//   - `ExclusiveWhenGnssPoweredOff`: permits claiming GPIOs 43/44 ONLY while the hardware daemon
//     holds an exclusive GNSS-off interlock (`0 mA` GNSS rail), and still strictly forbids
//     `OutputPushPull` on GPIO 44 (which is physically wired to the u-blox TX driver) so user
//     configuration can NEVER create a push-pull electrical short circuit.
enum class GnssUartArbitration : std::uint8_t {
  DisallowSharedGnssPins = 0,
  ExclusiveWhenGnssPoweredOff = 1,
};

// Electrical & edge-interrupt configuration for T-Deck Plus Grove / expansion GPIO pins.
// Enforces electrical isolation against all onboard LilyGO T-Deck Plus system peripherals:
// ST7789 TFT, SX1262 LoRa, microSD, ESP32-C3 QWERTY, GT911 touch, optical trackball, LiPo ADC,
// I2S speaker DAC, ES7210 microphone ADC, u-blox GNSS UART, USB-C PHY, and Octal PSRAM/Flash.
class GpioPinConfig {
 public:
  static constexpr std::uint8_t kMaxEsp32S3GpioNumber = 48U;
  static constexpr std::uint8_t kSharedGnssUartTxGpio = 43U;
  static constexpr std::uint8_t kSharedGnssUartRxGpio = 44U;

  constexpr GpioPinConfig() noexcept = default;
  constexpr explicit GpioPinConfig(
      ExpansionPin target_pin,
      GpioElectricalMode mode = GpioElectricalMode::InputHighZ) noexcept
      : pin_(target_pin), mode_(mode) {}

  [[nodiscard]] static constexpr bool is_shared_gnss_grove_pin(std::uint8_t gpio_num) noexcept {
    return gpio_num == kSharedGnssUartTxGpio || gpio_num == kSharedGnssUartRxGpio;
  }

  // Returns true when `gpio_num` is wired strictly to internal T-Deck Plus board peripherals or
  // unbonded ESP32-S3 pads and can NEVER be claimed as an expansion GPIO under any arbitration mode:
  //   - 0, 1, 2, 3, 15 : Trackball Click / Left / Right / Up / Down
  //   - 4              : LiPo battery voltage divider ADC
  //   - 5, 6, 7        : I2S speaker amplifier LRCLK / DOUT / BCLK
  //   - 8, 18          : Shared I2C SCL / SDA (ESP32-C3 QWERTY, GT911 Touch, ES7210 Mic ADC)
  //   - 9, 13, 17, 45  : Semtech SX1262 LoRa CS / BUSY / RESET / DIO1 IRQ
  //   - 10             : Board peripheral power latch
  //   - 11, 12, 42     : ST7789 IPS TFT DC / CS / Backlight PWM
  //   - 14             : Everest ES7210 microphone I2S data output
  //   - 16             : Goodix GT911 touch IRQ
  //   - 19, 20         : Native USB-C D- / D+ PHY
  //   - 22..25         : Non-existent ESP32-S3 silicon pad indices
  //   - 26..37         : Internal 16 MB SPI Flash & 8 MB Octal PSRAM bus
  //   - 38, 39, 40, 41 : Shared SPI MISO / MicroSD CS / SCK / MOSI
  [[nodiscard]] static constexpr bool is_permanently_reserved_board_pin(
      std::uint8_t gpio_num) noexcept {
    if (gpio_num > kMaxEsp32S3GpioNumber) {
      return true;
    }
    if (gpio_num >= 22U && gpio_num <= 37U) {
      return true;  // Non-existent pads (22..25) + Internal Flash / Octal PSRAM bus (26..37)
    }
    switch (gpio_num) {
      case 0U:   // Trackball Click / Boot strap
      case 1U:   // Trackball Left
      case 2U:   // Trackball Right
      case 3U:   // Trackball Up
      case 4U:   // LiPo Battery Voltage ADC
      case 5U:   // I2S Speaker LRCLK
      case 6U:   // I2S Speaker DOUT
      case 7U:   // I2S Speaker BCLK
      case 8U:   // Onboard I2C SCL
      case 9U:   // SX1262 LoRa CS
      case 10U:  // Board Peripheral Power On Latch
      case 11U:  // ST7789 Display DC
      case 12U:  // ST7789 Display CS
      case 13U:  // SX1262 LoRa BUSY
      case 14U:  // ES7210 Microphone I2S DIN
      case 15U:  // Trackball Down
      case 16U:  // GT911 Touch IRQ
      case 17U:  // SX1262 LoRa RESET
      case 18U:  // Onboard I2C SDA
      case 19U:  // Native USB-C D-
      case 20U:  // Native USB-C D+
      case 38U:  // Shared SPI MISO
      case 39U:  // MicroSD CS
      case 40U:  // Shared SPI SCK
      case 41U:  // Shared SPI MOSI
      case 42U:  // Display Backlight PWM
      case 45U:  // SX1262 LoRa DIO1 IRQ
        return true;
      default:
        return false;
    }
  }

  // Returns true for all onboard T-Deck Plus pins including internal u-blox GNSS UART GPIOs 43/44.
  [[nodiscard]] static constexpr bool is_reserved_board_pin(std::uint8_t gpio_num) noexcept {
    return is_permanently_reserved_board_pin(gpio_num) || is_shared_gnss_grove_pin(gpio_num);
  }

  constexpr GpioPinConfig& set_pin(ExpansionPin target_pin) noexcept {
    pin_ = target_pin;
    return *this;
  }

  constexpr GpioPinConfig& set_electrical_mode(GpioElectricalMode mode) noexcept {
    mode_ = mode;
    return *this;
  }

  constexpr GpioPinConfig& set_edge_trigger(GpioEdgeTrigger trigger) noexcept {
    edge_trigger_ = trigger;
    return *this;
  }

  constexpr GpioPinConfig& set_drive_strength(GpioDriveStrength strength) noexcept {
    drive_strength_ = strength;
    return *this;
  }

  constexpr GpioPinConfig& set_initial_output_high(bool high) noexcept {
    initial_output_high_ = high;
    return *this;
  }

  constexpr GpioPinConfig& set_glitch_filter_microseconds(std::uint16_t debounce_us) noexcept {
    glitch_filter_us_ = debounce_us;
    return *this;
  }

  constexpr GpioPinConfig& set_gnss_uart_arbitration(GnssUartArbitration policy) noexcept {
    gnss_arbitration_ = policy;
    return *this;
  }

  [[nodiscard]] constexpr ExpansionPin pin() const noexcept { return pin_; }
  [[nodiscard]] constexpr GpioElectricalMode electrical_mode() const noexcept { return mode_; }
  [[nodiscard]] constexpr GpioEdgeTrigger edge_trigger() const noexcept { return edge_trigger_; }
  [[nodiscard]] constexpr GpioDriveStrength drive_strength() const noexcept {
    return drive_strength_;
  }
  [[nodiscard]] constexpr bool initial_output_high() const noexcept {
    return initial_output_high_;
  }
  [[nodiscard]] constexpr std::uint16_t glitch_filter_microseconds() const noexcept {
    return glitch_filter_us_;
  }
  [[nodiscard]] constexpr GnssUartArbitration gnss_uart_arbitration() const noexcept {
    return gnss_arbitration_;
  }

  [[nodiscard]] constexpr bool is_output_capable() const noexcept {
    return mode_ == GpioElectricalMode::OutputPushPull || mode_ == GpioElectricalMode::OpenDrain;
  }

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    if (!pin_.is_valid() || pin_.raw() > kMaxEsp32S3GpioNumber) {
      return foundation::StatusCode::OutOfRange;
    }
    if (is_permanently_reserved_board_pin(pin_.raw())) {
      return make_hardware_io_error(HardwareIoError::PinReservedBySystemHardware);
    }
    if (is_shared_gnss_grove_pin(pin_.raw())) {
      if (gnss_arbitration_ != GnssUartArbitration::ExclusiveWhenGnssPoweredOff) {
        return make_hardware_io_error(HardwareIoError::PinReservedBySystemHardware);
      }
      // GPIO 44 is physically tied to the onboard u-blox GNSS TX driver; push-pull drive from
      // ESP32-S3 risks direct electrical contention if the receiver is awake or powering down.
      if (pin_.raw() == kSharedGnssUartRxGpio && mode_ == GpioElectricalMode::OutputPushPull) {
        return make_hardware_io_error(HardwareIoError::GnssUartElectricalContention);
      }
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] constexpr auto operator<=>(const GpioPinConfig&) const noexcept = default;

 private:
  ExpansionPin pin_{};
  GpioElectricalMode mode_{GpioElectricalMode::InputHighZ};
  GpioEdgeTrigger edge_trigger_{GpioEdgeTrigger::Disabled};
  GpioDriveStrength drive_strength_{GpioDriveStrength::Default10mA};
  bool initial_output_high_{false};
  GnssUartArbitration gnss_arbitration_{GnssUartArbitration::DisallowSharedGnssPins};
  std::uint16_t glitch_filter_us_{0U};
};

// Verify complete reservation of T-Deck Plus onboard hardware buses & pins.
static_assert(GpioPinConfig::is_reserved_board_pin(0U));   // Trackball Click
static_assert(GpioPinConfig::is_reserved_board_pin(1U));   // Trackball Left
static_assert(GpioPinConfig::is_reserved_board_pin(2U));   // Trackball Right
static_assert(GpioPinConfig::is_reserved_board_pin(3U));   // Trackball Up
static_assert(GpioPinConfig::is_reserved_board_pin(4U));   // Battery ADC
static_assert(GpioPinConfig::is_reserved_board_pin(5U));   // I2S LRCLK
static_assert(GpioPinConfig::is_reserved_board_pin(6U));   // I2S DOUT
static_assert(GpioPinConfig::is_reserved_board_pin(7U));   // I2S BCLK
static_assert(GpioPinConfig::is_reserved_board_pin(9U));   // SX1262 CS
static_assert(GpioPinConfig::is_reserved_board_pin(14U));  // ES7210 Mic
static_assert(GpioPinConfig::is_reserved_board_pin(15U));  // Trackball Down
static_assert(GpioPinConfig::is_reserved_board_pin(19U));  // USB D-
static_assert(GpioPinConfig::is_reserved_board_pin(43U));  // GNSS UART TX
static_assert(GpioPinConfig::is_reserved_board_pin(44U));  // GNSS UART RX
static_assert(!GpioPinConfig::is_reserved_board_pin(21U));
static_assert(!GpioPinConfig::is_reserved_board_pin(47U));
static_assert(!GpioPinConfig::is_reserved_board_pin(48U));

// Verify GNSS UART arbitration rules reject unarbitrated access and GPIO 44 OutputPushPull.
static_assert(!GpioPinConfig{ExpansionPin{43U}, GpioElectricalMode::OutputPushPull}
                   .validate()
                   .is_ok());
static_assert(GpioPinConfig{ExpansionPin{43U}, GpioElectricalMode::OutputPushPull}
                  .set_gnss_uart_arbitration(GnssUartArbitration::ExclusiveWhenGnssPoweredOff)
                  .validate()
                  .is_ok());
static_assert(!GpioPinConfig{ExpansionPin{44U}, GpioElectricalMode::OutputPushPull}
                   .set_gnss_uart_arbitration(GnssUartArbitration::ExclusiveWhenGnssPoweredOff)
                   .validate()
                   .is_ok());
static_assert(GpioPinConfig{ExpansionPin{44U}, GpioElectricalMode::InputPullUp}
                  .set_gnss_uart_arbitration(GnssUartArbitration::ExclusiveWhenGnssPoweredOff)
                  .validate()
                  .is_ok());

}  // namespace gbx::api::hardware_io
