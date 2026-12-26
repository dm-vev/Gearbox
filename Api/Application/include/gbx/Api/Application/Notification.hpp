/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiApplication
 * File:   Notification.hpp
 *
 * Layer 2 application lifecycle, manifest, settings, and runtime API header for notification.
 * Primary types: NotificationIdTag, NotificationUrgency, NotificationCue, Notification.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

#include "gbx/Api/Application/Intent.hpp"
#include "gbx/Api/Application/PackageManifest.hpp"
#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::application {

struct NotificationIdTag {};
using NotificationId = foundation::StrongId<NotificationIdTag, std::uint64_t>;

// Communicator alert urgency tiers controlling StatusBar badge aggregation, non-focus-stealing
// ToastOverlay banners, and profile-governed speaker/LED cues.
enum class NotificationUrgency : std::uint8_t {
  SilentBadgeOnly = 0U,        // Updates unread counter pill only (e.g. background RSS sync)
  Normal = 1U,                 // Standard mail / channel notification respecting active profile
  PriorityDirectMessage = 2U,  // Direct LoRa Mesh / Telegram message; highlighted unread indicator
  CriticalSystem = 3U,         // Critical battery, hardware fault, or security alert
};

// Hardware speaker / indicator cue requested alongside a notification (muted automatically when
// `CommunicationProfile::Silent` is active, except optional override on `CriticalSystem`).
enum class NotificationCue : std::uint8_t {
  None = 0U,
  SubtleTick = 1U,
  StandardChime = 2U,
  DirectMessageDoubleBeep = 3U,
  MeshMorsePulse = 4U,
  CriticalAlarm = 5U,
};

// Communicator alert descriptor with localized preview strings, thread-coalescing collapse key,
// optional quick-reply `Intent`, and lock-screen privacy redaction.
class Notification {
 public:
  static constexpr std::size_t kMaxAppIdBytes = 31U;
  static constexpr std::size_t kMaxCollapseKeyBytes = 31U;
  static constexpr std::size_t kMaxTitleBytes = 63U;
  static constexpr std::size_t kMaxBodyPreviewBytes = 159U;

  Notification() noexcept = default;

  Notification(const Notification&) = delete;
  Notification& operator=(const Notification&) = delete;
  Notification(Notification&&) noexcept = default;
  Notification& operator=(Notification&&) noexcept = default;
  ~Notification() noexcept = default;

  NotificationId id{};
  NotificationUrgency urgency{NotificationUrgency::Normal};
  foundation::StaticString<kMaxAppIdBytes> source_app_id{};
  foundation::StaticString<kMaxCollapseKeyBytes> collapse_key{};
  foundation::StaticString<kMaxTitleBytes> title{};
  foundation::StaticString<kMaxBodyPreviewBytes> body_preview{};
  foundation::Optional<Intent> open_intent{};
  foundation::Optional<Intent> reply_intent{};
  NotificationCue led_or_tone_cue{NotificationCue::StandardChime};
  bool hide_preview_on_lock_screen{false};
  foundation::MonotonicTime created_at{};

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (!is_valid_app_identifier(source_app_id.view())) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (title.empty() && urgency != NotificationUrgency::SilentBadgeOnly) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (static_cast<std::uint8_t>(urgency) >
        static_cast<std::uint8_t>(NotificationUrgency::CriticalSystem)) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (static_cast<std::uint8_t>(led_or_tone_cue) >
        static_cast<std::uint8_t>(NotificationCue::CriticalAlarm)) {
      return foundation::StatusCode::InvalidArgument;
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    (void)writer.write_u64(id.raw());
    (void)writer.write_u8(static_cast<std::uint8_t>(urgency));
    (void)writer.write_string(source_app_id.view());
    (void)writer.write_string(collapse_key.view());
    (void)writer.write_string(title.view());
    (void)writer.write_string(body_preview.view());
    (void)writer.write_u8(static_cast<std::uint8_t>(led_or_tone_cue));
    (void)writer.write_bool(hide_preview_on_lock_screen);
    (void)writer.write_monotonic_time(created_at);

    (void)writer.write_bool(open_intent.has_value());
    if (open_intent.has_value()) {
      const foundation::Status st = open_intent.value().encode(writer);
      if (!st.is_ok()) {
        return st;
      }
    }

    (void)writer.write_bool(reply_intent.has_value());
    if (reply_intent.has_value()) {
      const foundation::Status st = reply_intent.value().encode(writer);
      if (!st.is_ok()) {
        return st;
      }
    }
    return writer.status();
  }

