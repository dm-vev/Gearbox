/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiPower
 * File:   BatteryMonitor.hpp
 *
 * Layer 2 battery, charger, communication profile, and wake-lock API header for battery monitor.
 * Primary types: BatteryAlertThresholds, BatteryMonitor.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>
#include <string_view>
#include <utility>

#include "gbx/Api/Ipc/EventTopic.hpp"
#include "gbx/Api/Ipc/MessageHeader.hpp"
#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/Power/BatteryStatus.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/WaitSet.hpp"
#include "gbx/Api/System/WaitSignal.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::power {

inline constexpr std::string_view kBatteryMonitorServiceName = "gbx.power.battery";
inline constexpr ipc::ProtocolId kBatteryMonitorProtocol =
    ipc::protocol_id_from_name(kBatteryMonitorServiceName);

inline constexpr auto kBatteryTelemetryTopic =
    ipc::TypedEventTopic<BatteryStatus, 1U, ipc::DeliveryQos::DropOldest,
                         ipc::RetainedStatePolicy::RetainLatestPerTopic>::
        from_name("gbx.power.battery_telemetry");

// Threshold and coalescing filter bounding battery update wakeups so the 18px StatusBar and
// background daemons wake ONLY when state-of-charge or alert tiers cross meaningful boundaries.
struct BatteryAlertThresholds {
  std::uint8_t low_warning_percent{15U};
  std::uint8_t critical_low_percent{5U};
  std::uint8_t min_soc_step_percent{1U};
  std::uint16_t min_voltage_step_mv{25U};
  foundation::Duration min_update_interval{foundation::Duration::from_seconds(10)};

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    if (critical_low_percent == 0U || low_warning_percent <= critical_low_percent ||
        low_warning_percent > 50U) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (min_soc_step_percent == 0U || min_soc_step_percent > 25U) {
      return foundation::StatusCode::OutOfRange;
    }
    if (min_update_interval.nanoseconds() < 0 || min_update_interval.is_infinite()) {
      return foundation::StatusCode::InvalidArgument;
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    (void)writer.write_u8(low_warning_percent);
    (void)writer.write_u8(critical_low_percent);
    (void)writer.write_u8(min_soc_step_percent);
    (void)writer.write_u16(min_voltage_step_mv);
    return writer.write_duration(min_update_interval);
  }

  [[nodiscard]] constexpr bool operator==(const BatteryAlertThresholds&) const noexcept = default;
};

// Move-only RAII client for LiPo pack polling and tickless threshold-alert streaming.
// All `async_*` methods suspend non-blockingly on `WaitSet` / `EventLoop` without blocking Core 1.
class BatteryMonitor {
 public:
  static constexpr ipc::MethodOrdinal kMethodReadStatus = 1U;
  static constexpr ipc::MethodOrdinal kMethodSetThresholds = 2U;

  BatteryMonitor() noexcept = default;

  BatteryMonitor(system::DescriptorHandle monitor_channel,
                 const BatteryAlertThresholds& active_thresholds) noexcept
      : rpc_(std::move(monitor_channel), kBatteryMonitorProtocol), thresholds_(active_thresholds) {}

  BatteryMonitor(const BatteryMonitor&) = delete;
  BatteryMonitor& operator=(const BatteryMonitor&) = delete;
  BatteryMonitor(BatteryMonitor&&) noexcept = default;
  BatteryMonitor& operator=(BatteryMonitor&&) noexcept = default;
  ~BatteryMonitor() noexcept = default;

