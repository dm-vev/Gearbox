/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiHardwareIo
 * File:   SerialLineConfig.hpp
 *
 * Layer 2 GPIO, I2C, serial UART, and USB mode control API header for serial line config.
 * Primary types: HardwareIoError, DataBits, Parity, StopBits.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string_view>

#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::hardware_io {

// Dedicated UserDefined error domain for `Api/HardwareIo` (`0x1080U`), globally distinct from
// `Api/MeshRadio` (`0x1040U`), `Api/Navigation` (`0x1050U`), `Api/Companion` (`0x1060U`), and
// `Api/Media` (`0x1070U`).
inline constexpr std::uint16_t kHardwareIoErrorDomainId = 0x1080U;

static_assert(kHardwareIoErrorDomainId >=
              static_cast<std::uint16_t>(foundation::ErrorDomain::UserDefinedBase));

enum class HardwareIoError : std::uint16_t {
  UnsupportedBaudRate = 1,
  UartFramingFault = 2,
  UartParityFault = 3,
  UartFifoOverrun = 4,
  SdVolumeBusyForMassStorage = 5,
  PinReservedBySystemHardware = 6,
  I2cTargetNoAck = 7,
  I2cBusArbitrationLost = 8,
  ProtectedOnboardPeripheral = 9,
  SpiArbiterTimeout = 10,
  GnssUartElectricalContention = 11,
};

[[nodiscard]] constexpr foundation::Status make_hardware_io_error(HardwareIoError code) noexcept {
  return foundation::Status{foundation::make_custom_status_code(
      kHardwareIoErrorDomainId, static_cast<std::uint16_t>(code))};
}

enum class DataBits : std::uint8_t {
  Seven = 7,
  Eight = 8,
};

enum class Parity : std::uint8_t {
  None = 0,
  Even = 1,
  Odd = 2,
};

enum class StopBits : std::uint8_t {
  One = 1,
  Two = 2,
};

enum class FlowControl : std::uint8_t {
  None = 0,
  HardwareRtsCts = 1,
  SoftwareXonXoff = 2,
};

enum class LineEndingMode : std::uint8_t {
  RawBinary = 0,
  TxLfToCrLf = 1,
  RxCrToLf = 2,
  NormalizeCrLf = 3,
};

// External expansion UART framing, baud-rate, hardware/software flow control, and line-ending
// translation parameters for the Terminal Hardware Serial Monitor.
class SerialLineConfig {
 public:
  static constexpr std::uint32_t kMinBaudRate = 1'200U;
  static constexpr std::uint32_t kMaxBaudRate = 2'000'000U;

  constexpr SerialLineConfig() noexcept = default;

  [[nodiscard]] static constexpr SerialLineConfig standard_115200_8n1() noexcept {
    return SerialLineConfig{};
  }

  [[nodiscard]] static constexpr SerialLineConfig legacy_9600_8n1() noexcept {
    SerialLineConfig cfg{};
    cfg.baud_rate_ = 9'600U;
    return cfg;
  }

  [[nodiscard]] static constexpr SerialLineConfig high_speed_921600_8n1() noexcept {
    SerialLineConfig cfg{};
    cfg.baud_rate_ = 921'600U;
    return cfg;
  }

  constexpr SerialLineConfig& set_baud_rate(std::uint32_t rate_bps) noexcept {
    baud_rate_ = rate_bps;
    return *this;
  }

  constexpr SerialLineConfig& set_data_bits(DataBits bits) noexcept {
    data_bits_ = bits;
    return *this;
  }

  constexpr SerialLineConfig& set_parity(Parity parity_mode) noexcept {
    parity_ = parity_mode;
    return *this;
  }

  constexpr SerialLineConfig& set_stop_bits(StopBits stops) noexcept {
    stop_bits_ = stops;
    return *this;
  }

  constexpr SerialLineConfig& set_flow_control(FlowControl flow) noexcept {
    flow_control_ = flow;
    return *this;
  }

  constexpr SerialLineConfig& set_line_ending_mode(LineEndingMode mode) noexcept {
    line_ending_mode_ = mode;
    return *this;
  }

  constexpr SerialLineConfig& set_signal_inversion(bool invert_rx, bool invert_tx) noexcept {
    invert_rx_ = invert_rx;
    invert_tx_ = invert_tx;
    return *this;
  }

