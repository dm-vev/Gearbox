/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMeshRadio
 * File:   ProtocolSwitcher.hpp
 *
 * Layer 2 mesh radio protocol, routing, node directory, and packet API header for protocol switcher.
 * Primary types: ProtocolSwitchRequest, ProtocolSwitchSubscription, ProtocolSwitcher, RpcMethod.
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

#include "gbx/Api/Ipc/EventBusClient.hpp"
#include "gbx/Api/Ipc/EventTopic.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/MeshRadio/MeshProtocol.hpp"
#include "gbx/Api/MeshRadio/ModemPreset.hpp"
#include "gbx/Api/MeshRadio/ProtocolSwitchState.hpp"
#include "gbx/Api/MeshRadio/RadioRegion.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/ScatterBuffer.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::mesh_radio {

inline constexpr std::string_view kMeshRadioServiceName = "environment.mesh_radio";
inline constexpr std::string_view kProtocolSwitchTopicName = "mesh_radio.protocol_switch";

// Fluent request builder for `<200ms` live `MeshCore <-> Meshtastic` switching on the SX1262.
// Supports explicit RF `center_frequency_hz` (e.g. 869.618 MHz MeshCore EU Narrow, 910.525 MHz
// MeshCore US), `frequency_slot_index` / 1-based Meshtastic `channel_num` (e.g. US915 slot 19 =
// `channel_num` 20 = 906.875 MHz), and explicit `tx_power_dbm` validated against regional ERP/EIRP.
class ProtocolSwitchRequest {
 public:
  constexpr ProtocolSwitchRequest() noexcept = default;

  constexpr ProtocolSwitchRequest(MeshProtocolKind protocol, RadioRegionCode region,
                                  ModemPresetKind preset) noexcept
      : target_protocol_(protocol), target_region_(region), target_preset_(preset) {}

  constexpr ProtocolSwitchRequest& set_target_protocol(MeshProtocolKind protocol) noexcept {
    target_protocol_ = protocol;
    return *this;
  }

  constexpr ProtocolSwitchRequest& set_target_region(RadioRegionCode region) noexcept {
    target_region_ = region;
    return *this;
  }

  constexpr ProtocolSwitchRequest& set_modem_preset(ModemPresetKind preset) noexcept {
    target_preset_ = preset;
    has_custom_modulation_ = false;
    return *this;
  }

  constexpr ProtocolSwitchRequest& set_custom_modulation(
      const LoRaModulationParams& modulation) noexcept {
    target_preset_ = ModemPresetKind::CustomModem;
    custom_modulation_ = modulation;
    has_custom_modulation_ = true;
    return *this;
  }

  constexpr ProtocolSwitchRequest& set_center_frequency_hz(std::uint32_t frequency_hz) noexcept {
    center_frequency_hz_ = frequency_hz;
    has_center_frequency_hz_ = true;
    frequency_slot_index_ = 0U;
    has_frequency_slot_index_ = false;
    return *this;
  }

  constexpr ProtocolSwitchRequest& set_frequency_slot_index(std::uint16_t slot_index) noexcept {
    frequency_slot_index_ = slot_index;
    has_frequency_slot_index_ = true;
    center_frequency_hz_ = 0U;
    has_center_frequency_hz_ = false;
    return *this;
  }

  // Meshtastic 1-based `channel_num` helper (`0` = automatic regional default; `1..N` -> 0-based
  // `frequency_slot_index = channel_num - 1`, e.g. US915 `channel_num = 20` -> slot `19` = 906.875 MHz).
  constexpr ProtocolSwitchRequest& set_meshtastic_channel_number(
      std::uint16_t one_based_channel_num) noexcept {
    center_frequency_hz_ = 0U;
    has_center_frequency_hz_ = false;
    if (one_based_channel_num == 0U) {
      frequency_slot_index_ = 0U;
      has_frequency_slot_index_ = false;
    } else {
      frequency_slot_index_ = static_cast<std::uint16_t>(one_based_channel_num - 1U);
      has_frequency_slot_index_ = true;
    }
    return *this;
  }