  [[nodiscard]] static foundation::Expected<BatteryMonitor> connect(
      const BatteryAlertThresholds& thresholds = BatteryAlertThresholds{},
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<BatteryMonitor>> async_connect(
      BatteryAlertThresholds thresholds = BatteryAlertThresholds{},
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    const foundation::Status valid_st = thresholds.validate();
    if (!valid_st.is_ok()) {
      co_return foundation::unexpected(valid_st);
    }
    auto dir = ipc::ServiceDirectory::connect(foundation::Deadline::immediate());
    if (!dir.has_value()) {
      co_return foundation::unexpected(dir.error());
    }
    auto handle_res = co_await dir.value().async_connect_service(
        kBatteryMonitorServiceName, ipc::ServiceVersion{1U, 0U}, deadline, executor);
    if (!handle_res.has_value()) {
      co_return foundation::unexpected(handle_res.error());
    }
    BatteryMonitor monitor{std::move(handle_res).value(), thresholds};
    const foundation::Status cfg_st =
        co_await monitor.async_set_thresholds(thresholds, executor, deadline);
    if (!cfg_st.is_ok()) {
      co_return foundation::unexpected(cfg_st);
    }
    co_return monitor;
  }

  [[nodiscard]] static BatteryMonitor adopt(
      system::DescriptorHandle monitor_channel,
      const BatteryAlertThresholds& thresholds = BatteryAlertThresholds{}) noexcept {
    return BatteryMonitor{std::move(monitor_channel), thresholds};
  }

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle channel_handle() const noexcept { return rpc_.handle(); }
  [[nodiscard]] const BatteryAlertThresholds& thresholds() const noexcept { return thresholds_; }

  // Immediately samples or fetches the latest filtered LiPo battery status.
  [[nodiscard]] foundation::Expected<BatteryStatus> read_status(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<BatteryStatus>> async_read_status(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    ipc::InlineMessageWriter<16U> req{};
    ipc::InlineMessageReceiveBuffer<96U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    const foundation::Status st =
        co_await rpc_.async_call(kMethodReadStatus, req, rep, deadline, executor);
    if (!st.is_ok()) {
      co_return foundation::unexpected(st);
    }
    co_return BatteryStatus::decode(rep);
  }

  // Non-blocking check for a queued threshold-crossing or periodic `BatteryStatus` update.
  [[nodiscard]] foundation::Expected<foundation::Optional<BatteryStatus>>
  poll_battery_update() noexcept;

  // Tickless C++20 coroutine suspending on `WaitSet` until the next threshold-crossing update.
  [[nodiscard]] coroutines::Task<foundation::Expected<BatteryStatus>> async_next_battery_update(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    if (!is_connected()) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    for (;;) {
      const auto polled = poll_battery_update();
      if (!polled.has_value()) {
        co_return foundation::unexpected(polled.error());
      }
      if (polled.value().has_value()) {
        co_return polled.value().value();
      }

      const auto ready = co_await system::async_wait_handle_once(
          rpc_.handle(), system::SignalMask::channel_readable_or_closed(), deadline, executor);
      if (!ready.has_value()) {
        co_return foundation::unexpected(ready.error());
      }
      if (ready.value().is_peer_closed() && !ready.value().is_readable()) {
        const auto final_drain = poll_battery_update();
        if (final_drain.has_value() && final_drain.value().has_value()) {
          co_return final_drain.value().value();
        }
        co_return foundation::unexpected(foundation::Status{foundation::StatusCode::PeerClosed});
      }
    }
  }

  [[nodiscard]] foundation::Status set_thresholds(
      const BatteryAlertThresholds& updated_thresholds,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_set_thresholds(
      BatteryAlertThresholds updated_thresholds,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    const foundation::Status valid_st = updated_thresholds.validate();
    if (!valid_st.is_ok()) {
      co_return valid_st;
    }
    ipc::InlineMessageWriter<64U> req{};
    const foundation::Status enc_st = updated_thresholds.encode(req);
    if (!enc_st.is_ok()) {
      co_return enc_st;
    }
    ipc::InlineMessageReceiveBuffer<32U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    const foundation::Status call_st =
        co_await rpc_.async_call(kMethodSetThresholds, req, rep, deadline, executor);
    if (call_st.is_ok()) {
      thresholds_ = updated_thresholds;
    }
    co_return call_st;
  }

 private:
  ipc::RpcClient rpc_{};
  BatteryAlertThresholds thresholds_{};
};

static_assert(BatteryAlertThresholds{}.validate().is_ok());

}  // namespace gbx::api::power
