/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiHardwareIo
 * File:   ExpansionGpioClient.hpp
 *
 * Layer 2 GPIO, I2C, serial UART, and USB mode control API header for expansion gpio client.
 * Primary types: GpioEdgeEvent, ExpansionPinLease, ExpansionGpioClient.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/HardwareIo/GpioPinConfig.hpp"
#include "gbx/Api/Ipc/Channel.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::hardware_io {

struct GpioEdgeEvent {
  ExpansionPin pin{};
  bool level_high{false};
  std::uint32_t sequence_number{0U};
  foundation::MonotonicTime timestamp{};
};

// Move-only RAII exclusive lease over a single T-Deck Plus Grove / expansion GPIO pin.
// Automatically releases the pin back to safe `InputHighZ` (and drops any GNSS-off arbitration
// interlock for GPIOs 43/44) when destroyed or when the owning process exits.
class ExpansionPinLease {
 public:
  ExpansionPinLease() noexcept = default;

  ExpansionPinLease(GpioPinConfig active_config, ipc::RpcClient pin_control_rpc,
                    ipc::Channel edge_event_channel) noexcept
      : config_(active_config),
        pin_rpc_(std::move(pin_control_rpc)),
        edge_channel_(std::move(edge_event_channel)) {}

  ExpansionPinLease(const ExpansionPinLease&) = delete;
  ExpansionPinLease& operator=(const ExpansionPinLease&) = delete;
  ExpansionPinLease(ExpansionPinLease&&) noexcept = default;
  ExpansionPinLease& operator=(ExpansionPinLease&&) noexcept = default;
  ~ExpansionPinLease() noexcept = default;

  [[nodiscard]] bool is_valid() const noexcept {
    return config_.pin().is_valid() && pin_rpc_.is_connected();
  }
  [[nodiscard]] explicit operator bool() const noexcept { return is_valid(); }

  [[nodiscard]] ExpansionPin pin() const noexcept { return config_.pin(); }
  [[nodiscard]] const GpioPinConfig& config() const noexcept { return config_; }
  [[nodiscard]] system::BorrowedHandle edge_event_handle() const noexcept {
    return edge_channel_.handle();
  }

  [[nodiscard]] foundation::Status reconfigure(
      const GpioPinConfig& updated_config,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] foundation::Expected<bool> read_level(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status write_level(
      bool high,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status toggle_output(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<GpioEdgeEvent> try_next_edge_event() const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<GpioEdgeEvent>> async_wait_edge(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  foundation::Status release() noexcept {
    config_ = GpioPinConfig{};
    (void)edge_channel_.release_handle().reset();
    return pin_rpc_.release_handle().reset();
  }

 private:
  GpioPinConfig config_{};
  ipc::RpcClient pin_rpc_{};
  ipc::Channel edge_channel_{};
};

// Capability-gated user-space client brokering safe access to T-Deck Plus Grove & expansion pins.
class ExpansionGpioClient {
 public:
  static constexpr std::string_view kServiceName = "gbx.hardware_io.expansion_gpio";

  ExpansionGpioClient() noexcept = default;
  explicit ExpansionGpioClient(ipc::RpcClient rpc_connection) noexcept
      : rpc_(std::move(rpc_connection)) {}

  ExpansionGpioClient(const ExpansionGpioClient&) = delete;
  ExpansionGpioClient& operator=(const ExpansionGpioClient&) = delete;
  ExpansionGpioClient(ExpansionGpioClient&&) noexcept = default;
  ExpansionGpioClient& operator=(ExpansionGpioClient&&) noexcept = default;
  ~ExpansionGpioClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<ExpansionGpioClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<ExpansionGpioClient>> async_connect(
      const ipc::ServiceDirectory& directory,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto ep = co_await directory.async_connect_service(
        kServiceName, ipc::ServiceVersion{1U, 0U}, deadline, executor);
    if (!ep.has_value()) {
      co_return foundation::unexpected(ep.error());
    }
    co_return ExpansionGpioClient{
        ipc::RpcClient{std::move(ep.value()), ipc::protocol_id_from_name(kServiceName)}};
  }

  [[nodiscard]] static coroutines::Task<foundation::Expected<ExpansionGpioClient>> async_connect(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return rpc_.handle(); }

  [[nodiscard]] foundation::Expected<std::size_t> list_available_pins(
      std::span<ExpansionPin> out_pins,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<ExpansionPinLease> acquire_pin(
      const GpioPinConfig& config,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Non-blocking WaitSet-backed coroutine acquiring an expansion pin lease.
  // Takes `GpioPinConfig` by value (`8` bytes) so temporary configs passed at call sites can never
  // dangle across coroutine suspension points.
  [[nodiscard]] coroutines::Task<foundation::Expected<ExpansionPinLease>> async_acquire_pin(
      GpioPinConfig config,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

 private:
  ipc::RpcClient rpc_{};
};

}  // namespace gbx::api::hardware_io
