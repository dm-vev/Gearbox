/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiHardwareIo
 * File:   UsbModeClient.hpp
 *
 * Layer 2 GPIO, I2C, serial UART, and USB mode control API header for usb mode client.
 * Primary types: UsbStatusEvent, UsbStatusSubscription, UsbModeClient.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>
#include <string_view>
#include <utility>

#include "gbx/Api/HardwareIo/SerialLineConfig.hpp"
#include "gbx/Api/HardwareIo/UsbOperatingMode.hpp"
#include "gbx/Api/Ipc/EventBusClient.hpp"
#include "gbx/Api/Ipc/EventTopic.hpp"
#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/Storage/FileAttributes.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::hardware_io {

// Typed EventBus broadcast emitted by `gbx.hardware_io.usb_controller` on every USB-C VBUS,
// host enumeration, Mass Storage block handoff, cable-unplug auto-reclaim, or mode transition.
struct UsbStatusEvent {
  UsbCMode previous_mode{UsbCMode::ChargingOnly};
  UsbTransitionReason reason{UsbTransitionReason::UserRequestedSwitch};
  UsbConnectionStatus status{};
  storage::MediaGeneration active_sd_generation{};
  bool sd_remounted_read_only{false};
  std::uint64_t sequence_number{0ULL};
  foundation::MonotonicTime timestamp{};

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    if (const auto st = writer.write_u8(static_cast<std::uint8_t>(previous_mode)); !st.is_ok()) {
      return st;
    }
    if (const auto st = writer.write_u8(static_cast<std::uint8_t>(reason)); !st.is_ok()) {
      return st;
    }
    if (const auto st = writer.write_u8(static_cast<std::uint8_t>(status.active_mode));
        !st.is_ok()) {
      return st;
    }
    if (const auto st = writer.write_u8(static_cast<std::uint8_t>(status.link_state));
        !st.is_ok()) {
      return st;
    }
    if (const auto st = writer.write_bool(status.vbus_present); !st.is_ok()) {
      return st;
    }
    if (const auto st = writer.write_bool(status.sd_card_exclusively_owned_by_host); !st.is_ok()) {
      return st;
    }
    if (const auto st = writer.write_bool(status.host_write_in_progress); !st.is_ok()) {
      return st;
    }
    if (const auto st = writer.write_u16(status.negotiated_bus_current_ma); !st.is_ok()) {
      return st;
    }
    if (const auto st = writer.write_u64(status.msc_blocks_read); !st.is_ok()) {
      return st;
    }
    if (const auto st = writer.write_u64(status.msc_blocks_written); !st.is_ok()) {
      return st;
    }
    if (const auto st = writer.write_monotonic_time(status.last_activity_time); !st.is_ok()) {
      return st;
    }
    if (const auto st = writer.write_u32(active_sd_generation.raw()); !st.is_ok()) {
      return st;
    }
    if (const auto st = writer.write_bool(sd_remounted_read_only); !st.is_ok()) {
      return st;
    }
    if (const auto st = writer.write_u64(sequence_number); !st.is_ok()) {
      return st;
    }
    return writer.write_monotonic_time(timestamp);
  }

  [[nodiscard]] static foundation::Expected<UsbStatusEvent> decode(
      ipc::MessageReader& reader) noexcept {
    const auto prev = reader.read_u8();
    const auto rsn = reader.read_u8();
    const auto act = reader.read_u8();
    const auto lnk = reader.read_u8();
    const auto vbus = reader.read_bool();
    const auto host_sd = reader.read_bool();
    const auto host_wr = reader.read_bool();
    const auto ma = reader.read_u16();
    const auto rd_blk = reader.read_u64();
    const auto wr_blk = reader.read_u64();
    const auto last_ts = reader.read_monotonic_time();
    const auto gen = reader.read_u32();
    const auto ro = reader.read_bool();
    const auto seq = reader.read_u64();
    const auto ts = reader.read_monotonic_time();
    if (!prev.has_value()) return foundation::unexpected(prev.error());
    if (!rsn.has_value()) return foundation::unexpected(rsn.error());
    if (!act.has_value()) return foundation::unexpected(act.error());
    if (!lnk.has_value()) return foundation::unexpected(lnk.error());
    if (!vbus.has_value()) return foundation::unexpected(vbus.error());
    if (!host_sd.has_value()) return foundation::unexpected(host_sd.error());
    if (!host_wr.has_value()) return foundation::unexpected(host_wr.error());
    if (!ma.has_value()) return foundation::unexpected(ma.error());
    if (!rd_blk.has_value()) return foundation::unexpected(rd_blk.error());
    if (!wr_blk.has_value()) return foundation::unexpected(wr_blk.error());
    if (!last_ts.has_value()) return foundation::unexpected(last_ts.error());
    if (!gen.has_value()) return foundation::unexpected(gen.error());
    if (!ro.has_value()) return foundation::unexpected(ro.error());
    if (!seq.has_value()) return foundation::unexpected(seq.error());
    if (!ts.has_value()) return foundation::unexpected(ts.error());

    UsbStatusEvent ev{};
    ev.previous_mode = static_cast<UsbCMode>(prev.value());
    ev.reason = static_cast<UsbTransitionReason>(rsn.value());
    ev.status.active_mode = static_cast<UsbCMode>(act.value());
    ev.status.link_state = static_cast<UsbHostLinkState>(lnk.value());
    ev.status.vbus_present = vbus.value();
    ev.status.sd_card_exclusively_owned_by_host = host_sd.value();
    ev.status.host_write_in_progress = host_wr.value();
    ev.status.negotiated_bus_current_ma = ma.value();
    ev.status.msc_blocks_read = rd_blk.value();
    ev.status.msc_blocks_written = wr_blk.value();
    ev.status.last_activity_time = last_ts.value();
    ev.active_sd_generation = storage::MediaGeneration{gen.value()};
    ev.sd_remounted_read_only = ro.value();
    ev.sequence_number = seq.value();
    ev.timestamp = ts.value();
    return ev;
  }
};