  constexpr ProtocolSwitchRequest& clear_frequency_override() noexcept {
    center_frequency_hz_ = 0U;
    has_center_frequency_hz_ = false;
    frequency_slot_index_ = 0U;
    has_frequency_slot_index_ = false;
    return *this;
  }

  constexpr ProtocolSwitchRequest& set_tx_power_dbm(std::int8_t power_dbm) noexcept {
    tx_power_dbm_ = power_dbm;
    has_tx_power_dbm_ = true;
    return *this;
  }

  constexpr ProtocolSwitchRequest& clear_tx_power_override() noexcept {
    tx_power_dbm_ = 0;
    has_tx_power_dbm_ = false;
    return *this;
  }

  constexpr ProtocolSwitchRequest& set_tx_drain_budget(foundation::Duration budget) noexcept {
    tx_drain_budget_ = budget;
    return *this;
  }

  constexpr ProtocolSwitchRequest& set_persist_default_profile(bool persist) noexcept {
    persist_default_profile_ = persist;
    return *this;
  }

  [[nodiscard]] constexpr MeshProtocolKind target_protocol() const noexcept {
    return target_protocol_;
  }
  [[nodiscard]] constexpr RadioRegionCode target_region() const noexcept { return target_region_; }
  [[nodiscard]] constexpr ModemPresetKind target_preset() const noexcept { return target_preset_; }
  [[nodiscard]] constexpr bool has_custom_modulation() const noexcept {
    return has_custom_modulation_;
  }
  [[nodiscard]] constexpr bool has_center_frequency_hz() const noexcept {
    return has_center_frequency_hz_;
  }
  [[nodiscard]] constexpr bool has_frequency_slot_index() const noexcept {
    return has_frequency_slot_index_;
  }
  [[nodiscard]] constexpr bool has_tx_power_dbm() const noexcept { return has_tx_power_dbm_; }
  [[nodiscard]] foundation::Optional<LoRaModulationParams> custom_modulation() const noexcept {
    if (!has_custom_modulation_) return foundation::kNullOpt;
    return foundation::Optional<LoRaModulationParams>{custom_modulation_};
  }
  [[nodiscard]] foundation::Optional<std::uint32_t> center_frequency_hz() const noexcept {
    if (!has_center_frequency_hz_) return foundation::kNullOpt;
    return foundation::Optional<std::uint32_t>{center_frequency_hz_};
  }
  [[nodiscard]] foundation::Optional<std::uint16_t> frequency_slot_index() const noexcept {
    if (!has_frequency_slot_index_) return foundation::kNullOpt;
    return foundation::Optional<std::uint16_t>{frequency_slot_index_};
  }
  [[nodiscard]] foundation::Optional<std::int8_t> tx_power_dbm() const noexcept {
    if (!has_tx_power_dbm_) return foundation::kNullOpt;
    return foundation::Optional<std::int8_t>{tx_power_dbm_};
  }
  [[nodiscard]] constexpr foundation::Duration tx_drain_budget() const noexcept {
    return tx_drain_budget_;
  }
  [[nodiscard]] constexpr bool persist_default_profile() const noexcept {
    return persist_default_profile_;
  }

  [[nodiscard]] constexpr LoRaModulationParams effective_modulation() const noexcept {
    return has_custom_modulation_ ? custom_modulation_ : modulation_for_preset(target_preset_);
  }

