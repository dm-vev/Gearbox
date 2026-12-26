/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   NotificationCenterService.hpp
 *
 * World1 notification center daemon brokering app alerts, priority filtering,
 * profile-aware quiet policies, and status/toast delivery channels.
 *
 * Invariants:
 *   - Uses Layer 2 Api/ and Libraries/{Foundation,Coroutines} only.
 *   - Fixed ring queue of notifications; deterministic eviction policy.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Application/Notification.hpp"
#include "gbx/Api/Application/NotificationClient.hpp"
#include "gbx/Api/Application/PackageManifest.hpp"
#include "gbx/Api/Ipc/EventBusClient.hpp"
#include "gbx/Api/Ipc/RpcServer.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/Media/AlertToneClient.hpp"
#include "gbx/Api/Power/CommunicationProfile.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/EventLoop.hpp"
#include "gbx/Api/UserInterface/StatusBarModel.hpp"
#include "gbx/Api/UserInterface/ToastOverlay.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Hash.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::environment::notification_center_service {

struct ActiveNotificationSlot {
  bool occupied{false};
  std::uint16_t coalesced_count{1U};
  api::application::Notification alert{};
};

// Filtered delivery verdict computed by `NotificationCenterService` whenever an application or
// radio daemon posts an alert, feeding `AudioMixerService` chimes, `DisplayCompositor` StatusBar
// unread counters, and non-focus-stealing `ToastOverlay` banners.
struct NotificationDispatchVerdict {
  api::application::NotificationId notification_id{};
  bool coalesced_in_place{false};
  bool show_toast_banner{false};
  api::user_interface::ToastPriority toast_priority{
      api::user_interface::ToastPriority::DirectMessage};
  std::uint32_t toast_coalesce_hash{0U};
  foundation::StaticString<79U> toast_visible_line{};
  foundation::StaticString<31U> toast_locked_redacted_line{};
  bool play_audible_cue{false};
  api::media::AlertChimeKind chime_kind{api::media::AlertChimeKind::TelegramMessage};
  std::uint16_t total_system_unread_badges{0U};
};

// World1 Communicator Notification Broker, Per-App Unread Badge Aggregator, Profile-Aware Cue
// Filter, and Lock-Screen Privacy Redactor daemon (`gbx.app.notifications`):
//   - Aggregates per-application `ApplicationBadgeState` unread counters across Launcher grid
//     cells, the persistent 18px top `StatusBarModel`, and the Symbian Task Switcher
//   - Coalesces repeated chat/channel notifications sharing a `collapse_key` in place without
//     stealing keyboard focus
//   - Filters audible speaker cues and banner urgency through the active Nokia
//     `CommunicationProfile` (`Silent` mutes non-critical chimes; quiet game/reader mode suppresses
//     non-critical banners) and redacts sender/text/OTP previews when the screen is locked
class NotificationCenterService {
 public:
  static constexpr std::size_t kMaxActiveNotifications = 32U;
  static constexpr std::size_t kMaxTrackedBadgeApps = 32U;
  static constexpr std::string_view kServiceName = api::application::kNotificationServiceName;

  NotificationCenterService() noexcept : event_loop_(frame_pool_) {}

  NotificationCenterService(const NotificationCenterService&) = delete;
  NotificationCenterService& operator=(const NotificationCenterService&) = delete;
  ~NotificationCenterService() noexcept = default;

  [[nodiscard]] api::system::EventLoop& event_loop() noexcept { return event_loop_; }
  [[nodiscard]] api::power::CommunicationProfile active_profile() const noexcept {
    return active_profile_;
  }
  [[nodiscard]] bool is_screen_locked() const noexcept { return screen_locked_; }
  [[nodiscard]] bool is_quiet_game_or_reader_mode() const noexcept { return quiet_mode_; }

  void set_active_communication_profile(api::power::CommunicationProfile profile) noexcept {
    active_profile_ = profile;
  }