  [[nodiscard]] static foundation::Expected<Notification> decode(
      ipc::MessageReader& reader) noexcept {
    const auto raw_id = reader.read_u64();
    const auto raw_urg = reader.read_u8();
    const auto app_sv = reader.read_string(kMaxAppIdBytes);
    const auto col_sv = reader.read_string(kMaxCollapseKeyBytes);
    const auto ttl_sv = reader.read_string(kMaxTitleBytes);
    const auto bdy_sv = reader.read_string(kMaxBodyPreviewBytes);
    const auto raw_cue = reader.read_u8();
    const auto hide_lck = reader.read_bool();
    const auto ts = reader.read_monotonic_time();
    const auto has_open = reader.read_bool();

    if (!raw_id.has_value() || !raw_urg.has_value() || !app_sv.has_value() ||
        !col_sv.has_value() || !ttl_sv.has_value() || !bdy_sv.has_value() ||
        !raw_cue.has_value() || !hide_lck.has_value() || !ts.has_value() ||
        !has_open.has_value()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }

    Notification out{};
    out.id = NotificationId{raw_id.value()};
    out.urgency = static_cast<NotificationUrgency>(raw_urg.value());
    (void)out.source_app_id.assign(app_sv.value());
    (void)out.collapse_key.assign(col_sv.value());
    (void)out.title.assign(ttl_sv.value());
    (void)out.body_preview.assign(bdy_sv.value());
    out.led_or_tone_cue = static_cast<NotificationCue>(raw_cue.value());
    out.hide_preview_on_lock_screen = hide_lck.value();
    out.created_at = ts.value();

    if (has_open.value()) {
      auto decoded_open = Intent::decode(reader);
      if (!decoded_open.has_value()) {
        return foundation::unexpected(decoded_open.error());
      }
      out.open_intent.emplace(std::move(decoded_open).value());
    }

    const auto has_reply = reader.read_bool();
    if (!has_reply.has_value()) {
      return foundation::unexpected(has_reply.error());
    }
    if (has_reply.value()) {
      auto decoded_reply = Intent::decode(reader);
      if (!decoded_reply.has_value()) {
        return foundation::unexpected(decoded_reply.error());
      }
      out.reply_intent.emplace(std::move(decoded_reply).value());
    }

    const foundation::Status valid_st = out.validate();
    if (!valid_st.is_ok()) {
      return foundation::unexpected(valid_st);
    }
    return out;
  }
};

// Fluent builder constructing validated communicator `Notification` alerts.
class NotificationBuilder {
 public:
  explicit NotificationBuilder(std::string_view sender_app_id) noexcept {
    if (!alert_.source_app_id.assign(sender_app_id) ||
        alert_.source_app_id.size() != sender_app_id.size()) {
      fail(foundation::StatusCode::InvalidArgument);
    }
  }

  NotificationBuilder& with_urgency(NotificationUrgency tier) noexcept {
    alert_.urgency = tier;
    return *this;
  }

  NotificationBuilder& with_collapse_key(std::string_view key_tag) noexcept {
    if (!alert_.collapse_key.assign(key_tag) || alert_.collapse_key.size() != key_tag.size()) {
      fail(foundation::StatusCode::BufferTooSmall);
    }
    return *this;
  }

  NotificationBuilder& with_title(std::string_view title_utf8) noexcept {
    if (!alert_.title.assign(title_utf8) || alert_.title.size() != title_utf8.size()) {
      fail(foundation::StatusCode::BufferTooSmall);
    }
    return *this;
  }

  NotificationBuilder& with_body_preview(std::string_view preview_utf8) noexcept {
    if (!alert_.body_preview.assign(preview_utf8)) {
      fail(foundation::StatusCode::BufferTooSmall);
    }
    return *this;
  }

  NotificationBuilder& with_open_intent(Intent&& action_intent) noexcept {
    alert_.open_intent.emplace(std::move(action_intent));
    return *this;
  }

  NotificationBuilder& with_reply_intent(Intent&& quick_reply_intent) noexcept {
    alert_.reply_intent.emplace(std::move(quick_reply_intent));
    return *this;
  }

  NotificationBuilder& with_cue(NotificationCue cue_kind) noexcept {
    alert_.led_or_tone_cue = cue_kind;
    return *this;
  }

  NotificationBuilder& with_lock_screen_redaction(bool hide_preview = true) noexcept {
    alert_.hide_preview_on_lock_screen = hide_preview;
    return *this;
  }

  [[nodiscard]] foundation::Expected<Notification> build() noexcept {
    if (!sticky_error_.is_ok()) {
      return foundation::unexpected(sticky_error_);
    }
    const foundation::Status valid_st = alert_.validate();
    if (!valid_st.is_ok()) {
      return foundation::unexpected(valid_st);
    }
    return std::move(alert_);
  }

 private:
  void fail(foundation::StatusCode code) noexcept {
    if (sticky_error_.is_ok()) {
      sticky_error_ = foundation::Status{code};
    }
  }

  Notification alert_{};
  foundation::Status sticky_error_{foundation::Status::ok()};
};

}  // namespace gbx::api::application