  [[nodiscard]] constexpr foundation::Status try_resolve_center_frequency_hz(
      std::uint32_t& out_frequency_hz) const noexcept {
    if (target_region_ == RadioRegionCode::Unset) {
      return make_mesh_radio_status(MeshRadioError::RegionUnset);
    }
    const RegulatoryBandDescriptor band = regulatory_band_for(target_region_);
    if (!band.is_configured()) {
      return make_mesh_radio_status(MeshRadioError::RegionUnset);
    }
    const LoRaModulationParams mod = effective_modulation();
    const foundation::Status mod_st = mod.validate();
    if (!mod_st.is_ok()) {
      return mod_st;
    }

    if (has_center_frequency_hz_) {
      if (!band.permits_channel(center_frequency_hz_, mod.bandwidth_hz)) {
        return make_mesh_radio_status(MeshRadioError::FrequencyOutOfBand);
      }
      out_frequency_hz = center_frequency_hz_;
      return foundation::Status::ok();
    }

    if (has_frequency_slot_index_) {
      const std::uint32_t slot_hz =
          band.try_slot_center_frequency_hz(frequency_slot_index_, mod.bandwidth_hz);
      if (slot_hz == 0U) {
        return make_mesh_radio_status(MeshRadioError::FrequencyOutOfBand);
      }
      out_frequency_hz = slot_hz;
      return foundation::Status::ok();
    }

    const std::uint32_t default_hz =
        has_custom_modulation_
            ? band.default_center_frequency_hz
            : default_center_frequency_for_preset(target_region_, target_preset_);
    if (!band.permits_channel(default_hz, mod.bandwidth_hz)) {
      return make_mesh_radio_status(MeshRadioError::FrequencyOutOfBand);
    }
    out_frequency_hz = default_hz;
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Expected<std::uint32_t> resolve_center_frequency_hz() const noexcept {
    std::uint32_t resolved_hz = 0U;
    const foundation::Status st = try_resolve_center_frequency_hz(resolved_hz);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return resolved_hz;
  }

  [[nodiscard]] constexpr foundation::Status try_resolve_tx_power_dbm(
      std::int8_t& out_power_dbm) const noexcept {
    if (target_region_ == RadioRegionCode::Unset) {
      return make_mesh_radio_status(MeshRadioError::RegionUnset);
    }
    const RegulatoryBandDescriptor band = regulatory_band_for(target_region_);
    if (!band.is_configured()) {
      return make_mesh_radio_status(MeshRadioError::RegionUnset);
    }
    if (!has_tx_power_dbm_) {
      out_power_dbm = band.clamp_sx1262_tx_power_dbm(band.max_regulatory_eirp_dbm);
      return foundation::Status::ok();
    }
    if (tx_power_dbm_ < kSx1262MinTxPowerDbm) {
      return foundation::Status{foundation::StatusCode::OutOfRange};
    }
    if (tx_power_dbm_ > band.max_regulatory_eirp_dbm) {
      return make_mesh_radio_status(MeshRadioError::TxPowerExceedsRegulatoryLimit);
    }
    out_power_dbm = band.clamp_sx1262_tx_power_dbm(tx_power_dbm_);
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Expected<std::int8_t> resolve_tx_power_dbm() const noexcept {
    std::int8_t resolved_dbm = 0;
    const foundation::Status st = try_resolve_tx_power_dbm(resolved_dbm);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return resolved_dbm;
  }

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    if (target_region_ == RadioRegionCode::Unset) {
      return make_mesh_radio_status(MeshRadioError::RegionUnset);
    }
    if (tx_drain_budget_.nanoseconds() < 0 ||
        tx_drain_budget_.milliseconds() > ProtocolSwitchTimingReport::kMaxRealtimeBudgetMs) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (has_center_frequency_hz_ && has_frequency_slot_index_) {
      return foundation::StatusCode::InvalidArgument;
    }
    std::uint32_t freq_hz = 0U;
    const foundation::Status freq_st = try_resolve_center_frequency_hz(freq_hz);
    if (!freq_st.is_ok()) {
      return freq_st;
    }
    std::int8_t pwr_dbm = 0;
    const foundation::Status pwr_st = try_resolve_tx_power_dbm(pwr_dbm);
    if (!pwr_st.is_ok()) {
      return pwr_st;
    }
    return foundation::Status::ok();
  }

 private:
  MeshProtocolKind target_protocol_{MeshProtocolKind::MeshCore};
  RadioRegionCode target_region_{RadioRegionCode::Eu868};
  ModemPresetKind target_preset_{ModemPresetKind::MeshCoreStandard};
  LoRaModulationParams custom_modulation_{};
  std::uint32_t center_frequency_hz_{0U};
  std::uint16_t frequency_slot_index_{0U};
  std::int8_t tx_power_dbm_{0};
  bool has_custom_modulation_{false};
  bool has_center_frequency_hz_{false};
  bool has_frequency_slot_index_{false};
  bool has_tx_power_dbm_{false};
  foundation::Duration tx_drain_budget_{foundation::Duration::from_milliseconds(60)};
  bool persist_default_profile_{true};
};

// Move-only RAII EventBus subscription decoding typed `ProtocolSwitchEvent` updates.
class ProtocolSwitchSubscription {
 public:
  ProtocolSwitchSubscription() noexcept = default;
  explicit ProtocolSwitchSubscription(ipc::TopicSubscription inner_sub) noexcept
      : subscription_(std::move(inner_sub)) {}

