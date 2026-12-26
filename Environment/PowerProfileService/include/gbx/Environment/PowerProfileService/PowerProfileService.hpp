/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   PowerProfileService.hpp
 *
 * World1 power profile daemon enforcing communication profiles, wake locks,
 * battery/charger monitoring, dock transitions, and sleep policies.
 *
 * Invariants:
 *   - Uses Layer 2 Api/ and Libraries/{Foundation,Coroutines} only.
 *   - Fixed wake-lock and subscriber tables; deterministic transitions.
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
#include "gbx/Api/Power/BatteryMonitor.hpp"
#include "gbx/Api/Power/BatteryStatus.hpp"
#include "gbx/Api/Power/ChargerMonitor.hpp"
#include "gbx/Api/Power/CommunicationProfile.hpp"
#include "gbx/Api/Power/DockStateObserver.hpp"
#include "gbx/Api/Power/ProfileClient.hpp"
#include "gbx/Api/Power/ProfileRuleSet.hpp"
#include "gbx/Api/Power/SleepObserver.hpp"
#include "gbx/Api/Power/SleepState.hpp"
#include "gbx/Api/Power/WakeLock.hpp"
#include "gbx/Api/Power/WakeReasonReport.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/EventLoop.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::environment::power_profile_service {

enum class SleepCoordinatorPhase : std::uint8_t {
  AwakeActive = 0U,
  AwaitingSubscriberPrepareAcks = 1U,
  ReadyForHardwareSleep = 2U,
};

struct ActiveWakeLockSlot {
  bool occupied{false};
  api::system::ProcessId holder_process_id{};
  api::power::WakeLockLeaseInfo info{};
};

// World1 Power, Nokia `CommunicationProfile`, WakeLock, Battery/Dock, and Sleep Coordinator daemon:
//   - Enforces the 5 signature Nokia `CommunicationProfile`s (`Normal`, `Silent`, `Outdoor`, `Eco`,
//     `Airplane`) with `<50ms` `ProfileTransitionEvent` broadcast and timed temporary overrides
//   - Tracks bounded auto-expiring `WakeLock` leases (`100 ms .. 300 s`) and reaps expired/crashed
//     process inhibitors automatically so wedged apps can never drain the 2000 mAh LiPo pack
//   - Evaluates LiPo `BatteryStatus` (triggering automatic `CriticalBatteryEcoFallback` when
//     discharging critically low), `ChargerStatus` JEITA limits, and USB-C `DockPosture`
//   - Coordinates bounded pre-sleep `SleepAckToken` flush barriers before entering Light/Deep Sleep
class PowerProfileService {
 public:
  static constexpr std::size_t kMaxWakeLockSlots = 32U;
  static constexpr std::size_t kMaxSleepAckWaiters = 16U;
  static constexpr std::string_view kServiceName = api::power::kProfileServiceName;

  PowerProfileService() noexcept : event_loop_(frame_pool_) {
    for (const api::power::CommunicationProfile prof : api::power::all_communication_profiles()) {
      rule_sets_[static_cast<std::size_t>(prof)] =
          api::power::ProfileRuleSet::factory_default_for(prof);
    }
    profile_state_.active_profile = api::power::CommunicationProfile::Normal;
    profile_state_.effective_rules = rule_sets_[0];
    current_panel_brightness_permille_ =
        rule_sets_[0].resolve_effective_brightness_permille(
            api::power::ProfileRuleSet::kDefaultFallbackBrightnessPermille);
    profile_state_.effective_rules.display_brightness_permille =
        current_panel_brightness_permille_;
  }

  PowerProfileService(const PowerProfileService&) = delete;
  PowerProfileService& operator=(const PowerProfileService&) = delete;
  ~PowerProfileService() noexcept = default;

  [[nodiscard]] api::system::EventLoop& event_loop() noexcept { return event_loop_; }
  [[nodiscard]] const api::power::ActiveProfileSnapshot& active_profile_snapshot() const noexcept {
    return profile_state_;
  }
  [[nodiscard]] const api::power::BatteryStatus& battery_status() const noexcept {
    return battery_;
  }
  [[nodiscard]] const api::power::ChargerStatus& charger_status() const noexcept {
    return charger_;
  }
  [[nodiscard]] const api::power::DockStateSnapshot& dock_state() const noexcept {
    return dock_state_;
  }
  [[nodiscard]] std::uint16_t current_panel_brightness_permille() const noexcept {
    return current_panel_brightness_permille_;
  }

