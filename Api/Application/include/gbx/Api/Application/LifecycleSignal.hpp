/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiApplication
 * File:   LifecycleSignal.hpp
 *
 * Layer 2 application lifecycle, manifest, settings, and runtime API header for lifecycle signal.
 * Primary types: LifecycleSignalKind, ActivatedForegroundSignal, MovedToBackgroundSignal, SaveCheckpointBeforeSuspendSignal.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <compare>
#include <cstdint>
#include <string_view>

#include "gbx/Api/Application/LocaleCatalog.hpp"
#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/Power/CommunicationProfile.hpp"
#include "gbx/Api/UserInterface/ThemeTokens.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Foundation/Variant.hpp"

namespace gbx::api::application {

// Structured OS application lifecycle events delivered by the Environment Application Supervisor.
enum class LifecycleSignalKind : std::uint8_t {
  ActivatedForeground = 0U,
  MovedToBackground = 1U,
  SaveCheckpointBeforeSuspend = 2U,
  MemoryPressureTrimCaches = 3U,
  ThemeChanged = 4U,
  LocaleChanged = 5U,
  CommunicationProfileChanged = 6U,
  GracefulQuitRequested = 7U,
};

[[nodiscard]] constexpr std::string_view lifecycle_signal_name(
    LifecycleSignalKind signal_kind) noexcept {
  switch (signal_kind) {
    case LifecycleSignalKind::ActivatedForeground:
      return "ActivatedForeground";
    case LifecycleSignalKind::MovedToBackground:
      return "MovedToBackground";
    case LifecycleSignalKind::SaveCheckpointBeforeSuspend:
      return "SaveCheckpointBeforeSuspend";
    case LifecycleSignalKind::MemoryPressureTrimCaches:
      return "MemoryPressureTrimCaches";
    case LifecycleSignalKind::ThemeChanged:
      return "ThemeChanged";
    case LifecycleSignalKind::LocaleChanged:
      return "LocaleChanged";
    case LifecycleSignalKind::CommunicationProfileChanged:
      return "CommunicationProfileChanged";
    case LifecycleSignalKind::GracefulQuitRequested:
      return "GracefulQuitRequested";
  }
  return "Unknown";
}

struct ActivatedForegroundSignal {
  bool restored_from_checkpoint{false};
  std::uint64_t focus_generation{1ULL};
};

struct MovedToBackgroundSignal {
  bool display_entering_sleep{false};
  bool another_app_focused{true};
};

struct SaveCheckpointBeforeSuspendSignal {
  std::uint64_t suspend_token{0ULL};
  std::uint32_t max_checkpoint_bytes{256U * 1024U};
  foundation::Deadline completion_deadline{foundation::Deadline::infinite()};
};

struct MemoryPressureTrimCachesSignal {
  std::uint8_t severity_1_to_3{1U};
  std::uint32_t suggested_reclaim_bytes{0U};
};

struct ThemeChangedSignal {
  user_interface::ThemeVariant active_theme{user_interface::ThemeVariant::NightObsidianAmber};
};

struct LocaleChangedSignal {
  LocaleId active_locale{LocaleId::English};
  bool use_24_hour_clock{true};
};

struct CommunicationProfileChangedSignal {
  power::CommunicationProfile previous_profile{power::CommunicationProfile::Normal};
  power::CommunicationProfile active_profile{power::CommunicationProfile::Normal};
};

struct GracefulQuitRequestedSignal {
  bool system_shutting_down{false};
  bool package_upgrading{false};
  bool save_checkpoint_before_exit{false};
  foundation::Deadline exit_deadline{foundation::Deadline::infinite()};
};

using LifecycleSignalPayload = foundation::Variant<
    ActivatedForegroundSignal,
    MovedToBackgroundSignal,
    SaveCheckpointBeforeSuspendSignal,
    MemoryPressureTrimCachesSignal,
    ThemeChangedSignal,
    LocaleChangedSignal,
    CommunicationProfileChangedSignal,
    GracefulQuitRequestedSignal>;

// Self-contained tagged lifecycle event with deterministic binary IPC serialization.
class LifecycleSignal {
 public:
  LifecycleSignal() noexcept = default;

