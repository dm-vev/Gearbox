/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   MeshRadioService.hpp
 *
 * World1 mesh radio daemon coordinating Meshtastic/MeshCore protocol stacks,
 * node discovery, packet routing, ACKs, and radio power-profile policies.
 *
 * Invariants:
 *   - Uses Layer 2 Api/ and Libraries/{Foundation,Coroutines} only.
 *   - Fixed packet/node tables; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Ipc/EventBusClient.hpp"
#include "gbx/Api/Ipc/RpcServer.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/MeshRadio/DeliveryReceipt.hpp"
#include "gbx/Api/MeshRadio/MeshChannelConfig.hpp"
#include "gbx/Api/MeshRadio/MeshCoreClient.hpp"
#include "gbx/Api/MeshRadio/MeshMessagingClient.hpp"
#include "gbx/Api/MeshRadio/MeshProtocol.hpp"
#include "gbx/Api/MeshRadio/MeshtasticClient.hpp"
#include "gbx/Api/MeshRadio/ModemPreset.hpp"
#include "gbx/Api/MeshRadio/NodeDirectory.hpp"
#include "gbx/Api/MeshRadio/NodeIdentity.hpp"
#include "gbx/Api/MeshRadio/NodeRecord.hpp"
#include "gbx/Api/MeshRadio/PacketEnvelope.hpp"
#include "gbx/Api/MeshRadio/ProtocolSwitchState.hpp"
#include "gbx/Api/MeshRadio/ProtocolSwitcher.hpp"
#include "gbx/Api/MeshRadio/RadioRegion.hpp"
#include "gbx/Api/Power/CommunicationProfile.hpp"
#include "gbx/Api/Power/ProfileRuleSet.hpp"
#include "gbx/Api/Storage/AtomicFileCommitter.hpp"
#include "gbx/Api/Storage/Directory.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/EventLoop.hpp"
#include "gbx/Api/System/Thread.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Hash.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::environment::mesh_radio_service {

// Deterministic CSMA/CA Channel Activity Detection (CAD) priority queue entry.
struct CadQueuedFrame {
  api::mesh_radio::MeshProtocolKind protocol{api::mesh_radio::MeshProtocolKind::MeshCore};
  api::mesh_radio::PacketEnvelope envelope{};
  std::uint32_t estimated_airtime_ms{40U};
  std::uint8_t cad_backoff_attempts{0U};
  bool emergency_priority{false};
  foundation::MonotonicTime ready_to_transmit_at{};
};

struct MeshDaemonTelemetry {
  api::mesh_radio::MeshProtocolKind active_protocol{api::mesh_radio::MeshProtocolKind::MeshCore};
  api::mesh_radio::RadioRegionCode active_region{api::mesh_radio::RadioRegionCode::Eu868};
  api::mesh_radio::ModemPresetKind active_preset{
      api::mesh_radio::ModemPresetKind::MeshCoreStandard};
  api::mesh_radio::ProtocolSwitchPhase switch_phase{
      api::mesh_radio::ProtocolSwitchPhase::IdleActive};
  std::uint32_t last_switch_duration_ms{0U};
  std::uint32_t rolling_hour_tx_airtime_ms{0U};
  std::uint32_t remaining_hour_tx_budget_ms{0U};
  std::uint16_t queued_active_tx_frames{0U};
  std::uint16_t parked_inactive_protocol_outbox{0U};
  std::uint32_t sd_spilled_parked_outbox{0U};
  std::uint16_t cached_nodes_count{0U};
  std::uint64_t rx_packets_accepted{0ULL};
  std::uint64_t duplicate_packets_dropped{0ULL};
  bool airplane_silenced{false};
};

