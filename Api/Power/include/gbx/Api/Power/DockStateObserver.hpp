/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiPower
 * File:   DockStateObserver.hpp
 *
 * Layer 2 battery, charger, communication profile, and wake-lock API header for dock state observer.
 * Primary types: DockPosture, DeskDockPolicy, DockStateSnapshot, DockStateObserver.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <compare>
#include <cstdint>
#include <string_view>
#include <utility>

#include "gbx/Api/Ipc/EventTopic.hpp"
#include "gbx/Api/Ipc/MessageHeader.hpp"
#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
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

inline constexpr std::string_view kDockStateServiceName = "gbx.power.dock_state_service";
inline constexpr ipc::ProtocolId kDockStateProtocol =
    ipc::protocol_id_from_name(kDockStateServiceName);

// Physical power & USB-C docking posture of the T-Deck Plus communicator.
enum class DockPosture : std::uint8_t {
  HandheldBattery = 0U,      // Unplugged portable operation on internal 2000 mAh LiPo
  UsbHostDataTethered = 1U,  // Connected to PC USB host (MSC / CDC / Serial monitor)
  DeskDockWallPowered = 2U,  // Powered by dedicated USB-C charger / bedside cradle
};

[[nodiscard]] constexpr std::string_view dock_posture_name(DockPosture posture) noexcept {
  switch (posture) {
    case DockPosture::HandheldBattery:
      return "HandheldBattery";
    case DockPosture::UsbHostDataTethered:
      return "UsbHostDataTethered";
    case DockPosture::DeskDockWallPowered:
      return "DeskDockWallPowered";
  }
  return "Unknown";
}

// User-configurable BlackBerry bedside/desk-stand behavior when externally powered via USB-C.
struct DeskDockPolicy {
  static constexpr std::uint16_t kMaxBrightnessPermille = 1000U;

  bool enable_bedside_clock_hud{true};
  bool keep_display_dimmed_awake{true};
  std::uint16_t dock_display_brightness_permille{180U};
  bool allow_always_connected_wifi_override{true};
  bool auto_trigger_companion_backup{true};
  std::uint8_t battery_charge_ceiling_percent{100U};  // e.g. 80% desk longevity cap or 100%

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    if (dock_display_brightness_permille > kMaxBrightnessPermille) {
      return foundation::StatusCode::OutOfRange;
    }
    if (battery_charge_ceiling_percent < 50U || battery_charge_ceiling_percent > 100U) {
      return foundation::StatusCode::OutOfRange;
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    (void)writer.write_bool(enable_bedside_clock_hud);
    (void)writer.write_bool(keep_display_dimmed_awake);
    (void)writer.write_u16(dock_display_brightness_permille);
    (void)writer.write_bool(allow_always_connected_wifi_override);
    (void)writer.write_bool(auto_trigger_companion_backup);
    return writer.write_u8(battery_charge_ceiling_percent);
  }

  [[nodiscard]] static foundation::Expected<DeskDockPolicy> decode(
      ipc::MessageReader& reader) noexcept {
    const auto hud = reader.read_bool();
    const auto awk = reader.read_bool();
    const auto brt = reader.read_u16();
    const auto wifi = reader.read_bool();
    const auto bak = reader.read_bool();
    const auto cap = reader.read_u8();
    if (!hud.has_value() || !awk.has_value() || !brt.has_value() || !wifi.has_value() ||
        !bak.has_value() || !cap.has_value()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    DeskDockPolicy out{
        hud.value(), awk.value(), brt.value(), wifi.value(), bak.value(), cap.value(),
    };
    const foundation::Status valid_st = out.validate();
    if (!valid_st.is_ok()) {
      return foundation::unexpected(valid_st);
    }
    return out;
  }

  [[nodiscard]] constexpr bool operator==(const DeskDockPolicy&) const noexcept = default;
};

// Snapshot of current dock state and effective overrides (never overrides Airplane RF lock!).
struct DockStateSnapshot {
  DockPosture posture{DockPosture::HandheldBattery};
  bool bedside_clock_hud_active{false};
  bool always_connected_wifi_override_active{false};
  bool airplane_mode_blocking_wifi_override{false};
  foundation::MonotonicTime posture_entered_at{};
  DeskDockPolicy policy{};

  [[nodiscard]] constexpr bool is_externally_powered() const noexcept {
    return posture != DockPosture::HandheldBattery;
  }

  [[nodiscard]] constexpr bool is_desk_dock_mode() const noexcept {
    return posture == DockPosture::DeskDockWallPowered;
  }

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    (void)writer.write_u8(static_cast<std::uint8_t>(posture));
    (void)writer.write_bool(bedside_clock_hud_active);
    (void)writer.write_bool(always_connected_wifi_override_active);
    (void)writer.write_bool(airplane_mode_blocking_wifi_override);
    (void)writer.write_monotonic_time(posture_entered_at);
    return policy.encode(writer);
  }