  LifecycleSignal(LifecycleSignalKind signal_kind, LifecycleSignalPayload signal_payload,
                  std::uint64_t sequence = 0ULL,
                  foundation::MonotonicTime sent_at = {}) noexcept
      : kind_(signal_kind),
        sequence_number_(sequence),
        timestamp_(sent_at),
        payload_(signal_payload) {}

  [[nodiscard]] static LifecycleSignal activated_foreground(
      bool restored_from_checkpoint = false, std::uint64_t focus_generation = 1ULL,
      std::uint64_t sequence = 0ULL, foundation::MonotonicTime sent_at = {}) noexcept {
    return LifecycleSignal{
        LifecycleSignalKind::ActivatedForeground,
        LifecycleSignalPayload{ActivatedForegroundSignal{restored_from_checkpoint, focus_generation}},
        sequence,
        sent_at,
    };
  }

  [[nodiscard]] static LifecycleSignal moved_to_background(
      bool display_entering_sleep = false, bool another_app_focused = true,
      std::uint64_t sequence = 0ULL, foundation::MonotonicTime sent_at = {}) noexcept {
    return LifecycleSignal{
        LifecycleSignalKind::MovedToBackground,
        LifecycleSignalPayload{
            MovedToBackgroundSignal{display_entering_sleep, another_app_focused}},
        sequence,
        sent_at,
    };
  }

  [[nodiscard]] static LifecycleSignal save_checkpoint_before_suspend(
      std::uint64_t suspend_token, std::uint32_t max_checkpoint_bytes,
      foundation::Deadline completion_deadline, std::uint64_t sequence = 0ULL,
      foundation::MonotonicTime sent_at = {}) noexcept {
    return LifecycleSignal{
        LifecycleSignalKind::SaveCheckpointBeforeSuspend,
        LifecycleSignalPayload{SaveCheckpointBeforeSuspendSignal{
            suspend_token, max_checkpoint_bytes, completion_deadline}},
        sequence,
        sent_at,
    };
  }

  [[nodiscard]] static LifecycleSignal memory_pressure_trim_caches(
      std::uint8_t severity_1_to_3, std::uint32_t suggested_reclaim_bytes = 0U,
      std::uint64_t sequence = 0ULL, foundation::MonotonicTime sent_at = {}) noexcept {
    return LifecycleSignal{
        LifecycleSignalKind::MemoryPressureTrimCaches,
        LifecycleSignalPayload{
            MemoryPressureTrimCachesSignal{severity_1_to_3, suggested_reclaim_bytes}},
        sequence,
        sent_at,
    };
  }

  [[nodiscard]] static LifecycleSignal theme_changed(
      user_interface::ThemeVariant active_theme, std::uint64_t sequence = 0ULL,
      foundation::MonotonicTime sent_at = {}) noexcept {
    return LifecycleSignal{
        LifecycleSignalKind::ThemeChanged,
        LifecycleSignalPayload{ThemeChangedSignal{active_theme}},
        sequence,
        sent_at,
    };
  }

  [[nodiscard]] static LifecycleSignal locale_changed(
      LocaleId active_locale, bool use_24_hour_clock = true, std::uint64_t sequence = 0ULL,
      foundation::MonotonicTime sent_at = {}) noexcept {
    return LifecycleSignal{
        LifecycleSignalKind::LocaleChanged,
        LifecycleSignalPayload{LocaleChangedSignal{active_locale, use_24_hour_clock}},
        sequence,
        sent_at,
    };
  }

  [[nodiscard]] static LifecycleSignal communication_profile_changed(
      power::CommunicationProfile previous_profile, power::CommunicationProfile active_profile,
      std::uint64_t sequence = 0ULL, foundation::MonotonicTime sent_at = {}) noexcept {
    return LifecycleSignal{
        LifecycleSignalKind::CommunicationProfileChanged,
        LifecycleSignalPayload{
            CommunicationProfileChangedSignal{previous_profile, active_profile}},
        sequence,
        sent_at,
    };
  }