  [[nodiscard]] constexpr std::uint32_t baud_rate() const noexcept { return baud_rate_; }
  [[nodiscard]] constexpr DataBits data_bits() const noexcept { return data_bits_; }
  [[nodiscard]] constexpr Parity parity() const noexcept { return parity_; }
  [[nodiscard]] constexpr StopBits stop_bits() const noexcept { return stop_bits_; }
  [[nodiscard]] constexpr FlowControl flow_control() const noexcept { return flow_control_; }
  [[nodiscard]] constexpr LineEndingMode line_ending_mode() const noexcept {
    return line_ending_mode_;
  }
  [[nodiscard]] constexpr bool rx_inverted() const noexcept { return invert_rx_; }
  [[nodiscard]] constexpr bool tx_inverted() const noexcept { return invert_tx_; }

  [[nodiscard]] constexpr bool translates_rx_cr() const noexcept {
    return line_ending_mode_ == LineEndingMode::RxCrToLf ||
           line_ending_mode_ == LineEndingMode::NormalizeCrLf;
  }

  [[nodiscard]] constexpr bool translates_tx_lf() const noexcept {
    return line_ending_mode_ == LineEndingMode::TxLfToCrLf ||
           line_ending_mode_ == LineEndingMode::NormalizeCrLf;
  }

  [[nodiscard]] constexpr bool is_valid() const noexcept {
    if (baud_rate_ < kMinBaudRate || baud_rate_ > kMaxBaudRate) {
      return false;
    }
    if (data_bits_ != DataBits::Seven && data_bits_ != DataBits::Eight) {
      return false;
    }
    if (stop_bits_ != StopBits::One && stop_bits_ != StopBits::Two) {
      return false;
    }
    return true;
  }

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    if (baud_rate_ < kMinBaudRate || baud_rate_ > kMaxBaudRate) {
      return make_hardware_io_error(HardwareIoError::UnsupportedBaudRate);
    }
    return is_valid() ? foundation::Status::ok()
                      : foundation::Status{foundation::StatusCode::InvalidArgument};
  }

  // Total wire bits transmitted per byte (1 start bit + data bits + optional parity + stop bits).
  [[nodiscard]] constexpr std::uint32_t wire_bits_per_character() const noexcept {
    const std::uint32_t parity_bits = (parity_ == Parity::None) ? 0U : 1U;
    return 1U + static_cast<std::uint32_t>(data_bits_) + parity_bits +
           static_cast<std::uint32_t>(stop_bits_);
  }

  [[nodiscard]] constexpr foundation::Duration wire_duration_for_bytes(
      std::uint64_t byte_count) const noexcept {
    if (!is_valid() || byte_count == 0ULL) {
      return foundation::Duration::zero();
    }
    const std::uint64_t total_bits = byte_count * wire_bits_per_character();
    constexpr std::uint64_t kNsPerSec = 1'000'000'000ULL;
    const std::uint64_t whole_sec = total_bits / baud_rate_;
    const std::uint64_t rem_bits = total_bits % baud_rate_;
    const std::uint64_t ns = (whole_sec * kNsPerSec) + ((rem_bits * kNsPerSec) / baud_rate_);
    return foundation::Duration::from_nanoseconds(static_cast<std::int64_t>(ns));
  }

  // Formats compact framing notation such as `"8N1"`, `"7E1"`, or `"8O2"`.
  [[nodiscard]] foundation::StaticString<7> framing_code() const noexcept {
    foundation::StaticString<7> out{};
    (void)out.append_char((data_bits_ == DataBits::Seven) ? '7' : '8');
    char p_ch = 'N';
    if (parity_ == Parity::Even) {
      p_ch = 'E';
    } else if (parity_ == Parity::Odd) {
      p_ch = 'O';
    }
    (void)out.append_char(p_ch);
    (void)out.append_char((stop_bits_ == StopBits::Two) ? '2' : '1');
    return out;
  }

  [[nodiscard]] constexpr auto operator<=>(const SerialLineConfig&) const noexcept = default;

 private:
  std::uint32_t baud_rate_{115'200U};
  DataBits data_bits_{DataBits::Eight};
  Parity parity_{Parity::None};
  StopBits stop_bits_{StopBits::One};
  FlowControl flow_control_{FlowControl::None};
  LineEndingMode line_ending_mode_{LineEndingMode::RawBinary};
  bool invert_rx_{false};
  bool invert_tx_{false};
};

static_assert(SerialLineConfig::standard_115200_8n1().wire_bits_per_character() == 10U);
static_assert(SerialLineConfig::standard_115200_8n1().is_valid());
static_assert(make_hardware_io_error(HardwareIoError::PinReservedBySystemHardware).raw() != 0);

}  // namespace gbx::api::hardware_io
