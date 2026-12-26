/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiPower
 * File:   ChargerMonitor.hpp
 *
 * Layer 2 battery, charger, communication profile, and wake-lock API header for charger monitor.
 * Primary types: ChargePhase, ChargerFaultCode, UsbPowerPortKind, ChargerStatus.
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

inline constexpr std::string_view kChargerMonitorServiceName = "gbx.power.charger";
inline constexpr ipc::ProtocolId kChargerMonitorProtocol =
    ipc::protocol_id_from_name(kChargerMonitorServiceName);

// Single-cell LiPo CC/CV charger state machine phases.
enum class ChargePhase : std::uint8_t {
  NotCharging = 0U,      // VBUS absent or charging explicitly inhibited
  Precharge = 1U,        // Trickle recovery current while cell voltage < 3.0 V
  FastCurrent = 2U,      // Constant-Current (CC) bulk charge phase
  ConstantVoltage = 3U,  // Constant-Voltage (CV) 4.20 V taper phase
  Complete = 4U,         // Charge termination current reached
  Fault = 5U,            // Safety timer, thermal JEITA cutoff, or VBUS overvoltage fault
};

enum class ChargerFaultCode : std::uint8_t {
  None = 0U,
  InputOvervoltage = 1U,
  InputUndervoltage = 2U,
  ThermalCutoff = 3U,
  SafetyTimerExpired = 4U,
  BatteryMissingOrShort = 5U,
};

enum class UsbPowerPortKind : std::uint8_t {
  Disconnected = 0U,
  StandardHost500Ma = 1U,
  ChargingHost1500Ma = 2U,
  DedicatedWallAdapter = 3U,
  UsbTypeC1500Ma = 4U,
  UsbTypeC3000Ma = 5U,
};

[[nodiscard]] constexpr std::string_view charge_phase_name(ChargePhase phase) noexcept {
  switch (phase) {
    case ChargePhase::NotCharging:
      return "NotCharging";
    case ChargePhase::Precharge:
      return "Precharge";
    case ChargePhase::FastCurrent:
      return "FastCurrent";
    case ChargePhase::ConstantVoltage:
      return "ConstantVoltage";
    case ChargePhase::Complete:
      return "Complete";
    case ChargePhase::Fault:
      return "Fault";
  }
  return "Unknown";
}

// Live USB-C VBUS rail and LiPo charge controller telemetry snapshot.
struct ChargerStatus {
  static constexpr std::uint16_t kMinSafeChargeLimitMa = 100U;   // 0.05C gentle trickle
  static constexpr std::uint16_t kDefaultChargeLimitMa = 1000U;  // 0.50C standard 2000 mAh charge
  static constexpr std::uint16_t kMaxSafeChargeLimitMa = 1500U;  // 0.75C T-Deck thermal ceiling

  bool vbus_present{false};
  bool charging_inhibited{false};
  std::uint16_t vbus_voltage_mv{0U};
  std::uint16_t input_current_limit_ma{500U};
  std::uint16_t charge_current_limit_ma{kDefaultChargeLimitMa};
  ChargePhase phase{ChargePhase::NotCharging};
  ChargerFaultCode fault{ChargerFaultCode::None};
  UsbPowerPortKind port_kind{UsbPowerPortKind::Disconnected};
  foundation::Duration connected_duration{foundation::Duration::zero()};
  foundation::MonotonicTime sampled_at{};

  [[nodiscard]] constexpr bool is_actively_charging() const noexcept {
    return phase == ChargePhase::Precharge || phase == ChargePhase::FastCurrent ||
           phase == ChargePhase::ConstantVoltage;
  }

  [[nodiscard]] constexpr bool has_fault() const noexcept {
    return phase == ChargePhase::Fault || fault != ChargerFaultCode::None;
  }

  [[nodiscard]] constexpr bool is_external_power_good() const noexcept {
    return vbus_present && vbus_voltage_mv >= 4350U && vbus_voltage_mv <= 5600U && !has_fault();
  }

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    (void)writer.write_bool(vbus_present);
    (void)writer.write_bool(charging_inhibited);
    (void)writer.write_u16(vbus_voltage_mv);
    (void)writer.write_u16(input_current_limit_ma);
    (void)writer.write_u16(charge_current_limit_ma);
    (void)writer.write_u8(static_cast<std::uint8_t>(phase));
    (void)writer.write_u8(static_cast<std::uint8_t>(fault));
    (void)writer.write_u8(static_cast<std::uint8_t>(port_kind));
    (void)writer.write_duration(connected_duration);
    return writer.write_monotonic_time(sampled_at);
  }

  [[nodiscard]] static foundation::Expected<ChargerStatus> decode(
      ipc::MessageReader& reader) noexcept {
    const auto vbus = reader.read_bool();
    const auto inh = reader.read_bool();
    const auto v_mv = reader.read_u16();
    const auto in_lim = reader.read_u16();
    const auto chg_lim = reader.read_u16();
    const auto raw_ph = reader.read_u8();
    const auto raw_flt = reader.read_u8();
    const auto raw_prt = reader.read_u8();
    const auto dur = reader.read_duration();
    const auto ts = reader.read_monotonic_time();
    if (!vbus.has_value() || !inh.has_value() || !v_mv.has_value() || !in_lim.has_value() ||
        !chg_lim.has_value() || !raw_ph.has_value() || !raw_flt.has_value() ||
        !raw_prt.has_value() || !dur.has_value() || !ts.has_value() ||
        raw_ph.value() > static_cast<std::uint8_t>(ChargePhase::Fault) ||
        raw_flt.value() > static_cast<std::uint8_t>(ChargerFaultCode::BatteryMissingOrShort) ||
        raw_prt.value() > static_cast<std::uint8_t>(UsbPowerPortKind::UsbTypeC3000Ma)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }

    ChargerStatus out{};
    out.vbus_present = vbus.value();
    out.charging_inhibited = inh.value();
    out.vbus_voltage_mv = v_mv.value();
    out.input_current_limit_ma = in_lim.value();
    out.charge_current_limit_ma = chg_lim.value();
    out.phase = static_cast<ChargePhase>(raw_ph.value());
    out.fault = static_cast<ChargerFaultCode>(raw_flt.value());
    out.port_kind = static_cast<UsbPowerPortKind>(raw_prt.value());
    out.connected_duration = dur.value();
    out.sampled_at = ts.value();
    return out;
  }

  [[nodiscard]] constexpr bool operator==(const ChargerStatus&) const noexcept = default;
};