  [[nodiscard]] static LifecycleSignal graceful_quit_requested(
      bool system_shutting_down = false, bool package_upgrading = false,
      bool save_checkpoint_before_exit = false,
      foundation::Deadline exit_deadline = foundation::Deadline::infinite(),
      std::uint64_t sequence = 0ULL, foundation::MonotonicTime sent_at = {}) noexcept {
    return LifecycleSignal{
        LifecycleSignalKind::GracefulQuitRequested,
        LifecycleSignalPayload{GracefulQuitRequestedSignal{
            system_shutting_down, package_upgrading, save_checkpoint_before_exit, exit_deadline}},
        sequence,
        sent_at,
    };
  }

  [[nodiscard]] LifecycleSignalKind kind() const noexcept { return kind_; }
  [[nodiscard]] std::uint64_t sequence_number() const noexcept { return sequence_number_; }
  [[nodiscard]] foundation::MonotonicTime timestamp() const noexcept { return timestamp_; }
  [[nodiscard]] const LifecycleSignalPayload& payload() const noexcept { return payload_; }

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    (void)writer.write_u8(static_cast<std::uint8_t>(kind_));
    (void)writer.write_u64(sequence_number_);
    (void)writer.write_monotonic_time(timestamp_);
    payload_.visit([&writer](const auto& item) noexcept {
      using ItemType = std::decay_t<decltype(item)>;
      if constexpr (std::is_same_v<ItemType, ActivatedForegroundSignal>) {
        (void)writer.write_bool(item.restored_from_checkpoint);
        (void)writer.write_u64(item.focus_generation);
      } else if constexpr (std::is_same_v<ItemType, MovedToBackgroundSignal>) {
        (void)writer.write_bool(item.display_entering_sleep);
        (void)writer.write_bool(item.another_app_focused);
      } else if constexpr (std::is_same_v<ItemType, SaveCheckpointBeforeSuspendSignal>) {
        (void)writer.write_u64(item.suspend_token);
        (void)writer.write_u32(item.max_checkpoint_bytes);
        (void)writer.write_u64(item.completion_deadline.absolute_nanoseconds());
      } else if constexpr (std::is_same_v<ItemType, MemoryPressureTrimCachesSignal>) {
        (void)writer.write_u8(item.severity_1_to_3);
        (void)writer.write_u32(item.suggested_reclaim_bytes);
      } else if constexpr (std::is_same_v<ItemType, ThemeChangedSignal>) {
        (void)writer.write_u8(static_cast<std::uint8_t>(item.active_theme));
      } else if constexpr (std::is_same_v<ItemType, LocaleChangedSignal>) {
        (void)writer.write_u8(static_cast<std::uint8_t>(item.active_locale));
        (void)writer.write_bool(item.use_24_hour_clock);
      } else if constexpr (std::is_same_v<ItemType, CommunicationProfileChangedSignal>) {
        (void)writer.write_u8(static_cast<std::uint8_t>(item.previous_profile));
        (void)writer.write_u8(static_cast<std::uint8_t>(item.active_profile));
      } else if constexpr (std::is_same_v<ItemType, GracefulQuitRequestedSignal>) {
        (void)writer.write_bool(item.system_shutting_down);
        (void)writer.write_bool(item.package_upgrading);
        (void)writer.write_bool(item.save_checkpoint_before_exit);
        (void)writer.write_u64(item.exit_deadline.absolute_nanoseconds());
      }
    });
    return writer.status();
  }

