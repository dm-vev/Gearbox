/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiHardwareIo
 * File:   I2cProbeClient.hpp
 *
 * Layer 2 GPIO, I2C, serial UART, and USB mode control API header for i2c probe client.
 * Primary types: I2cBusClockSpeed, I2cBusScanReport, I2cProbeClient.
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

#include "gbx/Api/HardwareIo/I2cAddress.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::hardware_io {

enum class I2cBusClockSpeed : std::uint8_t {
  Standard100kHz = 0,
  Fast400kHz = 1,
};

// 128-bit bus scan report covering all 7-bit I2C addresses (`0x08..0x77`) on the Grove connector.
struct I2cBusScanReport {
  std::array<std::uint8_t, 16U> ack_bitmap{};
  foundation::Duration scan_duration{};
  bool sda_line_stuck_low{false};
  bool scl_line_stuck_low{false};

  constexpr void mark_present(I2cAddress address) noexcept {
    const std::uint8_t raw = address.raw_7bit();
    if (raw < 128U) {
      ack_bitmap[raw >> 3U] =
          static_cast<std::uint8_t>(ack_bitmap[raw >> 3U] | (1U << (raw & 0x07U)));
    }
  }

  [[nodiscard]] constexpr bool responded(I2cAddress address) const noexcept {
    const std::uint8_t raw = address.raw_7bit();
    return raw < 128U && ((ack_bitmap[raw >> 3U] & (1U << (raw & 0x07U))) != 0U);
  }

  [[nodiscard]] constexpr std::size_t detected_count(bool exclude_onboard = false) const noexcept {
    std::size_t total = 0U;
    for (std::uint8_t addr = I2cAddress::kMinValid7Bit; addr <= I2cAddress::kMaxValid7Bit; ++addr) {
      const I2cAddress candidate = I2cAddress::from_7bit_unchecked(addr);
      if (responded(candidate)) {
        if (!exclude_onboard || !candidate.is_protected_onboard_controller()) {
          ++total;
        }
      }
    }
    return total;
  }
};

// Expansion Grove I2C bus scanner & register probe tool for Terminal hardware diagnostics
// (`i2c scan`, `i2c dump`, `i2c get`, `i2c set`). Enforces write protection on T-Deck's internal
// keyboard, touch, and audio codec addresses so user probing cannot freeze system input.
class I2cProbeClient {
 public:
  static constexpr std::string_view kServiceName = "gbx.hardware_io.i2c_probe";
  static constexpr std::size_t kMaxSingleTransferBytes = 256U;

  I2cProbeClient() noexcept = default;
  explicit I2cProbeClient(ipc::RpcClient rpc_connection) noexcept
      : rpc_(std::move(rpc_connection)) {}

  I2cProbeClient(const I2cProbeClient&) = delete;
  I2cProbeClient& operator=(const I2cProbeClient&) = delete;
  I2cProbeClient(I2cProbeClient&&) noexcept = default;
  I2cProbeClient& operator=(I2cProbeClient&&) noexcept = default;
  ~I2cProbeClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<I2cProbeClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<I2cProbeClient>> async_connect(
      const ipc::ServiceDirectory& directory,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto ep = co_await directory.async_connect_service(
        kServiceName, ipc::ServiceVersion{1U, 0U}, deadline, executor);
    if (!ep.has_value()) {
      co_return foundation::unexpected(ep.error());
    }
    co_return I2cProbeClient{
        ipc::RpcClient{std::move(ep.value()), ipc::protocol_id_from_name(kServiceName)}};
  }

  [[nodiscard]] static coroutines::Task<foundation::Expected<I2cProbeClient>> async_connect(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return rpc_.handle(); }

  [[nodiscard]] foundation::Expected<I2cBusScanReport> scan_bus(
      I2cBusClockSpeed clock_speed = I2cBusClockSpeed::Standard100kHz,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Non-blocking WaitSet-backed coroutine awaiting completion of the 112-address I2C scan on the
  // hardware broker without stalling the caller's EventLoop.
  [[nodiscard]] coroutines::Task<foundation::Expected<I2cBusScanReport>> async_scan_bus(
      I2cBusClockSpeed clock_speed = I2cBusClockSpeed::Standard100kHz,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<bool> probe_address(
      I2cAddress target,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status read_registers(
      I2cAddress target, std::uint8_t start_register, std::span<std::uint8_t> out_bytes,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_read_registers(
      I2cAddress target, std::uint8_t start_register, std::span<std::uint8_t> out_bytes,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<std::uint8_t> read_register_u8(
      I2cAddress target, std::uint8_t reg_addr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    std::uint8_t val = 0U;
    const foundation::Status st =
        read_registers(target, reg_addr, std::span<std::uint8_t>{&val, 1U}, deadline);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return val;
  }

  [[nodiscard]] foundation::Expected<std::uint16_t> read_register_be16(
      I2cAddress target, std::uint8_t reg_addr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    std::array<std::uint8_t, 2U> buf{};
    const foundation::Status st = read_registers(target, reg_addr, buf, deadline);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return foundation::read_big_endian_u16(buf.data());
  }

  // Writes register bytes to an external Grove target; rejects protected onboard controllers.
  [[nodiscard]] foundation::Status write_registers(
      I2cAddress target, std::uint8_t start_register, std::span<const std::uint8_t> payload,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    const foundation::Status perm_st = target.validate_user_mutation_allowed();
    if (!perm_st.is_ok()) {
      return perm_st;
    }
    if (payload.size() > kMaxSingleTransferBytes) {
      return foundation::StatusCode::MessageTooLarge;
    }
    return write_registers_raw(target, start_register, payload, deadline);
  }

  [[nodiscard]] foundation::Status write_register_u8(
      I2cAddress target, std::uint8_t reg_addr, std::uint8_t value,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    return write_registers(target, reg_addr, std::span<const std::uint8_t>{&value, 1U}, deadline);
  }

  [[nodiscard]] foundation::Status raw_write_then_read(
      I2cAddress target, std::span<const std::uint8_t> tx_bytes,
      std::span<std::uint8_t> rx_bytes,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!tx_bytes.empty()) {
      const foundation::Status perm_st = target.validate_user_mutation_allowed();
      if (!perm_st.is_ok()) {
        return perm_st;
      }
    }
    return raw_write_then_read_impl(target, tx_bytes, rx_bytes, deadline);
  }

 private:
  [[nodiscard]] foundation::Status write_registers_raw(
      I2cAddress target, std::uint8_t start_register, std::span<const std::uint8_t> payload,
      foundation::Deadline deadline) const noexcept;

  [[nodiscard]] foundation::Status raw_write_then_read_impl(
      I2cAddress target, std::span<const std::uint8_t> tx_bytes,
      std::span<std::uint8_t> rx_bytes, foundation::Deadline deadline) const noexcept;

  ipc::RpcClient rpc_{};
};

}  // namespace gbx::api::hardware_io
