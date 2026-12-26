/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiHardwareIo
 * File:   SerialPort.hpp
 *
 * Layer 2 GPIO, I2C, serial UART, and USB mode control API header for serial port.
 * Primary types: SerialPortIndexTag, SerialPurgeTarget, SerialPortCounters, SerialPortDescriptor.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/HardwareIo/SerialLineConfig.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::hardware_io {

struct SerialPortIndexTag {};
using SerialPortIndex = foundation::StrongId<SerialPortIndexTag, std::uint8_t>;

enum class SerialPurgeTarget : std::uint32_t {
  None = 0U,
  ReceiveFifo = (1U << 0),
  TransmitFifo = (1U << 1),
  BothRxTx = (1U << 0) | (1U << 1),
};

using SerialPurgeMask = foundation::Flags<SerialPurgeTarget>;

// Hardware UART framing, parity, break, modem-control line, and FIFO overrun telemetry counters.
struct SerialPortCounters {
  std::uint64_t rx_bytes_received{0ULL};
  std::uint64_t tx_bytes_sent{0ULL};
  std::uint32_t framing_errors{0U};
  std::uint32_t parity_errors{0U};
  std::uint32_t hardware_fifo_overruns{0U};
  std::uint32_t ring_buffer_overruns{0U};
  std::uint32_t rx_break_conditions{0U};
  bool clear_to_send_active{false};
  bool request_to_send_active{false};
  bool data_terminal_ready_active{false};
  bool data_set_ready_active{false};

  [[nodiscard]] constexpr std::uint32_t total_line_errors() const noexcept {
    return framing_errors + parity_errors + hardware_fifo_overruns + ring_buffer_overruns;
  }
};

// Enumerated hardware or USB CDC-ACM serial port descriptor exposed under `/dev/uart_*`.
struct SerialPortDescriptor {
  static constexpr std::size_t kMaxLabelBytes = 47U;

  SerialPortIndex port_index{};
  storage::Path device_path{};
  foundation::StaticString<kMaxLabelBytes> label{};
  std::uint32_t max_baud_rate{SerialLineConfig::kMaxBaudRate};
  bool supports_hardware_rts_cts{false};
  bool supports_dtr_line{false};
  bool shared_with_onboard_gnss{false};
  bool currently_leased{false};
};

// Move-only RAII exclusive lease over an external hardware UART port (`/dev/uart_ext0`) for
// field debugging of target boards, routers, and microcontrollers from the T-Deck Terminal.
class SerialPort {
 public:
  static constexpr std::uint8_t kUartControlDomain = 0x51U;
  static constexpr std::uint8_t kCmdConfigureLine = 0x01U;
  static constexpr std::uint8_t kCmdSendBreak = 0x02U;
  static constexpr std::uint8_t kCmdPurgeFifos = 0x03U;
  static constexpr std::uint8_t kCmdReadCounters = 0x04U;
  static constexpr std::uint8_t kCmdResetCounters = 0x05U;
  static constexpr std::uint8_t kCmdSetRts = 0x06U;
  static constexpr std::uint8_t kCmdSetDtr = 0x07U;
  static constexpr std::uint8_t kCmdSetModemControl = 0x08U;

  SerialPort() noexcept = default;

  SerialPort(storage::File device_file, SerialPortIndex port_index,
             const SerialLineConfig& active_cfg) noexcept
      : device_file_(std::move(device_file)),
        port_index_(port_index),
        config_(active_cfg) {}

  SerialPort(const SerialPort&) = delete;
  SerialPort& operator=(const SerialPort&) = delete;
  SerialPort(SerialPort&&) noexcept = default;
  SerialPort& operator=(SerialPort&&) noexcept = default;
  ~SerialPort() noexcept = default;

  // Enumerates external UART and USB CDC serial ports available to the caller into `out_ports`.
  [[nodiscard]] static foundation::Expected<std::size_t> enumerate_ports(
      std::span<SerialPortDescriptor> out_ports) noexcept;

  [[nodiscard]] static foundation::Expected<SerialPortDescriptor> query_port_descriptor(
      SerialPortIndex port_index) noexcept;

  // Opens an exclusive capability-checked lease on external UART `port_index` (default `1` -> `/dev/uart_ext0`).
  [[nodiscard]] static foundation::Expected<SerialPort> open(
      const SerialLineConfig& config = SerialLineConfig::standard_115200_8n1(),
      SerialPortIndex port_index = SerialPortIndex{1U}) noexcept;

  [[nodiscard]] static foundation::Expected<SerialPort> open_path(
      const storage::Path& uart_device_path,
      const SerialLineConfig& config = SerialLineConfig::standard_115200_8n1()) noexcept;

  // Zero-latency stateful RX line-ending normalizer for `LineEndingMode::RxCrToLf` and
  // `LineEndingMode::NormalizeCrLf`. Converts standalone `'\r'` immediately into `'\n'` (so
  // single-CR prompts render with zero wait) while coalescing a following `'\n'` from `"\r\n"`
  // sequences even when split across consecutive `read()` / `async_read()` chunks.
  [[nodiscard]] static constexpr std::size_t translate_rx_bytes_in_place(
      LineEndingMode mode, std::span<std::uint8_t> buffer, std::size_t raw_count,
      bool& inout_pending_cr) noexcept {
    const std::size_t bound = (raw_count <= buffer.size()) ? raw_count : buffer.size();
    if (mode != LineEndingMode::RxCrToLf && mode != LineEndingMode::NormalizeCrLf) {
      inout_pending_cr = false;
      return bound;
    }
    std::size_t write_idx = 0U;
    for (std::size_t read_idx = 0U; read_idx < bound; ++read_idx) {
      const std::uint8_t b = buffer[read_idx];
      if (b == static_cast<std::uint8_t>('\r')) {
        buffer[write_idx++] = static_cast<std::uint8_t>('\n');
        inout_pending_cr = true;
      } else if (b == static_cast<std::uint8_t>('\n') && inout_pending_cr) {
        // Coalesce the LF half of a CRLF pair whose CR already emitted '\n'.
        inout_pending_cr = false;
      } else {
        inout_pending_cr = false;
        buffer[write_idx++] = b;
      }
    }
    return write_idx;
  }

  [[nodiscard]] bool is_open() const noexcept { return device_file_.is_open(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_open(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return device_file_.handle(); }
  [[nodiscard]] SerialPortIndex port_index() const noexcept { return port_index_; }
  [[nodiscard]] const SerialLineConfig& config() const noexcept { return config_; }

  [[nodiscard]] foundation::Status configure(const SerialLineConfig& new_config) noexcept {
    if (!is_open()) {
      return foundation::StatusCode::InvalidHandle;
    }
    const foundation::Status valid_st = new_config.validate();
    if (!valid_st.is_ok()) {
      return valid_st;
    }
    const foundation::Status io_st =
        device_file_.device_control_write(kUartControlDomain, kCmdConfigureLine, new_config);
    if (io_st.is_ok()) {
      config_ = new_config;
      rx_pending_cr_ = false;
    }
    return io_st;
  }

  [[nodiscard]] foundation::Expected<std::size_t> read(
      std::span<std::uint8_t> destination) const noexcept {
    if (destination.empty() || !config_.translates_rx_cr()) {
      return device_file_.read(destination);
    }
    for (;;) {
      const auto raw_res = device_file_.read(destination);
      if (!raw_res.has_value() || raw_res.value() == 0U) {
        return raw_res;
      }
      const std::size_t out_n = translate_rx_bytes_in_place(
          config_.line_ending_mode(), destination, raw_res.value(), rx_pending_cr_);
      if (out_n > 0U) {
        return out_n;
      }
      // Single '\n' byte completing a split "\r\n" across reads: fetch the next byte chunk
      // instead of returning 0 (which callers treat as EOF).
    }
  }

  [[nodiscard]] foundation::Expected<std::size_t> write(
      std::span<const std::uint8_t> source) const noexcept {
    return device_file_.write(source);
  }

  [[nodiscard]] foundation::Status write_all(
      std::span<const std::uint8_t> source) const noexcept {
    return device_file_.write_all(source);
  }

  // Writes UTF-8 / ASCII console text, applying `\n` -> `\r\n` translation if configured.
  [[nodiscard]] foundation::Status write_line_translated(std::string_view text) const noexcept {
    if (!config_.translates_tx_lf()) {
      return write_all(std::span<const std::uint8_t>{
          reinterpret_cast<const std::uint8_t*>(text.data()), text.size()});
    }

    std::array<std::uint8_t, 128U> chunk{};
    std::size_t chunk_len = 0U;
    for (const char ch : text) {
      if (ch == '\n' && !tx_prev_cr_) {
        if (chunk_len + 2U > chunk.size()) {
          const foundation::Status st =
              write_all(std::span<const std::uint8_t>{chunk.data(), chunk_len});
          if (!st.is_ok()) {
            return st;
          }
          chunk_len = 0U;
        }
        chunk[chunk_len++] = static_cast<std::uint8_t>('\r');
        chunk[chunk_len++] = static_cast<std::uint8_t>('\n');
      } else {
        if (chunk_len + 1U > chunk.size()) {
          const foundation::Status st =
              write_all(std::span<const std::uint8_t>{chunk.data(), chunk_len});
          if (!st.is_ok()) {
            return st;
          }
          chunk_len = 0U;
        }
        chunk[chunk_len++] = static_cast<std::uint8_t>(ch);
      }
      tx_prev_cr_ = (ch == '\r');
    }
    if (chunk_len > 0U) {
      return write_all(std::span<const std::uint8_t>{chunk.data(), chunk_len});
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_read(
      std::span<std::uint8_t> destination,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (destination.empty() || !config_.translates_rx_cr()) {
      co_return co_await device_file_.async_read(destination, executor, deadline);
    }
    for (;;) {
      const auto raw_res = co_await device_file_.async_read(destination, executor, deadline);
      if (!raw_res.has_value() || raw_res.value() == 0U) {
        co_return raw_res;
      }
      const std::size_t out_n = translate_rx_bytes_in_place(
          config_.line_ending_mode(), destination, raw_res.value(), rx_pending_cr_);
      if (out_n > 0U) {
        co_return out_n;
      }
    }
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_write(
      std::span<const std::uint8_t> source,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    return device_file_.async_write(source, executor, deadline);
  }

  // Transmits a sustained logic-0 UART BREAK condition (e.g. SysRq / bootloader entry on targets).
  [[nodiscard]] foundation::Status send_break(
      foundation::Duration break_duration = foundation::Duration::from_milliseconds(250))
      const noexcept {
    if (!is_open()) {
      return foundation::StatusCode::InvalidHandle;
    }
    if (break_duration.milliseconds() <= 0 || break_duration.milliseconds() > 5'000) {
      return foundation::StatusCode::OutOfRange;
    }
    const auto duration_us = static_cast<std::uint32_t>(break_duration.microseconds());
    return device_file_.device_control_write(kUartControlDomain, kCmdSendBreak, duration_us);
  }

  [[nodiscard]] foundation::Status purge_fifos(
      SerialPurgeTarget target = SerialPurgeTarget::BothRxTx) const noexcept {
    if (!is_open()) {
      return foundation::StatusCode::InvalidHandle;
    }
    if (target == SerialPurgeTarget::ReceiveFifo || target == SerialPurgeTarget::BothRxTx) {
      rx_pending_cr_ = false;
    }
    if (target == SerialPurgeTarget::TransmitFifo || target == SerialPurgeTarget::BothRxTx) {
      tx_prev_cr_ = false;
    }
    const auto raw_mask = static_cast<std::uint8_t>(target);
    return device_file_.device_control_write(kUartControlDomain, kCmdPurgeFifos, raw_mask);
  }

  [[nodiscard]] foundation::Status set_rts_asserted(bool asserted) const noexcept {
    if (!is_open()) {
      return foundation::StatusCode::InvalidHandle;
    }
    const std::uint8_t flag = asserted ? 1U : 0U;
    return device_file_.device_control_write(kUartControlDomain, kCmdSetRts, flag);
  }

  [[nodiscard]] foundation::Status set_dtr_asserted(bool asserted) const noexcept {
    if (!is_open()) {
      return foundation::StatusCode::InvalidHandle;
    }
    const std::uint8_t flag = asserted ? 1U : 0U;
    return device_file_.device_control_write(kUartControlDomain, kCmdSetDtr, flag);
  }

  // Atomically updates both DTR and RTS control lines (e.g. target MCU auto-bootloader reset).
  [[nodiscard]] foundation::Status set_modem_control_lines(bool dtr_asserted,
                                                           bool rts_asserted) const noexcept {
    if (!is_open()) {
      return foundation::StatusCode::InvalidHandle;
    }
    const auto mask = static_cast<std::uint8_t>((dtr_asserted ? 0x01U : 0x00U) |
                                                (rts_asserted ? 0x02U : 0x00U));
    return device_file_.device_control_write(kUartControlDomain, kCmdSetModemControl, mask);
  }

  [[nodiscard]] foundation::Expected<SerialPortCounters> query_counters() const noexcept {
    if (!is_open()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    return device_file_.device_control_read<SerialPortCounters>(kUartControlDomain,
                                                                kCmdReadCounters);
  }

  [[nodiscard]] foundation::Status reset_counters() const noexcept {
    if (!is_open()) {
      return foundation::StatusCode::InvalidHandle;
    }
    const auto cmd =
        storage::DeviceControlCommand::no_payload(kUartControlDomain, kCmdResetCounters);
    const auto res = device_file_.device_control(cmd);
    return res.has_value() ? foundation::Status::ok() : res.error();
  }

  foundation::Status close() noexcept {
    rx_pending_cr_ = false;
    tx_prev_cr_ = false;
    return device_file_.close();
  }

 private:
  storage::File device_file_{};
  SerialPortIndex port_index_{};
  SerialLineConfig config_{};
  mutable bool rx_pending_cr_{false};
  mutable bool tx_prev_cr_{false};
};

// Compile-time verification of stateful RX CR/CRLF -> LF translation across split chunks.
static_assert([]() constexpr {
  std::array<std::uint8_t, 8U> chunk1{'A', 'T', '\r', 'O', 'K', '\r'};
  std::array<std::uint8_t, 4U> chunk2{'\n', '>'};
  bool pending_cr = false;
  const std::size_t n1 = SerialPort::translate_rx_bytes_in_place(
      LineEndingMode::RxCrToLf, chunk1, 6U, pending_cr);
  const std::size_t n2 = SerialPort::translate_rx_bytes_in_place(
      LineEndingMode::NormalizeCrLf, chunk2, 2U, pending_cr);
  return n1 == 6U && chunk1[2] == '\n' && chunk1[5] == '\n' && n2 == 1U && chunk2[0] == '>';
}());

}  // namespace gbx::api::hardware_io