inline constexpr auto kChargerStatusTopic =
    ipc::TypedEventTopic<ChargerStatus, 1U, ipc::DeliveryQos::DropOldest,
                         ipc::RetainedStatePolicy::RetainLatestPerTopic>::
        from_name("gbx.power.charger_status");

// Move-only RAII USB-C VBUS & LiPo charger monitor and charge-current limit controller.
// All `async_*` methods suspend non-blockingly on `WaitSet` / `EventLoop` via `ipc::RpcClient`.
class ChargerMonitor {
 public:
  static constexpr ipc::MethodOrdinal kMethodReadStatus = 1U;
  static constexpr ipc::MethodOrdinal kMethodSetChargeCurrentLimitMa = 2U;
  static constexpr ipc::MethodOrdinal kMethodSetChargingInhibited = 3U;

  ChargerMonitor() noexcept = default;
  explicit ChargerMonitor(system::DescriptorHandle monitor_channel) noexcept
      : rpc_(std::move(monitor_channel), kChargerMonitorProtocol) {}

  ChargerMonitor(const ChargerMonitor&) = delete;
  ChargerMonitor& operator=(const ChargerMonitor&) = delete;
  ChargerMonitor(ChargerMonitor&&) noexcept = default;
  ChargerMonitor& operator=(ChargerMonitor&&) noexcept = default;
  ~ChargerMonitor() noexcept = default;

  [[nodiscard]] static foundation::Expected<ChargerMonitor> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<ChargerMonitor>> async_connect(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto dir = ipc::ServiceDirectory::connect(foundation::Deadline::immediate());
    if (!dir.has_value()) {
      co_return foundation::unexpected(dir.error());
    }
    auto handle_res = co_await dir.value().async_connect_service(
        kChargerMonitorServiceName, ipc::ServiceVersion{1U, 0U}, deadline, executor);
    if (!handle_res.has_value()) {
      co_return foundation::unexpected(handle_res.error());
    }
    co_return ChargerMonitor{std::move(handle_res).value()};
  }

  [[nodiscard]] static ChargerMonitor adopt(system::DescriptorHandle monitor_channel) noexcept {
    return ChargerMonitor{std::move(monitor_channel)};
  }

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle channel_handle() const noexcept { return rpc_.handle(); }

  [[nodiscard]] foundation::Expected<ChargerStatus> read_status(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<ChargerStatus>> async_read_status(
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
    co_return ChargerStatus::decode(rep);
  }

  [[nodiscard]] foundation::Expected<foundation::Optional<ChargerStatus>>
  poll_charger_update() noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<ChargerStatus>> async_next_charger_update(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    if (!is_connected()) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    for (;;) {
      const auto polled = poll_charger_update();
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
        const auto final_drain = poll_charger_update();
        if (final_drain.has_value() && final_drain.value().has_value()) {
          co_return final_drain.value().value();
        }
        co_return foundation::unexpected(foundation::Status{foundation::StatusCode::PeerClosed});
      }
    }
  }

  // Sets maximum fast-charge current within `[100, 1500]` mA (requires `ProfileControl` capability).
  [[nodiscard]] foundation::Status set_charge_current_limit_ma(std::uint16_t limit_ma) noexcept {
    if (limit_ma < ChargerStatus::kMinSafeChargeLimitMa ||
        limit_ma > ChargerStatus::kMaxSafeChargeLimitMa) {
      return foundation::StatusCode::OutOfRange;
    }
    return apply_charge_current_limit_raw(limit_ma);
  }

  [[nodiscard]] coroutines::Task<foundation::Status> async_set_charge_current_limit_ma(
      std::uint16_t limit_ma, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    if (limit_ma < ChargerStatus::kMinSafeChargeLimitMa ||
        limit_ma > ChargerStatus::kMaxSafeChargeLimitMa) {
      co_return foundation::Status{foundation::StatusCode::OutOfRange};
    }
    ipc::InlineMessageWriter<16U> req{};
    (void)req.write_u16(limit_ma);
    ipc::InlineMessageReceiveBuffer<32U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    co_return co_await rpc_.async_call(
        kMethodSetChargeCurrentLimitMa, req, rep, deadline, executor);
  }

  // Inhibits or resumes battery charging while VBUS powers the system rails (desk-dock longevity).
  [[nodiscard]] foundation::Status set_charging_inhibited(bool inhibit_charging) noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_set_charging_inhibited(
      bool inhibit_charging, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    ipc::InlineMessageWriter<16U> req{};
    (void)req.write_bool(inhibit_charging);
    ipc::InlineMessageReceiveBuffer<32U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    co_return co_await rpc_.async_call(kMethodSetChargingInhibited, req, rep, deadline, executor);
  }

 private:
  [[nodiscard]] foundation::Status apply_charge_current_limit_raw(std::uint16_t limit_ma) noexcept;

  ipc::RpcClient rpc_{};
};

}  // namespace gbx::api::power