// Core-0-pinned (`CpuCoreAffinity::RealtimeCore0`, `ThreadPriority::DaemonHigh`) World1 LoRa Mesh
// daemon driving dual-stack **MeshCore + Meshtastic** on the Semtech SX1262 transceiver:
//   - Executes `<200ms` live `MeshCore <-> Meshtastic` hot-switches via `ProtocolSwitchStateMachine`
//     without dropping messages queued for the inactive protocol
//   - Maintains a priority-ordered CSMA/CA CAD transmit queue with binary backoff on busy medium
//   - Preserves continuous 60-minute EU868 / RU868 / regional duty-cycle accounting across protocol
//     switches via `api::mesh_radio::AirtimeBudgetTracker`
//   - Deduplicates flooded Meshtastic packets via `PacketDeduplicationWindow<128>`
//   - Maintains bounded in-RAM + `/sd/sys/mesh/` persistent `NodeRecord` directory and offline chat store
class MeshRadioService {
 public:
  static constexpr std::size_t kMaxCadQueueDepth = 32U;
  static constexpr std::size_t kMaxParkedOutboxMessages = 32U;
  static constexpr std::size_t kMaxCachedNodes = 128U;
  static constexpr std::uint8_t kMaxCadBackoffRetries = 6U;
  static constexpr std::string_view kServiceName = api::mesh_radio::kMeshRadioServiceName;
  static constexpr std::string_view kDefaultSdSpillOutboxDir = "/sd/sys/mesh/parked_tx";

  explicit MeshRadioService(
      api::mesh_radio::MeshProtocolKind initial_protocol =
          api::mesh_radio::MeshProtocolKind::MeshCore,
      api::mesh_radio::RadioRegionCode initial_region =
          api::mesh_radio::RadioRegionCode::Eu868,
      api::mesh_radio::ModemPresetKind initial_preset =
          api::mesh_radio::ModemPresetKind::MeshCoreStandard) noexcept
      : event_loop_(frame_pool_),
        switch_sm_(initial_protocol, initial_region, initial_preset),
        airtime_tracker_(initial_region, true),
        active_modulation_(api::mesh_radio::modulation_for_preset(initial_preset)),
        active_center_frequency_hz_(
            api::mesh_radio::default_center_frequency_for_preset(initial_region, initial_preset)),
        active_tx_power_dbm_(
            api::mesh_radio::regulatory_band_for(initial_region)
                .clamp_sx1262_tx_power_dbm(
                    api::mesh_radio::regulatory_band_for(initial_region).max_regulatory_eirp_dbm)) {
  }

  MeshRadioService(const MeshRadioService&) = delete;
  MeshRadioService& operator=(const MeshRadioService&) = delete;
  ~MeshRadioService() noexcept = default;

  [[nodiscard]] api::system::EventLoop& event_loop() noexcept { return event_loop_; }
  [[nodiscard]] const api::mesh_radio::LoRaModulationParams& active_modulation() const noexcept {
    return active_modulation_;
  }
  [[nodiscard]] std::uint32_t active_center_frequency_hz() const noexcept {
    return active_center_frequency_hz_;
  }
  [[nodiscard]] std::int8_t active_tx_power_dbm() const noexcept { return active_tx_power_dbm_; }
  [[nodiscard]] std::uint32_t sd_spilled_parked_count() const noexcept {
    return sd_spilled_parked_count_;
  }

  void set_sd_spill_outbox_directory(std::string_view spill_dir_path) noexcept {
    (void)sd_spill_dir_override_.assign(spill_dir_path);
  }

  // Canonical Core-0 realtime thread configuration required by `PRODUCT_VISION.md` & `ARCHITECTURE.md`.
  [[nodiscard]] static api::system::ThreadSpawnConfig realtime_core0_thread_config() noexcept {
    api::system::ThreadSpawnConfig cfg{};
    cfg.set_name("env.mesh_radio")
        .set_stack_size(24U * 1024U)
        .set_priority(api::system::ThreadPriority::DaemonHigh)
        .set_affinity(api::system::CpuCoreAffinity::RealtimeCore0)
        .set_discipline(api::system::SchedulingDiscipline::RealtimeFifo);
    return cfg;
  }

  // Enforces Nokia `CommunicationProfile` (`Airplane` powers SX1262 completely down; `Eco` enables
  // hardware CAD duty-cycled RX).
  void apply_profile_lora_policy(api::power::LoraReceivePolicy policy) noexcept {
    airplane_mode_ = (policy == api::power::LoraReceivePolicy::PoweredOff);
    if (policy == api::power::LoraReceivePolicy::Continuous) {
      rx_config_.strategy = api::mesh_radio::BackgroundRxStrategy::ContinuousRxLowLatency;
    } else if (policy == api::power::LoraReceivePolicy::DutyCycled) {
      rx_config_.strategy = api::mesh_radio::BackgroundRxStrategy::HardwareCadDutyCycle;
    }
  }