inline constexpr std::string_view kUsbStatusTopicName = "gbx.hardware_io.usb_status";
inline constexpr auto kUsbStatusTopic =
    ipc::TypedEventTopic<UsbStatusEvent, 1U, ipc::DeliveryQos::DropOldest,
                         ipc::RetainedStatePolicy::RetainLatestPerTopic>::
        from_name(kUsbStatusTopicName);

static_assert(ipc::detail::WireSafeEventPayload<UsbStatusEvent>);

// Move-only RAII EventBus subscription decoding typed `UsbStatusEvent` transitions.
class UsbStatusSubscription {
 public:
  UsbStatusSubscription() noexcept = default;
  explicit UsbStatusSubscription(ipc::TopicSubscription inner) noexcept
      : subscription_(std::move(inner)) {}

  UsbStatusSubscription(const UsbStatusSubscription&) = delete;
  UsbStatusSubscription& operator=(const UsbStatusSubscription&) = delete;
  UsbStatusSubscription(UsbStatusSubscription&&) noexcept = default;
  UsbStatusSubscription& operator=(UsbStatusSubscription&&) noexcept = default;
  ~UsbStatusSubscription() noexcept = default;

  [[nodiscard]] bool is_active() const noexcept { return subscription_.is_active(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_active(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return subscription_.handle(); }
  void unsubscribe() noexcept { subscription_.unsubscribe(); }

  [[nodiscard]] foundation::Expected<UsbStatusEvent> try_next_event() noexcept {
    const auto raw = subscription_.try_next_event();
    if (!raw.has_value()) {
      return foundation::unexpected(raw.error());
    }
    return raw.value().decode_struct<UsbStatusEvent>();
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<UsbStatusEvent>> async_next_event(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    const auto raw = co_await subscription_.async_next_event(executor, deadline);
    if (!raw.has_value()) {
      co_return foundation::unexpected(raw.error());
    }
    co_return raw.value().decode_struct<UsbStatusEvent>();
  }

 private:
  ipc::TopicSubscription subscription_{};
};

// Safe USB-C personality client delegating atomic `/sd` Mass Storage handoff & reclaim to the
// `gbx.hardware_io.usb_controller` daemon (which coordinates directly with `StorageMountService` to
// enforce `SessionIsolationPolicy` Decoy/Locked/Guest MSC vetoes, drain active writer `VolumePin`s,
// preserve read-only session remounting, and automatically reclaim `/sd` on client crash or cable
// unplug so `/sd` is never stranded unmounted).
class UsbModeClient {
 public:
  static constexpr std::string_view kServiceName = "gbx.hardware_io.usb_controller";
  static constexpr ipc::MethodOrdinal kMethodQueryStatus{1U};
  static constexpr ipc::MethodOrdinal kMethodSwitchModeAtomic{2U};

  UsbModeClient() noexcept = default;
  explicit UsbModeClient(ipc::RpcClient rpc_connection) noexcept
      : rpc_(std::move(rpc_connection)) {}

  UsbModeClient(const UsbModeClient&) = delete;
  UsbModeClient& operator=(const UsbModeClient&) = delete;
  UsbModeClient(UsbModeClient&&) noexcept = default;
  UsbModeClient& operator=(UsbModeClient&&) noexcept = default;
  ~UsbModeClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<UsbModeClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<UsbModeClient>> async_connect(
      const ipc::ServiceDirectory& directory,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto ep = co_await directory.async_connect_service(
        kServiceName, ipc::ServiceVersion{1U, 0U}, deadline, executor);
    if (!ep.has_value()) {
      co_return foundation::unexpected(ep.error());
    }
    co_return UsbModeClient{
        ipc::RpcClient{std::move(ep.value()), ipc::protocol_id_from_name(kServiceName)}};
  }

  [[nodiscard]] static coroutines::Task<foundation::Expected<UsbModeClient>> async_connect(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return rpc_.handle(); }

  [[nodiscard]] foundation::Expected<UsbConnectionStatus> query_status(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Executes an atomic daemon-side USB-C mode transition (`kMethodSwitchModeAtomic`).
  // All `StorageMountService` policy checks (`SessionIsolationPolicy`), active `VolumePin` drain
  // waits, USB PHY reconfiguration, rollback on PHY failure, read-only session remounts, and
  // surprise-unplug recovery run atomically inside the system daemon rather than the client.
  [[nodiscard]] foundation::Status switch_mode(
      UsbCMode requested_mode,
      bool force_unplug_active_msc = false,
      foundation::Deadline drain_deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_connected()) {
      return foundation::StatusCode::InvalidHandle;
    }
    ipc::InlineMessageWriter<32U> req{};
    (void)req.write_u8(static_cast<std::uint8_t>(requested_mode));
    (void)req.write_bool(force_unplug_active_msc);
    (void)req.write_u64(drain_deadline.absolute_nanoseconds());
    ipc::InlineMessageReceiveBuffer<32U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    return rpc_.call(kMethodSwitchModeAtomic, req, rep, drain_deadline);
  }

  // Non-blocking WaitSet-driven C++20 coroutine submitting `kMethodSwitchModeAtomic` via
  // `RpcClient::async_call` without blocking the caller's `EventLoop`.
  [[nodiscard]] coroutines::Task<foundation::Status> async_switch_mode(
      UsbCMode requested_mode,
      bool force_unplug_active_msc = false,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline drain_deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_connected()) {
      co_return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    ipc::InlineMessageWriter<32U> req{};
    (void)req.write_u8(static_cast<std::uint8_t>(requested_mode));
    (void)req.write_bool(force_unplug_active_msc);
    (void)req.write_u64(drain_deadline.absolute_nanoseconds());
    ipc::InlineMessageReceiveBuffer<32U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    co_return co_await rpc_.async_call(
        kMethodSwitchModeAtomic, req, rep, drain_deadline, executor);
  }

  // Immediate anti-juice-jacking data disconnect (`UsbCMode::ChargingOnly`).
  [[nodiscard]] foundation::Status enter_charging_only_mode(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    return switch_mode(UsbCMode::ChargingOnly, true, deadline);
  }

  [[nodiscard]] foundation::Expected<ipc::TopicSubscription> subscribe_usb_status(
      const ipc::EventBusClient& event_bus,
      std::uint16_t queue_depth = 8U,
      bool receive_retained = true) const noexcept {
    return event_bus.subscribe_typed(kUsbStatusTopic, queue_depth, receive_retained);
  }

  [[nodiscard]] foundation::Expected<UsbStatusSubscription> subscribe_typed_usb_status(
      const ipc::EventBusClient& event_bus,
      std::uint16_t queue_depth = 8U,
      bool receive_retained = true) const noexcept {
    auto sub = subscribe_usb_status(event_bus, queue_depth, receive_retained);
    if (!sub.has_value()) {
      return foundation::unexpected(sub.error());
    }
    return UsbStatusSubscription{std::move(sub.value())};
  }

 private:
  ipc::RpcClient rpc_{};
};

}  // namespace gbx::api::hardware_io
