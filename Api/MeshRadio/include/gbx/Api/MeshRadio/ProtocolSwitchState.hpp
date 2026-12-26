/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMeshRadio
 * File:   ProtocolSwitchState.hpp
 *
 * Layer 2 mesh radio protocol, routing, node directory, and packet API header for protocol switch state.
 * Primary types: ProtocolSwitchPhase, ProtocolSwitchTimingReport, ProtocolSwitchEvent, ProtocolSwitchStateMachine.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>
#include <string_view>

#include "gbx/Api/MeshRadio/MeshProtocol.hpp"
#include "gbx/Api/MeshRadio/ModemPreset.hpp"
#include "gbx/Api/MeshRadio/RadioRegion.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::mesh_radio {

// Deterministic `< 200 ms` hot-switch state machine transitioning the single Semtech SX1262
// transceiver between MeshCore and Meshtastic without rebooting or losing queued outbox messages.
enum class ProtocolSwitchPhase : std::uint8_t {
  IdleActive = 0,
  FlushingTxQueue = 1,
  PersistingProtocolContext = 2,
  ReconfiguringSx1262Modem = 3,
  RestoringNodeSession = 4,
  Completed = 5,
  BlockedByAirplaneProfile = 6,
  Failed = 7,
};

[[nodiscard]] constexpr std::string_view protocol_switch_phase_name(
    ProtocolSwitchPhase phase) noexcept {
  switch (phase) {
    case ProtocolSwitchPhase::IdleActive: return "IdleActive";
    case ProtocolSwitchPhase::FlushingTxQueue: return "FlushingTxQueue";
    case ProtocolSwitchPhase::PersistingProtocolContext: return "PersistingProtocolContext";
    case ProtocolSwitchPhase::ReconfiguringSx1262Modem: return "ReconfiguringSx1262Modem";
    case ProtocolSwitchPhase::RestoringNodeSession: return "RestoringNodeSession";
    case ProtocolSwitchPhase::Completed: return "Completed";
    case ProtocolSwitchPhase::BlockedByAirplaneProfile: return "BlockedByAirplaneProfile";
    case ProtocolSwitchPhase::Failed: return "Failed";
  }
  return "Unknown";
}

// Per-stage microsecond breakdown and total millisecond latency of a live protocol switch.
struct ProtocolSwitchTimingReport {
  static constexpr std::uint32_t kMaxRealtimeBudgetMs = 200U;

  std::uint32_t switch_sequence{0U};
  MeshProtocolKind previous_protocol{MeshProtocolKind::Meshtastic};
  MeshProtocolKind active_protocol{MeshProtocolKind::MeshCore};
  RadioRegionCode target_region{RadioRegionCode::Unset};
  ModemPresetKind target_preset{ModemPresetKind::MeshCoreStandard};

  std::uint32_t flush_tx_duration_us{0U};
  std::uint32_t persist_context_duration_us{0U};
  std::uint32_t reconfigure_modem_duration_us{0U};
  std::uint32_t restore_session_duration_us{0U};
  std::uint32_t switch_duration_ms{0U};
  std::uint16_t deferred_tx_packets_parked{0U};

  [[nodiscard]] constexpr bool met_realtime_budget() const noexcept {
    return switch_duration_ms < kMaxRealtimeBudgetMs;
  }

  [[nodiscard]] constexpr std::uint32_t total_duration_us() const noexcept {
    return flush_tx_duration_us + persist_context_duration_us + reconfigure_modem_duration_us +
           restore_session_duration_us;
  }
};

// EventBus notification emitted at each phase boundary of a protocol switch.
struct ProtocolSwitchEvent {
  std::uint32_t switch_sequence{0U};
  ProtocolSwitchPhase phase{ProtocolSwitchPhase::IdleActive};
  MeshProtocolKind from_protocol{MeshProtocolKind::Meshtastic};
  MeshProtocolKind to_protocol{MeshProtocolKind::MeshCore};
  RadioRegionCode target_region{RadioRegionCode::Unset};
  ModemPresetKind target_preset{ModemPresetKind::MeshCoreStandard};
  foundation::Status status{foundation::Status::ok()};
  ProtocolSwitchTimingReport timing_report{};
  foundation::MonotonicTime timestamp{};
};