  void set_screen_locked(bool locked) noexcept { screen_locked_ = locked; }

  void set_quiet_game_or_reader_mode(bool quiet) noexcept { quiet_mode_ = quiet; }

  // Posts a move-only `Notification`, coalescing by `(source_app_id, collapse_key)` if present,
  // and returns the filtered visual/audible `NotificationDispatchVerdict`.
  [[nodiscard]] foundation::Expected<NotificationDispatchVerdict> post_notification(
      api::application::Notification&& incoming,
      foundation::MonotonicTime now,
      bool retrigger_cue_on_coalesce = true) noexcept {
    const foundation::Status valid_st = incoming.validate();
    if (!valid_st.is_ok()) {
      return foundation::unexpected(valid_st);
    }

    ActiveNotificationSlot* target_slot = nullptr;
    bool coalesced = false;

    if (!incoming.collapse_key.empty()) {
      for (auto& slot : notifications_) {
        if (slot.occupied &&
            slot.alert.source_app_id.view() == incoming.source_app_id.view() &&
            slot.alert.collapse_key.view() == incoming.collapse_key.view()) {
          target_slot = &slot;
          coalesced = true;
          break;
        }
      }
    }

    if (target_slot == nullptr) {
      target_slot = allocate_or_evict_notification_slot(incoming.urgency);
      if (target_slot == nullptr) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::QuotaExceeded});
      }
      target_slot->occupied = true;
      target_slot->coalesced_count = 1U;
      incoming.id = api::application::NotificationId{next_notification_id_++};
    } else {
      incoming.id = target_slot->alert.id;
      if (target_slot->coalesced_count < 999U) {
        ++target_slot->coalesced_count;
      }
    }

    incoming.created_at = now;
    const api::application::NotificationId assigned_id = incoming.id;
    target_slot->alert = std::move(incoming);

    return compute_dispatch_verdict(target_slot->alert, assigned_id, coalesced,
                                    !coalesced || retrigger_cue_on_coalesce);
  }

  [[nodiscard]] foundation::Status dismiss_by_id(
      api::application::NotificationId target_id) noexcept {
    for (auto& slot : notifications_) {
      if (slot.occupied && slot.alert.id == target_id) {
        slot = ActiveNotificationSlot{};
        return foundation::Status::ok();
      }
    }
    return foundation::StatusCode::NotFound;
  }

  std::size_t dismiss_by_collapse_key(std::string_view source_app_id,
                                      std::string_view collapse_key) noexcept {
    std::size_t removed = 0U;
    for (auto& slot : notifications_) {
      if (slot.occupied && slot.alert.source_app_id.view() == source_app_id &&
          slot.alert.collapse_key.view() == collapse_key) {
        slot = ActiveNotificationSlot{};
        ++removed;
      }
    }
    return removed;
  }

  std::size_t dismiss_all_for_app(std::string_view source_app_id) noexcept {
    std::size_t removed = 0U;
    for (auto& slot : notifications_) {
      if (slot.occupied && slot.alert.source_app_id.view() == source_app_id) {
        slot = ActiveNotificationSlot{};
        ++removed;
      }
    }
    return removed;
  }

  [[nodiscard]] std::size_t active_notification_count() const noexcept {
    std::size_t count = 0U;
    for (const auto& slot : notifications_) {
      if (slot.occupied) {
        ++count;
      }
    }
    return count;
  }

  // --- Per-Application Unread Badge Aggregation (Launcher + StatusBar + Task Switcher) ---

  [[nodiscard]] foundation::Status set_application_unread_badge(
      std::string_view app_id, std::uint16_t unread_count,
      bool has_priority_direct_message) noexcept {
    if (!api::application::is_valid_app_identifier(app_id)) {
      return foundation::StatusCode::InvalidArgument;
    }
    for (auto& badge : badges_) {
      if (!badge.app_id.empty() && badge.app_id.view() == app_id) {
        if (unread_count == 0U) {
          badge = api::application::ApplicationBadgeState{};
        } else {
          badge.unread_count = unread_count;
          badge.has_priority_direct_message = has_priority_direct_message;
        }
        return foundation::Status::ok();
      }
    }
    if (unread_count == 0U) {
      return foundation::Status::ok();
    }
    for (auto& badge : badges_) {
      if (badge.app_id.empty()) {
        (void)badge.app_id.assign(app_id);
        badge.unread_count = unread_count;
        badge.has_priority_direct_message = has_priority_direct_message;
        return foundation::Status::ok();
      }
    }
    return foundation::StatusCode::QuotaExceeded;
  }

  [[nodiscard]] api::application::ApplicationBadgeState query_application_badge(
      std::string_view app_id) const noexcept {
    for (const auto& badge : badges_) {
      if (!badge.app_id.empty() && badge.app_id.view() == app_id) {
        return badge;
      }
    }
    api::application::ApplicationBadgeState empty{};
    (void)empty.app_id.assign(app_id);
    return empty;
  }

  std::size_t enumerate_non_zero_badges(
      std::span<api::application::ApplicationBadgeState> out_badges) const noexcept {
    std::size_t written = 0U;
    for (const auto& badge : badges_) {
      if (!badge.app_id.empty() && badge.unread_count > 0U) {
        if (written >= out_badges.size()) {
          break;
        }
        out_badges[written++] = badge;
      }
    }
    return written;
  }

  [[nodiscard]] std::uint16_t total_unread_badge_sum() const noexcept {
    std::uint32_t total = 0U;
    for (const auto& badge : badges_) {
      if (!badge.app_id.empty()) {
        total += badge.unread_count;
      }
    }
    return static_cast<std::uint16_t>(total > 0xFFFFU ? 0xFFFFU : total);
  }

  [[nodiscard]] bool has_any_priority_direct_unread() const noexcept {
    for (const auto& badge : badges_) {
      if (!badge.app_id.empty() && badge.unread_count > 0U && badge.has_priority_direct_message) {
        return true;
      }
    }
    return false;
  }

  [[nodiscard]] coroutines::Task<foundation::Status> run_service_loop(
      api::ipc::ServiceDirectory& directory,
      api::ipc::EventBusClient& event_bus) noexcept;

 private:
  [[nodiscard]] ActiveNotificationSlot* allocate_or_evict_notification_slot(
      api::application::NotificationUrgency incoming_urgency) noexcept {
    for (auto& slot : notifications_) {
      if (!slot.occupied) {
        return &slot;
      }
    }
    // Evict the oldest slot whose urgency does not exceed `incoming_urgency`.
    ActiveNotificationSlot* victim = nullptr;
    for (auto& slot : notifications_) {
      if (static_cast<std::uint8_t>(slot.alert.urgency) <=
          static_cast<std::uint8_t>(incoming_urgency)) {
        if (victim == nullptr || slot.alert.created_at < victim->alert.created_at) {
          victim = &slot;
        }
      }
    }
    return victim;
  }

  [[nodiscard]] NotificationDispatchVerdict compute_dispatch_verdict(
      const api::application::Notification& alert,
      api::application::NotificationId assigned_id,
      bool was_coalesced,
      bool allow_audible_cue) const noexcept {
    NotificationDispatchVerdict verdict{};
    verdict.notification_id = assigned_id;
    verdict.coalesced_in_place = was_coalesced;
    verdict.total_system_unread_badges = total_unread_badge_sum();

    switch (alert.urgency) {
      case api::application::NotificationUrgency::SilentBadgeOnly:
        verdict.show_toast_banner = false;
        break;
      case api::application::NotificationUrgency::Normal:
        verdict.toast_priority = api::user_interface::ToastPriority::ChannelMessage;
        verdict.show_toast_banner = !quiet_mode_;
        break;
      case api::application::NotificationUrgency::PriorityDirectMessage:
        verdict.toast_priority = api::user_interface::ToastPriority::DirectMessage;
        verdict.show_toast_banner = !quiet_mode_;
        break;
      case api::application::NotificationUrgency::CriticalSystem:
        verdict.toast_priority = api::user_interface::ToastPriority::CriticalStorageOrPower;
        verdict.show_toast_banner = true;  // Always shown even in Game/Reader quiet mode!
        break;
    }

    if (!alert.collapse_key.empty()) {
      foundation::StaticString<64U> composite{};
      (void)composite.assign(alert.source_app_id.view());
      (void)composite.append_char(':');
      (void)composite.append(alert.collapse_key.view());
      verdict.toast_coalesce_hash =
          static_cast<std::uint32_t>(foundation::hash_fnv1a_64(composite.view()) & 0xFFFFFFFFULL);
      if (verdict.toast_coalesce_hash == 0U) {
        verdict.toast_coalesce_hash = 1U;
      }
    }

    (void)verdict.toast_visible_line.assign(alert.title.view());
    if (!alert.body_preview.empty() && verdict.toast_visible_line.size() + 3U < 79U) {
      (void)verdict.toast_visible_line.append(": ");
      (void)verdict.toast_visible_line.append(alert.body_preview.view());
    }
    (void)verdict.toast_locked_redacted_line.assign("Новое уведомление");
    if (screen_locked_ && alert.hide_preview_on_lock_screen &&
        alert.urgency != api::application::NotificationUrgency::CriticalSystem) {
      (void)verdict.toast_visible_line.assign(verdict.toast_locked_redacted_line.view());
    }

    if (allow_audible_cue && alert.led_or_tone_cue != api::application::NotificationCue::None &&
        alert.urgency != api::application::NotificationUrgency::SilentBadgeOnly) {
      const bool muted_by_silent =
          (active_profile_ == api::power::CommunicationProfile::Silent) &&
          (alert.urgency != api::application::NotificationUrgency::CriticalSystem);
      if (!muted_by_silent) {
        verdict.play_audible_cue = true;
        verdict.chime_kind = map_cue_to_chime(alert.led_or_tone_cue);
      }
    }
    return verdict;
  }

  [[nodiscard]] static constexpr api::media::AlertChimeKind map_cue_to_chime(
      api::application::NotificationCue cue) noexcept {
    switch (cue) {
      case api::application::NotificationCue::SubtleTick:
        return api::media::AlertChimeKind::TrackballStepTick;
      case api::application::NotificationCue::StandardChime:
        return api::media::AlertChimeKind::MailIncoming;
      case api::application::NotificationCue::DirectMessageDoubleBeep:
        return api::media::AlertChimeKind::TelegramMessage;
      case api::application::NotificationCue::MeshMorsePulse:
        return api::media::AlertChimeKind::LoRaDirectMessage;
      case api::application::NotificationCue::CriticalAlarm:
        return api::media::AlertChimeKind::BatteryLowWarning;
      case api::application::NotificationCue::None:
        return api::media::AlertChimeKind::TrackballStepTick;
    }
    return api::media::AlertChimeKind::TelegramMessage;
  }

  coroutines::CoroutineFramePool<128U, 32U, 256U, 16U, 512U, 8U> frame_pool_{};
  api::system::EventLoop event_loop_;

  api::power::CommunicationProfile active_profile_{api::power::CommunicationProfile::Normal};
  bool screen_locked_{false};
  bool quiet_mode_{false};

  std::array<ActiveNotificationSlot, kMaxActiveNotifications> notifications_{};
  std::uint64_t next_notification_id_{1ULL};
  std::array<api::application::ApplicationBadgeState, kMaxTrackedBadgeApps> badges_{};
};

}  // namespace gbx::environment::notification_center_service