  [[nodiscard]] static foundation::Expected<LifecycleSignal> decode(
      ipc::MessageReader& reader) noexcept {
    const auto raw_kind = reader.read_u8();
    const auto seq = reader.read_u64();
    const auto ts = reader.read_monotonic_time();
    if (!raw_kind.has_value() || !seq.has_value() || !ts.has_value()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }

    const auto decoded_kind = static_cast<LifecycleSignalKind>(raw_kind.value());
    switch (decoded_kind) {
      case LifecycleSignalKind::ActivatedForeground: {
        const auto rest = reader.read_bool();
        const auto gen = reader.read_u64();
        if (!rest.has_value() || !gen.has_value()) {
          return foundation::unexpected(
              foundation::Status{foundation::StatusCode::MalformedPayload});
        }
        return activated_foreground(rest.value(), gen.value(), seq.value(), ts.value());
      }
      case LifecycleSignalKind::MovedToBackground: {
        const auto slp = reader.read_bool();
        const auto foc = reader.read_bool();
        if (!slp.has_value() || !foc.has_value()) {
          return foundation::unexpected(
              foundation::Status{foundation::StatusCode::MalformedPayload});
        }
        return moved_to_background(slp.value(), foc.value(), seq.value(), ts.value());
      }
      case LifecycleSignalKind::SaveCheckpointBeforeSuspend: {
        const auto tok = reader.read_u64();
        const auto max_b = reader.read_u32();
        const auto dl = reader.read_u64();
        if (!tok.has_value() || !max_b.has_value() || !dl.has_value()) {
          return foundation::unexpected(
              foundation::Status{foundation::StatusCode::MalformedPayload});
        }
        return save_checkpoint_before_suspend(tok.value(), max_b.value(),
                                              foundation::Deadline{dl.value()}, seq.value(),
                                              ts.value());
      }
      case LifecycleSignalKind::MemoryPressureTrimCaches: {
        const auto sev = reader.read_u8();
        const auto rec = reader.read_u32();
        if (!sev.has_value() || !rec.has_value()) {
          return foundation::unexpected(
              foundation::Status{foundation::StatusCode::MalformedPayload});
        }
        return memory_pressure_trim_caches(sev.value(), rec.value(), seq.value(), ts.value());
      }
      case LifecycleSignalKind::ThemeChanged: {
        const auto thm = reader.read_u8();
        if (!thm.has_value() || thm.value() > 2U) {
          return foundation::unexpected(
              foundation::Status{foundation::StatusCode::MalformedPayload});
        }
        return theme_changed(static_cast<user_interface::ThemeVariant>(thm.value()), seq.value(),
                             ts.value());
      }
      case LifecycleSignalKind::LocaleChanged: {
        const auto loc = reader.read_u8();
        const auto c24 = reader.read_bool();
        if (!loc.has_value() || !c24.has_value() || loc.value() > 1U) {
          return foundation::unexpected(
              foundation::Status{foundation::StatusCode::MalformedPayload});
        }
        return locale_changed(static_cast<LocaleId>(loc.value()), c24.value(), seq.value(),
                              ts.value());
      }
      case LifecycleSignalKind::CommunicationProfileChanged: {
        const auto prv = reader.read_u8();
        const auto act = reader.read_u8();
        if (!prv.has_value() || !act.has_value() ||
            !power::is_valid_communication_profile(prv.value()) ||
            !power::is_valid_communication_profile(act.value())) {
          return foundation::unexpected(
              foundation::Status{foundation::StatusCode::MalformedPayload});
        }
        return communication_profile_changed(
            static_cast<power::CommunicationProfile>(prv.value()),
            static_cast<power::CommunicationProfile>(act.value()), seq.value(), ts.value());
      }
      case LifecycleSignalKind::GracefulQuitRequested: {
        const auto shut = reader.read_bool();
        const auto upg = reader.read_bool();
        const auto chk = reader.read_bool();
        const auto dl = reader.read_u64();
        if (!shut.has_value() || !upg.has_value() || !chk.has_value() || !dl.has_value()) {
          return foundation::unexpected(
              foundation::Status{foundation::StatusCode::MalformedPayload});
        }
        return graceful_quit_requested(shut.value(), upg.value(), chk.value(),
                                       foundation::Deadline{dl.value()}, seq.value(), ts.value());
      }
    }
    return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
  }

 private:
  LifecycleSignalKind kind_{LifecycleSignalKind::ActivatedForeground};
  std::uint64_t sequence_number_{0ULL};
  foundation::MonotonicTime timestamp_{};
  LifecycleSignalPayload payload_{ActivatedForegroundSignal{}};
};

}  // namespace gbx::api::application