// Verified state machine enforcing legal `<200ms` protocol hot-switch transitions and recording
// monotonic phase durations.
class ProtocolSwitchStateMachine {
 public:
  constexpr ProtocolSwitchStateMachine() noexcept = default;

  constexpr explicit ProtocolSwitchStateMachine(
      MeshProtocolKind initial_protocol,
      RadioRegionCode initial_region = RadioRegionCode::Eu868,
      ModemPresetKind initial_preset = ModemPresetKind::LongFast) noexcept
      : active_protocol_(initial_protocol),
        active_region_(initial_region),
        active_preset_(initial_preset) {}

  [[nodiscard]] constexpr ProtocolSwitchPhase phase() const noexcept { return phase_; }
  [[nodiscard]] constexpr MeshProtocolKind active_protocol() const noexcept {
    return active_protocol_;
  }
  [[nodiscard]] constexpr RadioRegionCode active_region() const noexcept { return active_region_; }
  [[nodiscard]] constexpr ModemPresetKind active_preset() const noexcept { return active_preset_; }
  [[nodiscard]] constexpr const ProtocolSwitchTimingReport& last_report() const noexcept {
    return current_report_;
  }

  [[nodiscard]] constexpr bool is_switching() const noexcept {
    return phase_ == ProtocolSwitchPhase::FlushingTxQueue ||
           phase_ == ProtocolSwitchPhase::PersistingProtocolContext ||
           phase_ == ProtocolSwitchPhase::ReconfiguringSx1262Modem ||
           phase_ == ProtocolSwitchPhase::RestoringNodeSession;
  }

  [[nodiscard]] constexpr foundation::Status begin_switch(
      MeshProtocolKind target_protocol, RadioRegionCode target_region,
      ModemPresetKind target_preset, foundation::MonotonicTime now,
      bool airplane_profile_active = false) noexcept {
    if (is_switching()) {
      return make_mesh_radio_status(MeshRadioError::ProtocolSwitchInProgress);
    }
    if (target_region == RadioRegionCode::Unset) {
      return make_mesh_radio_status(MeshRadioError::RegionUnset);
    }

    ++sequence_counter_;
    current_report_ = ProtocolSwitchTimingReport{};
    current_report_.switch_sequence = sequence_counter_;
    current_report_.previous_protocol = active_protocol_;
    current_report_.active_protocol = target_protocol;
    current_report_.target_region = target_region;
    current_report_.target_preset = target_preset;

    if (airplane_profile_active) {
      phase_ = ProtocolSwitchPhase::BlockedByAirplaneProfile;
      last_error_ = make_mesh_radio_status(MeshRadioError::AirplaneProfileActive);
      return last_error_;
    }

    target_protocol_ = target_protocol;
    target_region_ = target_region;
    target_preset_ = target_preset;
    switch_start_time_ = now;
    stage_enter_time_ = now;
    last_error_ = foundation::Status::ok();
    phase_ = ProtocolSwitchPhase::FlushingTxQueue;
    return foundation::Status::ok();
  }

  [[nodiscard]] constexpr foundation::Status advance_to_persisting_context(
      foundation::MonotonicTime now, std::uint16_t parked_packets = 0U) noexcept {
    if (phase_ != ProtocolSwitchPhase::FlushingTxQueue) {
      return foundation::StatusCode::InvalidState;
    }
    current_report_.flush_tx_duration_us = elapsed_us(stage_enter_time_, now);
    current_report_.deferred_tx_packets_parked = parked_packets;
    stage_enter_time_ = now;
    phase_ = ProtocolSwitchPhase::PersistingProtocolContext;
    return foundation::Status::ok();
  }