  [[nodiscard]] static foundation::Expected<DockStateSnapshot> decode(
      ipc::MessageReader& reader) noexcept {
    const auto raw_pos = reader.read_u8();
    const auto hud_act = reader.read_bool();
    const auto wifi_act = reader.read_bool();
    const auto air_blk = reader.read_bool();
    const auto ts = reader.read_monotonic_time();
    if (!raw_pos.has_value() || !hud_act.has_value() || !wifi_act.has_value() ||
        !air_blk.has_value() || !ts.has_value() ||
        raw_pos.value() > static_cast<std::uint8_t>(DockPosture::DeskDockWallPowered)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const auto pol = DeskDockPolicy::decode(reader);
    if (!pol.has_value()) {
      return foundation::unexpected(pol.error());
    }
    return DockStateSnapshot{
        static_cast<DockPosture>(raw_pos.value()),
        hud_act.value(),
        wifi_act.value(),
        air_blk.value(),
        ts.value(),
        pol.value(),
    };
  }

  [[nodiscard]] constexpr bool operator==(const DockStateSnapshot&) const noexcept = default;
};

inline constexpr auto kDockStateTopic =
    ipc::TypedEventTopic<DockStateSnapshot, 1U, ipc::DeliveryQos::DropOldest,
                         ipc::RetainedStatePolicy::RetainLatestPerTopic>::
        from_name("gbx.power.dock_state");

// Move-only RAII observer tracking USB-powered desk-dock transitions (enabling the BlackBerry
// bedside/desk clock HUD and always-connected Wi-Fi override while plugged into USB power).
// All `async_*` methods suspend non-blockingly on `WaitSet` / `EventLoop` via `ipc::RpcClient`.
class DockStateObserver {
 public:
  static constexpr ipc::MethodOrdinal kMethodReadState = 1U;
  static constexpr ipc::MethodOrdinal kMethodQueryPolicy = 2U;
  static constexpr ipc::MethodOrdinal kMethodUpdatePolicy = 3U;

  DockStateObserver() noexcept = default;
  explicit DockStateObserver(system::DescriptorHandle observer_channel) noexcept
      : rpc_(std::move(observer_channel), kDockStateProtocol) {}

  DockStateObserver(const DockStateObserver&) = delete;
  DockStateObserver& operator=(const DockStateObserver&) = delete;
  DockStateObserver(DockStateObserver&&) noexcept = default;
  DockStateObserver& operator=(DockStateObserver&&) noexcept = default;
  ~DockStateObserver() noexcept = default;

  [[nodiscard]] static foundation::Expected<DockStateObserver> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<DockStateObserver>> async_connect(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto dir = ipc::ServiceDirectory::connect(foundation::Deadline::immediate());
    if (!dir.has_value()) {
      co_return foundation::unexpected(dir.error());
    }
    auto handle_res = co_await dir.value().async_connect_service(
        kDockStateServiceName, ipc::ServiceVersion{1U, 0U}, deadline, executor);
    if (!handle_res.has_value()) {
      co_return foundation::unexpected(handle_res.error());
    }
    co_return DockStateObserver{std::move(handle_res).value()};
  }

  [[nodiscard]] static DockStateObserver adopt(system::DescriptorHandle observer_channel) noexcept {
    return DockStateObserver{std::move(observer_channel)};
  }

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle channel_handle() const noexcept { return rpc_.handle(); }

  [[nodiscard]] foundation::Expected<DockStateSnapshot> read_state(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<DockStateSnapshot>> async_read_state(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    ipc::InlineMessageWriter<16U> req{};
    ipc::InlineMessageReceiveBuffer<96U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    const foundation::Status st =
        co_await rpc_.async_call(kMethodReadState, req, rep, deadline, executor);
    if (!st.is_ok()) {
      co_return foundation::unexpected(st);
    }
    co_return DockStateSnapshot::decode(rep);
  }

  [[nodiscard]] foundation::Expected<DeskDockPolicy> query_policy(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<DeskDockPolicy>> async_query_policy(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    ipc::InlineMessageWriter<16U> req{};
    ipc::InlineMessageReceiveBuffer<64U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    const foundation::Status st =
        co_await rpc_.async_call(kMethodQueryPolicy, req, rep, deadline, executor);
    if (!st.is_ok()) {
      co_return foundation::unexpected(st);
    }
    co_return DeskDockPolicy::decode(rep);
  }

  [[nodiscard]] foundation::Status update_policy(
      const DeskDockPolicy& updated_policy,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_update_policy(
      DeskDockPolicy updated_policy, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    const foundation::Status valid_st = updated_policy.validate();
    if (!valid_st.is_ok()) {
      co_return valid_st;
    }
    ipc::InlineMessageWriter<64U> req{};
    const foundation::Status enc_st = updated_policy.encode(req);
    if (!enc_st.is_ok()) {
      co_return enc_st;
    }
    ipc::InlineMessageReceiveBuffer<32U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    co_return co_await rpc_.async_call(kMethodUpdatePolicy, req, rep, deadline, executor);
  }

  [[nodiscard]] foundation::Expected<foundation::Optional<DockStateSnapshot>>
  poll_state_change() noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<DockStateSnapshot>> async_next_state_change(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    if (!is_connected()) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    for (;;) {
      const auto polled = poll_state_change();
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
        const auto final_drain = poll_state_change();
        if (final_drain.has_value() && final_drain.value().has_value()) {
          co_return final_drain.value().value();
        }
        co_return foundation::unexpected(foundation::Status{foundation::StatusCode::PeerClosed});
      }
    }
  }

 private:
  ipc::RpcClient rpc_{};
};

static_assert(DeskDockPolicy{}.validate().is_ok());

}  // namespace gbx::api::power