  // Tracks user manual display backlight adjustments so `preserve_current_brightness` profiles
  // (such as `Airplane`) retain the exact active brightness instead of overwriting it.
  [[nodiscard]] foundation::Status set_current_panel_brightness_permille(
      std::uint16_t brightness_permille) noexcept {
    if (brightness_permille > api::power::ProfileRuleSet::kMaxPermille) {
      return foundation::StatusCode::OutOfRange;
    }
    current_panel_brightness_permille_ = brightness_permille;
    profile_state_.effective_rules.display_brightness_permille = brightness_permille;
    return foundation::Status::ok();
  }

  // Switches the active Nokia `CommunicationProfile` and produces a `<50ms` `ProfileTransitionEvent`.
  [[nodiscard]] foundation::Expected<api::power::ProfileTransitionEvent> switch_profile(
      api::power::CommunicationProfile target_profile,
      api::power::ProfileTransitionReason reason,
      foundation::MonotonicTime now) noexcept {
    if (!api::power::is_valid_communication_profile(static_cast<std::uint8_t>(target_profile))) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const api::power::CommunicationProfile prev = profile_state_.active_profile;
    profile_state_.active_profile = target_profile;
    api::power::ProfileRuleSet effective = rule_sets_[static_cast<std::size_t>(target_profile)];
    current_panel_brightness_permille_ =
        effective.resolve_effective_brightness_permille(current_panel_brightness_permille_);
    effective.display_brightness_permille = current_panel_brightness_permille_;
    profile_state_.effective_rules = effective;
    profile_state_.last_reason = reason;
    ++profile_state_.transition_sequence;
    profile_state_.activated_at = now;
    if (reason != api::power::ProfileTransitionReason::TimedOverrideActivated) {
      profile_state_.is_timed_temporary_override = false;
      profile_state_.override_expires_at = foundation::kNullOpt;
    }
    refresh_dock_snapshot(now);

    return api::power::ProfileTransitionEvent{
        prev,
        target_profile,
        reason,
        profile_state_.transition_sequence,
        now,
    };
  }