  ProtocolSwitchSubscription(const ProtocolSwitchSubscription&) = delete;
  ProtocolSwitchSubscription& operator=(const ProtocolSwitchSubscription&) = delete;
  ProtocolSwitchSubscription(ProtocolSwitchSubscription&&) noexcept = default;
  ProtocolSwitchSubscription& operator=(ProtocolSwitchSubscription&&) noexcept = default;
  ~ProtocolSwitchSubscription() noexcept = default;

  [[nodiscard]] bool is_active() const noexcept { return subscription_.is_active(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_active(); }
  void unsubscribe() noexcept { subscription_.unsubscribe(); }

  [[nodiscard]] foundation::Expected<ProtocolSwitchEvent> try_next_event() noexcept {
    auto raw = subscription_.try_next_event();
    if (!raw.has_value()) {
      return foundation::unexpected(raw.error());
    }
    return raw.value().decode_struct<ProtocolSwitchEvent>();
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<ProtocolSwitchEvent>> async_next_event(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto raw = co_await subscription_.async_next_event(executor, deadline);
    if (!raw.has_value()) {
      co_return foundation::unexpected(raw.error());
    }
    co_return raw.value().decode_struct<ProtocolSwitchEvent>();
  }

 private:
  ipc::TopicSubscription subscription_{};
};

// Client controlling instant on-the-fly `MeshCore <-> Meshtastic` hot-switching on the single
// Semtech SX1262 transceiver without reflashing or dropping paused-protocol SD queues.
class ProtocolSwitcher {
 public:
  enum class RpcMethod : ipc::MethodOrdinal {
    RadioStateSummary = 1U,
    CurrentSwitchPhase = 2U,
    SwitchProtocol = 3U,
  };

  ProtocolSwitcher() noexcept = default;
  explicit ProtocolSwitcher(ipc::RpcClient rpc_client) noexcept : rpc_(std::move(rpc_client)) {}

  ProtocolSwitcher(const ProtocolSwitcher&) = delete;
  ProtocolSwitcher& operator=(const ProtocolSwitcher&) = delete;
  ProtocolSwitcher(ProtocolSwitcher&&) noexcept = default;
  ProtocolSwitcher& operator=(ProtocolSwitcher&&) noexcept = default;
  ~ProtocolSwitcher() noexcept = default;

  [[nodiscard]] static foundation::Expected<ProtocolSwitcher> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static ProtocolSwitcher adopt(ipc::RpcClient rpc_client) noexcept {
    return ProtocolSwitcher{std::move(rpc_client)};
  }

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }

  [[nodiscard]] foundation::Expected<RadioStateSummary> radio_state_summary(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<RadioStateSummary>> async_radio_state_summary(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    RadioStateSummary summary{};
    const foundation::ScatterBuffer rep_seg{reinterpret_cast<std::uint8_t*>(&summary),
                                            sizeof(summary)};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::RadioStateSummary), {}, {},
        std::span<const foundation::ScatterBuffer>{&rep_seg, 1U}, {}, deadline, executor);
    if (!outcome.has_value()) {
      co_return foundation::unexpected(outcome.error());
    }
    if (outcome.value().reply_bytes_received != sizeof(summary)) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    co_return summary;
  }