  [[nodiscard]] constexpr foundation::Status advance_to_reconfiguring_modem(
      foundation::MonotonicTime now) noexcept {
    if (phase_ != ProtocolSwitchPhase::PersistingProtocolContext) {
      return foundation::StatusCode::InvalidState;
    }
    current_report_.persist_context_duration_us = elapsed_us(stage_enter_time_, now);
    stage_enter_time_ = now;
    phase_ = ProtocolSwitchPhase::ReconfiguringSx1262Modem;
    return foundation::Status::ok();
  }

  [[nodiscard]] constexpr foundation::Status advance_to_restoring_session(
      foundation::MonotonicTime now) noexcept {
    if (phase_ != ProtocolSwitchPhase::ReconfiguringSx1262Modem) {
      return foundation::StatusCode::InvalidState;
    }
    current_report_.reconfigure_modem_duration_us = elapsed_us(stage_enter_time_, now);
    stage_enter_time_ = now;
    phase_ = ProtocolSwitchPhase::RestoringNodeSession;
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Expected<ProtocolSwitchTimingReport> complete_switch(
      foundation::MonotonicTime now) noexcept {
    if (phase_ != ProtocolSwitchPhase::RestoringNodeSession) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    current_report_.restore_session_duration_us = elapsed_us(stage_enter_time_, now);
    const std::uint32_t total_us = elapsed_us(switch_start_time_, now);
    current_report_.switch_duration_ms = (total_us + 999U) / 1'000U;

    active_protocol_ = target_protocol_;
    active_region_ = target_region_;
    active_preset_ = target_preset_;
    phase_ = ProtocolSwitchPhase::Completed;
    return current_report_;
  }

  constexpr void settle_to_idle() noexcept {
    if (phase_ == ProtocolSwitchPhase::Completed ||
        phase_ == ProtocolSwitchPhase::BlockedByAirplaneProfile ||
        phase_ == ProtocolSwitchPhase::Failed) {
      phase_ = ProtocolSwitchPhase::IdleActive;
    }
  }

  constexpr void fail_switch(foundation::Status reason, foundation::MonotonicTime now) noexcept {
    const std::uint32_t total_us = elapsed_us(switch_start_time_, now);
    current_report_.switch_duration_ms = (total_us + 999U) / 1'000U;
    last_error_ = reason.is_ok() ? foundation::Status{foundation::StatusCode::InternalError}
                                 : reason;
    phase_ = ProtocolSwitchPhase::Failed;
  }

  [[nodiscard]] constexpr foundation::Status last_error() const noexcept { return last_error_; }

 private:
  [[nodiscard]] static constexpr std::uint32_t elapsed_us(
      foundation::MonotonicTime start, foundation::MonotonicTime finish) noexcept {
    if (finish.nanoseconds() <= start.nanoseconds()) {
      return 0U;
    }
    const std::uint64_t diff_us = (finish.nanoseconds() - start.nanoseconds()) / 1'000ULL;
    return (diff_us > 0xFFFFFFFFULL) ? 0xFFFFFFFFU : static_cast<std::uint32_t>(diff_us);
  }

  ProtocolSwitchPhase phase_{ProtocolSwitchPhase::IdleActive};
  MeshProtocolKind active_protocol_{MeshProtocolKind::Meshtastic};
  RadioRegionCode active_region_{RadioRegionCode::Eu868};
  ModemPresetKind active_preset_{ModemPresetKind::LongFast};

  MeshProtocolKind target_protocol_{MeshProtocolKind::Meshtastic};
  RadioRegionCode target_region_{RadioRegionCode::Eu868};
  ModemPresetKind target_preset_{ModemPresetKind::LongFast};

  std::uint32_t sequence_counter_{0U};
  foundation::MonotonicTime switch_start_time_{};
  foundation::MonotonicTime stage_enter_time_{};
  ProtocolSwitchTimingReport current_report_{};
  foundation::Status last_error_{foundation::Status::ok()};
};

}  // namespace gbx::api::mesh_radio