  // Activates a timed temporary profile override (e.g. "Silent for 60 minutes").
  [[nodiscard]] foundation::Expected<api::power::ProfileTransitionEvent> switch_profile_timed(
      api::power::CommunicationProfile target_profile,
      foundation::Duration override_duration,
      foundation::MonotonicTime now) noexcept {
    if (override_duration.nanoseconds() <= 0 || override_duration.is_infinite()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    if (!profile_state_.is_timed_temporary_override) {
      profile_state_.revert_target_profile = profile_state_.active_profile;
    }
    auto ev_res = switch_profile(
        target_profile, api::power::ProfileTransitionReason::TimedOverrideActivated, now);
    if (!ev_res.has_value()) {
      return ev_res;
    }
    profile_state_.is_timed_temporary_override = true;
    profile_state_.override_expires_at = now + override_duration;
    return ev_res;
  }

  [[nodiscard]] foundation::Status customize_profile_rules(
      api::power::CommunicationProfile target_profile,
      const api::power::ProfileRuleSet& rules) noexcept {
    if (!api::power::is_valid_communication_profile(static_cast<std::uint8_t>(target_profile))) {
      return foundation::StatusCode::InvalidArgument;
    }
    const foundation::Status valid_st = rules.validate_for_profile(target_profile);
    if (!valid_st.is_ok()) {
      return valid_st;
    }
    rule_sets_[static_cast<std::size_t>(target_profile)] = rules;
    if (profile_state_.active_profile == target_profile) {
      api::power::ProfileRuleSet effective = rules;
      current_panel_brightness_permille_ =
          effective.resolve_effective_brightness_permille(current_panel_brightness_permille_);
      effective.display_brightness_permille = current_panel_brightness_permille_;
      profile_state_.effective_rules = effective;
    }
    return foundation::Status::ok();
  }

  // --- Bounded Auto-Expiring WakeLock Management ---

  [[nodiscard]] foundation::Expected<api::power::WakeLockLeaseInfo> acquire_wake_lock(
      api::system::ProcessId holder_pid,
      const api::power::WakeLockConfig& lock_cfg,
      foundation::MonotonicTime now) noexcept {
    const foundation::Status valid_st = lock_cfg.validate();
    if (!valid_st.is_ok()) {
      return foundation::unexpected(valid_st);
    }
    reap_expired_wake_locks(now);

    for (auto& slot : wake_locks_) {
      if (!slot.occupied) {
        const api::power::WakeLockId assigned_id{next_wake_lock_id_++};
        slot.occupied = true;
        slot.holder_process_id = holder_pid;
        slot.info.lock_id = assigned_id;
        slot.info.domain = lock_cfg.domain();
        slot.info.acquired_at = now;
        slot.info.expires_at = now + lock_cfg.lease_ttl();
        slot.info.renewal_count = 0U;
        (void)slot.info.reason_tag.assign(lock_cfg.reason());
        if (sleep_phase_ == SleepCoordinatorPhase::AwaitingSubscriberPrepareAcks) {
          sleep_phase_ = SleepCoordinatorPhase::AwakeActive;
          pending_sleep_acks_ = 0U;
        }
        return slot.info;
      }
    }
    return foundation::unexpected(foundation::Status{foundation::StatusCode::QuotaExceeded});
  }

  [[nodiscard]] foundation::Status renew_wake_lock(
      api::power::WakeLockId lock_id,
      foundation::Duration extension_ttl,
      foundation::MonotonicTime now) noexcept {
    if (extension_ttl.is_infinite() || extension_ttl < api::power::kMinWakeLockLeaseTtl ||
        extension_ttl > api::power::kMaxWakeLockLeaseTtl) {
      return foundation::StatusCode::OutOfRange;
    }
    for (auto& slot : wake_locks_) {
      if (slot.occupied && slot.info.lock_id == lock_id) {
        slot.info.expires_at = now + extension_ttl;
        ++slot.info.renewal_count;
        return foundation::Status::ok();
      }
    }
    return foundation::StatusCode::NotFound;
  }

  [[nodiscard]] foundation::Status release_wake_lock(api::power::WakeLockId lock_id) noexcept {
    for (auto& slot : wake_locks_) {
      if (slot.occupied && slot.info.lock_id == lock_id) {
        slot = ActiveWakeLockSlot{};
        return foundation::Status::ok();
      }
    }
    return foundation::StatusCode::NotFound;
  }

  void release_wake_locks_for_process(api::system::ProcessId exited_pid) noexcept {
    for (auto& slot : wake_locks_) {
      if (slot.occupied && slot.holder_process_id == exited_pid) {
        slot = ActiveWakeLockSlot{};
      }
    }
  }

  std::size_t reap_expired_wake_locks(foundation::MonotonicTime now) noexcept {
    std::size_t reaped = 0U;
    for (auto& slot : wake_locks_) {
      if (slot.occupied && slot.info.is_expired_at(now)) {
        slot = ActiveWakeLockSlot{};
        ++reaped;
      }
    }
    return reaped;
  }

  [[nodiscard]] std::uint32_t active_wake_lock_count(foundation::MonotonicTime now) noexcept {
    (void)reap_expired_wake_locks(now);
    std::uint32_t count = 0U;
    for (const auto& slot : wake_locks_) {
      if (slot.occupied) {
        ++count;
      }
    }
    return count;
  }

  // --- Battery, Charger, and USB Desk-Dock Evaluation ---

  [[nodiscard]] foundation::Optional<api::power::ProfileTransitionEvent>
  ingest_power_telemetry(const api::power::BatteryStatus& battery_sample,
                         const api::power::ChargerStatus& charger_sample,
                         foundation::MonotonicTime now) noexcept {
    battery_ = battery_sample;
    charger_ = charger_sample;

    if (!charger_.vbus_present) {
      dock_state_.posture = api::power::DockPosture::HandheldBattery;
    } else if (charger_.port_kind == api::power::UsbPowerPortKind::StandardHost500Ma ||
               charger_.port_kind == api::power::UsbPowerPortKind::ChargingHost1500Ma) {
      dock_state_.posture = api::power::DockPosture::UsbHostDataTethered;
    } else {
      dock_state_.posture = api::power::DockPosture::DeskDockWallPowered;
    }
    refresh_dock_snapshot(now);

    // Check timed override expiration first.
    if (profile_state_.is_timed_temporary_override &&
        profile_state_.override_expires_at.has_value() &&
        now >= profile_state_.override_expires_at.value()) {
      const auto reverted = switch_profile(
          profile_state_.revert_target_profile,
          api::power::ProfileTransitionReason::TimedOverrideExpired, now);
      if (reverted.has_value()) {
        return reverted.value();
      }
    }

    // Automatic critical-battery Eco fallback (never overrides Airplane RF lock!).
    if (battery_.is_discharging && battery_.is_critical_low &&
        profile_state_.active_profile != api::power::CommunicationProfile::Eco &&
        profile_state_.active_profile != api::power::CommunicationProfile::Airplane) {
      const auto fallback = switch_profile(
          api::power::CommunicationProfile::Eco,
          api::power::ProfileTransitionReason::CriticalBatteryEcoFallback, now);
      if (fallback.has_value()) {
        return fallback.value();
      }
    }
    return foundation::kNullOpt;
  }

  // --- Light / Deep Sleep Barrier Coordination ---

  [[nodiscard]] api::power::SystemPowerState evaluate_recommended_sleep_tier(
      foundation::MonotonicTime now, foundation::Duration user_idle_elapsed) noexcept {
    if (active_wake_lock_count(now) > 0U || dock_state_.is_desk_dock_mode()) {
      return api::power::SystemPowerState::Active;
    }
    const std::uint16_t idle_limit_sec = profile_state_.effective_rules.display_idle_timeout_sec;
    if (idle_limit_sec == 0U ||
        user_idle_elapsed < foundation::Duration::from_seconds(idle_limit_sec)) {
      return api::power::SystemPowerState::Active;
    }
    if (user_idle_elapsed >= foundation::Duration::from_seconds(1800)) {
      return api::power::SystemPowerState::DeepSleepRtcOnly;
    }
    return api::power::SystemPowerState::LightSleepPsramRetained;
  }

  [[nodiscard]] foundation::Status begin_sleep_prepare_barrier(
      std::span<const api::power::SleepAckToken> issued_tokens,
      foundation::Deadline max_ack_deadline) noexcept {
    if (issued_tokens.size() > kMaxSleepAckWaiters) {
      return foundation::StatusCode::OutOfRange;
    }
    pending_sleep_acks_ = issued_tokens.size();
    for (std::size_t i = 0U; i < issued_tokens.size(); ++i) {
      pending_ack_tokens_[i] = issued_tokens[i];
    }
    sleep_ack_deadline_ = max_ack_deadline;
    sleep_phase_ = (pending_sleep_acks_ == 0U)
                       ? SleepCoordinatorPhase::ReadyForHardwareSleep
                       : SleepCoordinatorPhase::AwaitingSubscriberPrepareAcks;
    return foundation::Status::ok();
  }

  [[nodiscard]] bool acknowledge_sleep_token(api::power::SleepAckToken token,
                                             foundation::MonotonicTime now) noexcept {
    for (std::size_t i = 0U; i < pending_sleep_acks_; ++i) {
      if (pending_ack_tokens_[i] == token) {
        pending_ack_tokens_[i] = pending_ack_tokens_[pending_sleep_acks_ - 1U];
        --pending_sleep_acks_;
        break;
      }
    }
    if (pending_sleep_acks_ == 0U || sleep_ack_deadline_.is_expired(now)) {
      pending_sleep_acks_ = 0U;
      sleep_phase_ = SleepCoordinatorPhase::ReadyForHardwareSleep;
      return true;
    }
    return false;
  }

  [[nodiscard]] SleepCoordinatorPhase sleep_coordinator_phase() const noexcept {
    return sleep_phase_;
  }

  [[nodiscard]] coroutines::Task<foundation::Status> run_service_loop(
      api::ipc::ServiceDirectory& directory,
      api::ipc::EventBusClient& event_bus) noexcept;

 private:
  void refresh_dock_snapshot(foundation::MonotonicTime now) noexcept {
    const bool airplane =
        (profile_state_.active_profile == api::power::CommunicationProfile::Airplane);
    const bool external = (dock_state_.posture != api::power::DockPosture::HandheldBattery);
    dock_state_.airplane_mode_blocking_wifi_override = airplane && external;
    dock_state_.bedside_clock_hud_active =
        (dock_state_.posture == api::power::DockPosture::DeskDockWallPowered) &&
        dock_state_.policy.enable_bedside_clock_hud;
    dock_state_.always_connected_wifi_override_active =
        external && dock_state_.policy.allow_always_connected_wifi_override && !airplane;
    dock_state_.posture_entered_at = now;
  }

  coroutines::CoroutineFramePool<128U, 32U, 256U, 16U, 512U, 8U> frame_pool_{};
  api::system::EventLoop event_loop_;

  std::array<api::power::ProfileRuleSet, api::power::kCommunicationProfileCount> rule_sets_{};
  api::power::ActiveProfileSnapshot profile_state_{};
  std::uint16_t current_panel_brightness_permille_{
      api::power::ProfileRuleSet::kDefaultFallbackBrightnessPermille};
  api::power::BatteryStatus battery_{};
  api::power::ChargerStatus charger_{};
  api::power::DockStateSnapshot dock_state_{};

  std::array<ActiveWakeLockSlot, kMaxWakeLockSlots> wake_locks_{};
  std::uint64_t next_wake_lock_id_{1ULL};

  SleepCoordinatorPhase sleep_phase_{SleepCoordinatorPhase::AwakeActive};
  std::array<api::power::SleepAckToken, kMaxSleepAckWaiters> pending_ack_tokens_{};
  std::size_t pending_sleep_acks_{0U};
  foundation::Deadline sleep_ack_deadline_{foundation::Deadline::immediate()};
};

}  // namespace gbx::environment::power_profile_service