  [[nodiscard]] foundation::Expected<ProtocolSwitchPhase> current_switch_phase(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<ProtocolSwitchTimingReport> switch_protocol(
      MeshProtocolKind target_protocol, RadioRegionCode region, ModemPresetKind preset,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    ProtocolSwitchRequest req{target_protocol, region, preset};
    return switch_protocol_with_request(req, deadline);
  }

  [[nodiscard]] foundation::Expected<ProtocolSwitchTimingReport> switch_protocol_with_request(
      const ProtocolSwitchRequest& request,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Non-blocking WaitSet-driven coroutine RPC hot-switch (never stalling the cooperative EventLoop).
  [[nodiscard]] coroutines::Task<foundation::Expected<ProtocolSwitchTimingReport>>
  async_switch_protocol(
      MeshProtocolKind target_protocol, RadioRegionCode region, ModemPresetKind preset,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    ProtocolSwitchRequest req{target_protocol, region, preset};
    co_return co_await async_switch_protocol_with_request(req, executor, deadline);
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<ProtocolSwitchTimingReport>>
  async_switch_protocol_with_request(
      ProtocolSwitchRequest request,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    const foundation::Status valid_st = request.validate();
    if (!valid_st.is_ok()) {
      co_return foundation::unexpected(valid_st);
    }
    const auto freq_res = request.resolve_center_frequency_hz();
    if (!freq_res.has_value()) {
      co_return foundation::unexpected(freq_res.error());
    }
    const auto power_res = request.resolve_tx_power_dbm();
    if (!power_res.has_value()) {
      co_return foundation::unexpected(power_res.error());
    }

    const LoRaModulationParams mod = request.effective_modulation();
    std::array<std::uint8_t, 32U> req_wire{};
    req_wire[0U] = static_cast<std::uint8_t>(request.target_protocol());
    req_wire[1U] = static_cast<std::uint8_t>(request.target_region());
    req_wire[2U] = static_cast<std::uint8_t>(request.target_preset());
    std::uint8_t flags = request.persist_default_profile() ? 0x01U : 0x00U;
    if (request.custom_modulation().has_value()) flags |= 0x02U;
    if (request.center_frequency_hz().has_value()) flags |= 0x04U;
    if (request.frequency_slot_index().has_value()) flags |= 0x08U;
    if (request.tx_power_dbm().has_value()) flags |= 0x10U;
    req_wire[3U] = flags;
    foundation::write_little_endian_u32(req_wire.data() + 4U, freq_res.value());
    foundation::write_little_endian_u16(req_wire.data() + 8U,
                                        request.frequency_slot_index().value_or(0U));
    req_wire[10U] = static_cast<std::uint8_t>(power_res.value());
    req_wire[11U] = mod.spreading_factor;
    foundation::write_little_endian_u32(req_wire.data() + 12U, mod.bandwidth_hz);
    req_wire[16U] = static_cast<std::uint8_t>(mod.coding_rate);
    req_wire[17U] = static_cast<std::uint8_t>((mod.crc_enabled ? 0x01U : 0x00U) |
                                              (mod.implicit_header ? 0x02U : 0x00U) |
                                              (mod.force_low_data_rate_optimize ? 0x04U : 0x00U));
    foundation::write_little_endian_u16(req_wire.data() + 18U, mod.preamble_symbols);
    foundation::write_little_endian_u16(req_wire.data() + 20U, mod.sync_word);
    foundation::write_little_endian_u64(
        req_wire.data() + 24U,
        static_cast<std::uint64_t>(request.tx_drain_budget().nanoseconds()));

    std::array<std::uint8_t, 32U> rep_wire{};
    const foundation::ConstScatterBuffer send_seg{req_wire.data(), req_wire.size()};
    const foundation::ScatterBuffer reply_seg{rep_wire.data(), rep_wire.size()};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::SwitchProtocol),
        std::span<const foundation::ConstScatterBuffer>{&send_seg, 1U}, {},
        std::span<const foundation::ScatterBuffer>{&reply_seg, 1U}, {}, deadline, executor);
    if (!outcome.has_value()) {
      co_return foundation::unexpected(outcome.error());
    }
    if (outcome.value().reply_bytes_received < rep_wire.size()) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }

    ProtocolSwitchTimingReport report{};
    report.switch_sequence = foundation::read_little_endian_u32(rep_wire.data() + 0U);
    report.previous_protocol = static_cast<MeshProtocolKind>(rep_wire[4U]);
    report.active_protocol = static_cast<MeshProtocolKind>(rep_wire[5U]);
    report.target_region = static_cast<RadioRegionCode>(rep_wire[6U]);
    report.target_preset = static_cast<ModemPresetKind>(rep_wire[7U]);
    report.flush_tx_duration_us = foundation::read_little_endian_u32(rep_wire.data() + 8U);
    report.persist_context_duration_us = foundation::read_little_endian_u32(rep_wire.data() + 12U);
    report.reconfigure_modem_duration_us =
        foundation::read_little_endian_u32(rep_wire.data() + 16U);
    report.restore_session_duration_us = foundation::read_little_endian_u32(rep_wire.data() + 20U);
    report.switch_duration_ms = foundation::read_little_endian_u32(rep_wire.data() + 24U);
    report.deferred_tx_packets_parked = foundation::read_little_endian_u16(rep_wire.data() + 28U);
    co_return report;
  }