  // Executes the deterministic `<200ms` protocol hot-switch pipeline using real monotonic clock
  // timestamps and `request.effective_modulation()` / resolved center frequency & TX power:
  //   1. Parks in-flight TX frames belonging to the outgoing protocol (spilling to SD or returning
  //      `StatusCode::QueueFull` backpressure rather than ever dropping packets)
  //   2. Flushes protocol context & node session cursor
  //   3. Reconfigures SX1262 modulation / sync word / frequency (updating regional duty tracker)
  //   4. Promotes parked outbox frames belonging to the newly active protocol into the CAD queue
  [[nodiscard]] foundation::Expected<api::mesh_radio::ProtocolSwitchTimingReport>
  execute_hot_switch(const api::mesh_radio::ProtocolSwitchRequest& request,
                     foundation::MonotonicTime start_time) noexcept {
    const foundation::Status valid_st = request.validate();
    if (!valid_st.is_ok()) {
      return foundation::unexpected(valid_st);
    }
    const auto resolved_freq = request.resolve_center_frequency_hz();
    if (!resolved_freq.has_value()) {
      return foundation::unexpected(resolved_freq.error());
    }
    const auto resolved_power = request.resolve_tx_power_dbm();
    if (!resolved_power.has_value()) {
      return foundation::unexpected(resolved_power.error());
    }
    const api::mesh_radio::LoRaModulationParams next_modulation = request.effective_modulation();
    const foundation::Status mod_valid = next_modulation.validate();
    if (!mod_valid.is_ok()) {
      return foundation::unexpected(mod_valid);
    }

    const foundation::MonotonicTime t0 =
        (start_time.nanoseconds() > 0ULL) ? start_time : api::system::SystemClock::now_monotonic();
    const foundation::Status begin_st =
        switch_sm_.begin_switch(request.target_protocol(), request.target_region(),
                                request.target_preset(), t0, airplane_mode_);
    if (!begin_st.is_ok()) {
      return foundation::unexpected(begin_st);
    }

    const auto parked_res =
        park_active_tx_queue_for_inactive_protocol(request.target_protocol());
    const foundation::MonotonicTime t1 = sample_monotonic_at_least(t0);
    if (!parked_res.has_value()) {
      switch_sm_.fail_switch(parked_res.error(), t1);
      switch_sm_.settle_to_idle();
      return foundation::unexpected(parked_res.error());
    }

    if (const foundation::Status st =
            switch_sm_.advance_to_persisting_context(t1, parked_res.value());
        !st.is_ok()) {
      switch_sm_.fail_switch(st, t1);
      switch_sm_.settle_to_idle();
      return foundation::unexpected(st);
    }

    const foundation::MonotonicTime t2 = sample_monotonic_at_least(t1);
    if (const foundation::Status st = switch_sm_.advance_to_reconfiguring_modem(t2); !st.is_ok()) {
      switch_sm_.fail_switch(st, t2);
      switch_sm_.settle_to_idle();
      return foundation::unexpected(st);
    }

    active_modulation_ = next_modulation;
    active_center_frequency_hz_ = resolved_freq.value();
    active_tx_power_dbm_ = resolved_power.value();
    if (request.target_region() != airtime_tracker_.band().region) {
      airtime_tracker_.reconfigure_region(request.target_region(), true);
    }

    const foundation::MonotonicTime t3 = sample_monotonic_at_least(t2);
    if (const foundation::Status st = switch_sm_.advance_to_restoring_session(t3); !st.is_ok()) {
      switch_sm_.fail_switch(st, t3);
      switch_sm_.settle_to_idle();
      return foundation::unexpected(st);
    }

    promote_parked_messages_for_protocol(request.target_protocol(), t3);
    const foundation::MonotonicTime t4 = sample_monotonic_at_least(t3);
    auto report_res = switch_sm_.complete_switch(t4);
    switch_sm_.settle_to_idle();
    return report_res;
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<api::mesh_radio::ProtocolSwitchTimingReport>>
  async_execute_hot_switch(api::mesh_radio::ProtocolSwitchRequest request,
                           foundation::MonotonicTime start_time) noexcept {
    co_await event_loop_.schedule();
    co_return execute_hot_switch(request, start_time);
  }

  // Enqueues an outbound frame: enters the live CSMA/CA CAD queue if targeting the active protocol,
  // or parks durably in the offline protocol outbox if targeting the paused sibling protocol.
  [[nodiscard]] foundation::Status enqueue_outbound_frame(
      api::mesh_radio::MeshProtocolKind frame_protocol,
      const api::mesh_radio::PacketEnvelope& envelope,
      std::uint32_t estimated_airtime_ms,
      foundation::MonotonicTime now,
      bool emergency_override = false) noexcept {
    if (airplane_mode_) {
      return api::mesh_radio::make_mesh_radio_status(
          api::mesh_radio::MeshRadioError::AirplaneProfileActive);
    }
    if (estimated_airtime_ms == 0U) {
      return foundation::StatusCode::InvalidArgument;
    }

    CadQueuedFrame item{frame_protocol, envelope, estimated_airtime_ms, 0U, emergency_override, now};
    if (frame_protocol != switch_sm_.active_protocol()) {
      if (parked_count_ >= kMaxParkedOutboxMessages) {
        return foundation::StatusCode::QueueFull;
      }
      parked_outbox_[parked_count_++] = item;
      return foundation::Status::ok();
    }

    if (!emergency_override && !airtime_tracker_.can_transmit(estimated_airtime_ms, now)) {
      const foundation::Duration wait_dur =
          airtime_tracker_.cooldown_until_transmissible(estimated_airtime_ms, now);
      if (wait_dur.is_infinite()) {
        return api::mesh_radio::make_mesh_radio_status(
            api::mesh_radio::MeshRadioError::DutyCycleExhausted);
      }
      item.ready_to_transmit_at = now + wait_dur;
    }
    return insert_cad_priority_sorted(item);
  }

  // Pops and accounts the next frame ready after a clear Channel Activity Detection (CAD) scan,
  // or applies truncated binary exponential slot backoff when `channel_busy_detected` is true.
  [[nodiscard]] foundation::Expected<foundation::Optional<CadQueuedFrame>> poll_next_cad_frame(
      bool channel_busy_detected, foundation::MonotonicTime now) noexcept {
    if (airplane_mode_ || cad_count_ == 0U) {
      return foundation::Optional<CadQueuedFrame>{foundation::kNullOpt};
    }

    std::size_t ready_idx = cad_count_;
    for (std::size_t idx = 0U; idx < cad_count_; ++idx) {
      if (now >= cad_queue_[idx].ready_to_transmit_at) {
        ready_idx = idx;
        break;
      }
    }
    if (ready_idx >= cad_count_) {
      return foundation::Optional<CadQueuedFrame>{foundation::kNullOpt};
    }

    if (channel_busy_detected) {
      CadQueuedFrame& blocked = cad_queue_[ready_idx];
      if (blocked.cad_backoff_attempts < kMaxCadBackoffRetries) {
        ++blocked.cad_backoff_attempts;
      }
      const std::int64_t slot_ms =
          static_cast<std::int64_t>(25U) * (1LL << blocked.cad_backoff_attempts);
      blocked.ready_to_transmit_at = now + foundation::Duration::from_milliseconds(slot_ms);
      return foundation::Optional<CadQueuedFrame>{foundation::kNullOpt};
    }

    CadQueuedFrame chosen = cad_queue_[ready_idx];
    const foundation::Status duty_st = airtime_tracker_.record_transmission(
        chosen.estimated_airtime_ms, now, chosen.emergency_priority);
    if (!duty_st.is_ok()) {
      return foundation::unexpected(duty_st);
    }

    for (std::size_t i = ready_idx + 1U; i < cad_count_; ++i) {
      cad_queue_[i - 1U] = cad_queue_[i];
    }
    --cad_count_;
    return foundation::Optional<CadQueuedFrame>{chosen};
  }

  // Ingests an incoming RF packet: updates rolling RX occupancy, filters duplicate flooded packets
  // across BOTH Meshtastic and MeshCore protocols, and upserts the sender's `NodeRecord`.
  [[nodiscard]] foundation::Status ingest_received_packet(
      api::mesh_radio::NodeNumber32 sender_short32,
      api::mesh_radio::PacketId packet_id,
      const api::mesh_radio::NodeRecord& updated_sender_record,
      std::uint32_t packet_airtime_ms,
      foundation::MonotonicTime now) noexcept {
    airtime_tracker_.record_reception(packet_airtime_ms, now);
    if (packet_id.is_valid()) {
      api::mesh_radio::NodeNumber32 dedup_sender = sender_short32;
      if (!dedup_sender.is_valid()) {
        dedup_sender = derive_dedup_sender_number(updated_sender_record.identity);
      }
      if (dedup_sender.is_valid()) {
        auto& active_dedup =
            (updated_sender_record.protocol == api::mesh_radio::MeshProtocolKind::MeshCore)
                ? meshcore_dedup_window_
                : dedup_window_;
        if (!active_dedup.observe_unique(dedup_sender, packet_id, now)) {
          ++duplicate_drops_;
          return api::mesh_radio::make_mesh_radio_status(
              api::mesh_radio::MeshRadioError::DuplicatePacketDropped);
        }
      }
    }
    ++rx_accepted_;
    upsert_node_record(updated_sender_record);
    return foundation::Status::ok();
  }

  void upsert_node_record(const api::mesh_radio::NodeRecord& record) noexcept {
    for (std::size_t idx = 0U; idx < node_count_; ++idx) {
      if (nodes_[idx].identity.matches_node_address(record.identity)) {
        api::mesh_radio::NodeRecord& existing = nodes_[idx];
        const api::mesh_radio::KeyTrustState trust =
            existing.identity.observe_peer_keys(record.identity);
        existing.protocol = record.protocol;
        existing.hops_away = record.hops_away;
        if (record.last_heard_utc.unix_seconds >= existing.last_heard_utc.unix_seconds) {
          existing.last_heard_utc = record.last_heard_utc;
        }
        existing.last_rssi_dbm = record.last_rssi_dbm;
        existing.last_snr_quarter_db = record.last_snr_quarter_db;
        if (trust != api::mesh_radio::KeyTrustState::KeyConflictAlert) {
          if (!record.short_name.empty()) {
            existing.short_name = record.short_name;
          }
          if (!record.long_name.empty()) {
            existing.long_name = record.long_name;
          }
          if (record.hardware_model != api::mesh_radio::NodeHardwareModel::Unknown) {
            existing.hardware_model = record.hardware_model;
          }
          existing.role = record.role;
          if (record.battery.has_value()) {
            existing.battery = record.battery;
          }
          if (record.last_known_position.has_value()) {
            existing.last_known_position = record.last_known_position;
          }
          if (record.latest_power_telemetry.has_value()) {
            existing.latest_power_telemetry = record.latest_power_telemetry;
          }
          if (record.latest_environment_telemetry.has_value()) {
            existing.latest_environment_telemetry = record.latest_environment_telemetry;
          }
          if (record.telemetry_updated_utc.unix_seconds > 0) {
            existing.telemetry_updated_utc = record.telemetry_updated_utc;
          }
          if (record.is_favorite) {
            existing.is_favorite = true;
          }
          if (record.is_ignored) {
            existing.is_ignored = true;
          }
        }
        return;
      }
    }
    if (node_count_ < kMaxCachedNodes) {
      nodes_[node_count_++] = record;
      return;
    }
    // Evict oldest non-favorite entry when the 128-node SRAM/PSRAM cache reaches capacity.
    std::size_t victim = 0U;
    for (std::size_t idx = 0U; idx < node_count_; ++idx) {
      if (!nodes_[idx].is_favorite) {
        victim = idx;
        break;
      }
    }
    nodes_[victim] = record;
  }

  [[nodiscard]] std::size_t snapshot_nodes(
      std::span<api::mesh_radio::NodeRecord> out_nodes,
      foundation::Optional<api::mesh_radio::MeshProtocolKind> protocol_filter =
          foundation::kNullOpt) const noexcept {
    std::size_t written = 0U;
    for (std::size_t idx = 0U; idx < node_count_ && written < out_nodes.size(); ++idx) {
      if (protocol_filter.has_value() && nodes_[idx].protocol != protocol_filter.value()) {
        continue;
      }
      out_nodes[written++] = nodes_[idx];
    }
    return written;
  }

  [[nodiscard]] MeshDaemonTelemetry telemetry(foundation::MonotonicTime now) noexcept {
    MeshDaemonTelemetry snap{};
    snap.active_protocol = switch_sm_.active_protocol();
    snap.active_region = switch_sm_.active_region();
    snap.active_preset = switch_sm_.active_preset();
    snap.switch_phase = switch_sm_.phase();
    snap.last_switch_duration_ms = switch_sm_.last_report().switch_duration_ms;
    snap.rolling_hour_tx_airtime_ms = airtime_tracker_.rolling_hour_tx_ms(now);
    snap.remaining_hour_tx_budget_ms = airtime_tracker_.remaining_tx_budget_ms(now);
    snap.queued_active_tx_frames = static_cast<std::uint16_t>(cad_count_);
    snap.parked_inactive_protocol_outbox = static_cast<std::uint16_t>(parked_count_);
    snap.sd_spilled_parked_outbox = sd_spilled_parked_count_;
    snap.cached_nodes_count = static_cast<std::uint16_t>(node_count_);
    snap.rx_packets_accepted = rx_accepted_;
    snap.duplicate_packets_dropped = duplicate_drops_;
    snap.airplane_silenced = airplane_mode_;
    return snap;
  }

  [[nodiscard]] coroutines::Task<foundation::Status> run_service_loop(
      api::ipc::ServiceDirectory& directory,
      api::ipc::EventBusClient& event_bus) noexcept;

 private:
  [[nodiscard]] foundation::Status insert_cad_priority_sorted(
      const CadQueuedFrame& frame) noexcept {
    if (cad_count_ >= kMaxCadQueueDepth) {
      return foundation::StatusCode::QueueFull;
    }
    std::size_t insert_at = cad_count_;
    while (insert_at > 0U &&
           static_cast<std::uint8_t>(frame.envelope.priority()) >
               static_cast<std::uint8_t>(cad_queue_[insert_at - 1U].envelope.priority())) {
      cad_queue_[insert_at] = cad_queue_[insert_at - 1U];
      --insert_at;
    }
    cad_queue_[insert_at] = frame;
    ++cad_count_;
    return foundation::Status::ok();
  }

  [[nodiscard]] static foundation::MonotonicTime sample_monotonic_at_least(
      foundation::MonotonicTime floor_time) noexcept {
    const foundation::MonotonicTime real_now = api::system::SystemClock::now_monotonic();
    return (real_now >= floor_time) ? real_now : floor_time;
  }

  [[nodiscard]] static api::mesh_radio::NodeNumber32 derive_dedup_sender_number(
      const api::mesh_radio::NodeIdentity& identity) noexcept {
    if (identity.node_number_32().is_valid()) {
      return identity.node_number_32();
    }
    if (identity.has_ed25519_signing_key()) {
      const std::uint64_t h = foundation::hash_bytes_fnv1a_64(identity.ed25519_signing_public_key());
      const std::uint32_t folded = static_cast<std::uint32_t>((h ^ (h >> 32U)) & 0xFFFFFFFFU);
      return api::mesh_radio::NodeNumber32{(folded != 0U) ? folded : 1U};
    }
    return api::mesh_radio::NodeNumber32::invalid();
  }

  [[nodiscard]] foundation::Status spill_parked_frame_to_sd(const CadQueuedFrame& frame) noexcept {
    const std::string_view dir_sv =
        !sd_spill_dir_override_.empty() ? sd_spill_dir_override_.view() : kDefaultSdSpillOutboxDir;
    const auto dir_path = api::storage::Path::parse_normalized(dir_sv);
    if (!dir_path.has_value()) {
      return dir_path.error();
    }
    const foundation::Status mkdir_st =
        api::storage::Directory::create_directories_recursive(dir_path.value());
    if (!mkdir_st.is_ok()) {
      return mkdir_st;
    }
    foundation::StaticString<47U> fname{};
    (void)fname.assign("tx_");
    (void)fname.append_unsigned(++sd_spill_sequence_);
    (void)fname.append(".bin");
    const auto target_path = dir_path.value().join_single_component(fname.view());
    if (!target_path.has_value()) {
      return target_path.error();
    }

    const auto payload = frame.envelope.payload_bytes();
    std::array<std::uint8_t, 16U + api::mesh_radio::kMaxPacketPayloadBytes> wire{};
    wire[0] = static_cast<std::uint8_t>(frame.protocol);
    wire[1] = static_cast<std::uint8_t>(frame.envelope.priority());
    wire[2] = frame.envelope.hop_limit();
    wire[3] = frame.emergency_priority ? 1U : 0U;
    foundation::write_little_endian_u32(wire.data() + 4U, frame.envelope.packet_id().raw());
    foundation::write_little_endian_u32(wire.data() + 8U, frame.estimated_airtime_ms);
    foundation::write_little_endian_u32(wire.data() + 12U, static_cast<std::uint32_t>(payload.size()));
    if (!payload.empty()) {
      std::memcpy(wire.data() + 16U, payload.data(), payload.size());
    }
    const foundation::Status commit_st = api::storage::AtomicFileCommitter::replace_all_bytes(
        target_path.value(), std::span<const std::uint8_t>{wire.data(), 16U + payload.size()});
    if (commit_st.is_ok()) {
      ++sd_spilled_parked_count_;
    }
    return commit_st;
  }

  // Parks outgoing-protocol frames into RAM `parked_outbox_`, spilling excess frames durably to
  // `/sd/sys/mesh/parked_tx` or returning `StatusCode::QueueFull` backpressure — NEVER dropping!
  [[nodiscard]] foundation::Expected<std::uint16_t> park_active_tx_queue_for_inactive_protocol(
      api::mesh_radio::MeshProtocolKind incoming_protocol) noexcept {
    std::size_t kept = 0U;
    std::uint16_t parked = 0U;
    for (std::size_t idx = 0U; idx < cad_count_; ++idx) {
      if (cad_queue_[idx].protocol != incoming_protocol) {
        if (parked_count_ < kMaxParkedOutboxMessages) {
          parked_outbox_[parked_count_++] = cad_queue_[idx];
          ++parked;
        } else if (spill_parked_frame_to_sd(cad_queue_[idx]).is_ok()) {
          ++parked;
        } else {
          // Preserve this and all remaining unparked frames in `cad_queue_` and signal backpressure.
          for (std::size_t rem = idx; rem < cad_count_; ++rem) {
            cad_queue_[kept++] = cad_queue_[rem];
          }
          cad_count_ = kept;
          return foundation::unexpected(foundation::Status{foundation::StatusCode::QueueFull});
        }
      } else {
        cad_queue_[kept++] = cad_queue_[idx];
      }
    }
    cad_count_ = kept;
    return parked;
  }

  void promote_parked_messages_for_protocol(
      api::mesh_radio::MeshProtocolKind active_proto,
      foundation::MonotonicTime now) noexcept {
    std::size_t remaining_parked = 0U;
    for (std::size_t idx = 0U; idx < parked_count_; ++idx) {
      if (parked_outbox_[idx].protocol == active_proto && cad_count_ < kMaxCadQueueDepth) {
        CadQueuedFrame promoted = parked_outbox_[idx];
        promoted.ready_to_transmit_at = now;
        (void)insert_cad_priority_sorted(promoted);
      } else {
        parked_outbox_[remaining_parked++] = parked_outbox_[idx];
      }
    }
    parked_count_ = remaining_parked;
  }

  coroutines::CoroutineFramePool<128U, 32U, 256U, 16U, 512U, 8U> frame_pool_{};
  api::system::EventLoop event_loop_;

  api::mesh_radio::ProtocolSwitchStateMachine switch_sm_{};
  api::mesh_radio::AirtimeBudgetTracker airtime_tracker_{};
  api::mesh_radio::PacketDeduplicationWindow<128U> dedup_window_{};
  api::mesh_radio::PacketDeduplicationWindow<128U> meshcore_dedup_window_{};
  api::mesh_radio::DutyCycleRxConfig rx_config_{};
  api::mesh_radio::LoRaModulationParams active_modulation_{};
  std::uint32_t active_center_frequency_hz_{0U};
  std::int8_t active_tx_power_dbm_{14};

  std::array<CadQueuedFrame, kMaxCadQueueDepth> cad_queue_{};
  std::size_t cad_count_{0U};

  std::array<CadQueuedFrame, kMaxParkedOutboxMessages> parked_outbox_{};
  std::size_t parked_count_{0U};
  foundation::StaticString<95U> sd_spill_dir_override_{};
  std::uint64_t sd_spill_sequence_{0ULL};
  std::uint32_t sd_spilled_parked_count_{0U};

  std::array<api::mesh_radio::NodeRecord, kMaxCachedNodes> nodes_{};
  std::size_t node_count_{0U};

  std::uint64_t rx_accepted_{0ULL};
  std::uint64_t duplicate_drops_{0ULL};
  bool airplane_mode_{false};
};

}  // namespace gbx::environment::mesh_radio_service