  [[nodiscard]] foundation::Expected<ProtocolSwitchSubscription> subscribe_switch_events(
      ipc::EventBusClient& event_bus,
      ipc::SubscribeOptions options = {}) const noexcept;

 private:
  ipc::RpcClient rpc_{};
};

static_assert([]() constexpr {
  // Real MeshCore EU/UK Narrow 869.618 MHz:
  ProtocolSwitchRequest mc_eu{MeshProtocolKind::MeshCore, RadioRegionCode::Eu868,
                              ModemPresetKind::MeshCoreEuNarrow};
  mc_eu.set_center_frequency_hz(869'618'000U).set_tx_power_dbm(22);

  // Real MeshCore US/CA Narrow 910.525 MHz:
  ProtocolSwitchRequest mc_us{MeshProtocolKind::MeshCore, RadioRegionCode::Us915,
                              ModemPresetKind::MeshCoreUsNarrow};
  mc_us.set_center_frequency_hz(910'525'000U).set_tx_power_dbm(22);

  // Meshtastic US915 channel_num 20 (0-based slot 19 = 906.875 MHz):
  ProtocolSwitchRequest mt_us{MeshProtocolKind::Meshtastic, RadioRegionCode::Us915,
                              ModemPresetKind::LongFast};
  mt_us.set_meshtastic_channel_number(20U);

  // EU868 1% SRD sub-band rejects +20 dBm (> +14 dBm regulatory ERP limit):
  ProtocolSwitchRequest srd_illegal{MeshProtocolKind::MeshCore, RadioRegionCode::Eu868Srd1Percent,
                                    ModemPresetKind::MeshCoreEuNarrow};
  srd_illegal.set_tx_power_dbm(20);

  std::uint32_t mc_eu_hz = 0U;
  std::uint32_t mc_us_hz = 0U;
  std::uint32_t mt_us_hz = 0U;
  return mc_eu.validate().is_ok() && mc_eu.try_resolve_center_frequency_hz(mc_eu_hz).is_ok() &&
         mc_eu_hz == 869'618'000U && mc_us.validate().is_ok() &&
         mc_us.try_resolve_center_frequency_hz(mc_us_hz).is_ok() && mc_us_hz == 910'525'000U &&
         mt_us.validate().is_ok() && mt_us.try_resolve_center_frequency_hz(mt_us_hz).is_ok() &&
         mt_us_hz == 906'875'000U && !srd_illegal.validate().is_ok();
}());

}  // namespace gbx::api::mesh_radio
