/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   ToastOverlay.hpp
 *
 * Transient non-blocking notification toast overlay with timed expiry.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Api/Graphics/ColorRgb565.hpp"
#include "gbx/Api/Graphics/Painter.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/TextMetrics.hpp"
#include "gbx/Api/UserInterface/ThemeTokens.hpp"
#include "gbx/Api/UserInterface/Widget.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::user_interface {

// Priority hierarchy from DESIGN_SYSTEM.md §6:
//   "приоритет от ошибки хранилища и питания к личным сообщениям, каналам и синхронизации"
enum class ToastPriority : std::uint8_t {
  BackgroundSync = 0U,
  ChannelMessage = 1U,
  DirectMessage = 2U,
  RadioProtocolHud = 3U,        // e.g. `"Switched to MeshCore EU868 — 84ms"`
  CriticalStorageOrPower = 4U,  // Shown even in Game / Reader quiet mode!
};

struct ToastBannerItem {
  ToastPriority priority{ToastPriority::DirectMessage};
  std::uint32_t coalesce_source_hash{0U};
  std::uint16_t coalesced_count{1U};
  foundation::StaticString<79U> message{};
  foundation::StaticString<31U> locked_redacted_message{};
  foundation::Deadline expires_at{foundation::Deadline::immediate()};
};

// Non-focus-stealing single-line notification & radio HUD banner docked directly above `SoftKeyBar`
// for up to 3 seconds (`DESIGN_SYSTEM.md` §6:
//   - "Показывать до 3 секунд одну строку над командами, без захвата фокуса."
//   - "Объединять события одного чата"
//   - "При блокировке скрыть отправителя, текст, код и вложения."
//   - "В игре и читалке оставить только счётчики, критическую ошибку показать явно.")
class ToastOverlay : public Widget {
 public:
  static constexpr std::size_t kMaxQueuedToasts = 6U;
  static constexpr foundation::Duration kDefaultDisplayDuration =
      foundation::Duration::from_milliseconds(3000);

  explicit ToastOverlay(WidgetId widget_id = WidgetId{41U}) noexcept
      : Widget(widget_id, WidgetKind::ToastOverlay, WidgetStateFlag::Enabled) {
    set_focusable(false);
    const ThemeTokens init_theme = ThemeTokens::night_obsidian_amber();
    const graphics::Rectangle ws = init_theme.geometry.workspace_bounds();
    const std::uint16_t th = init_theme.geometry.toast_banner_height_px;
    Widget::layout(
        graphics::Rectangle{ws.x, static_cast<std::int16_t>(ws.bottom() - th), ws.width, th},
        init_theme);
  }

  // Enqueues or coalesces a non-focus-stealing banner notification.
  void post_toast(ToastPriority priority, std::string_view text_utf8,
                  foundation::MonotonicTime now, std::uint32_t source_coalesce_key = 0U,
                  foundation::Duration duration = kDefaultDisplayDuration,
                  std::string_view redacted_when_locked = "Новое уведомление") noexcept {
    // Quiet mode (games & book reader): suppress non-critical banners (`DESIGN_SYSTEM.md` §6).
    if (quiet_mode_ && priority < ToastPriority::CriticalStorageOrPower) {
      return;
    }

    const foundation::Deadline expiry = foundation::Deadline::after(
        now, (duration <= kDefaultDisplayDuration) ? duration : kDefaultDisplayDuration);

    // Coalesce repeated notifications from the same chat/channel (`source_coalesce_key != 0`).
    if (source_coalesce_key != 0U) {
      for (std::size_t i = 0U; i < count_; ++i) {
        if (queue_[i].coalesce_source_hash == source_coalesce_key) {
          if (queue_[i].coalesced_count < 999U) {
            ++queue_[i].coalesced_count;
          }
          (void)queue_[i].message.assign(text_utf8);
          queue_[i].expires_at = expiry;
          if (static_cast<std::uint8_t>(priority) >
              static_cast<std::uint8_t>(queue_[i].priority)) {
            queue_[i].priority = priority;
          }
          sort_highest_priority_first();
          set_visible(true);
          invalidate();
          return;
        }
      }
    }

    if (count_ >= kMaxQueuedToasts) {
      // Evict lowest-priority tail slot if the incoming toast has at least equal priority.
      if (static_cast<std::uint8_t>(priority) <
          static_cast<std::uint8_t>(queue_[count_ - 1U].priority)) {
        return;
      }
      --count_;
    }

    ToastBannerItem& slot = queue_[count_++];
    slot.priority = priority;
    slot.coalesce_source_hash = source_coalesce_key;
    slot.coalesced_count = 1U;
    (void)slot.message.assign(text_utf8);
    (void)slot.locked_redacted_message.assign(redacted_when_locked);
    slot.expires_at = expiry;

    sort_highest_priority_first();
    set_visible(true);
    invalidate();
  }

  // Convenience helper for LoRa protocol switch HUD (`"Switched to MeshCore EU868 — 84ms"`).
  void post_radio_hud(std::string_view status_line, foundation::MonotonicTime now) noexcept {
    post_toast(ToastPriority::RadioProtocolHud, status_line, now, 0x52414449U,
               foundation::Duration::from_milliseconds(2500), status_line);
  }

  void set_screen_locked(bool locked) noexcept {
    if (screen_locked_ != locked) {
      screen_locked_ = locked;
      if (is_visible()) {
        invalidate();
      }
    }
  }

  void set_quiet_game_or_reader_mode(bool quiet) noexcept {
    quiet_mode_ = quiet;
    if (quiet_mode_) {
      std::size_t write_idx = 0U;
      for (std::size_t i = 0U; i < count_; ++i) {
        if (queue_[i].priority >= ToastPriority::CriticalStorageOrPower) {
          queue_[write_idx++] = queue_[i];
        }
      }
      count_ = write_idx;
      set_visible(count_ > 0U);
      invalidate();
    }
  }

  // Advances banner expirations; returns `true` if visibility or active banner changed.
  [[nodiscard]] bool expire_due(foundation::MonotonicTime now) noexcept {
    if (count_ == 0U) {
      return false;
    }
    std::size_t write_idx = 0U;
    bool changed = false;
    for (std::size_t i = 0U; i < count_; ++i) {
      if (queue_[i].expires_at.is_expired(now)) {
        changed = true;
      } else {
        if (write_idx != i) {
          queue_[write_idx] = queue_[i];
        }
        ++write_idx;
      }
    }
    count_ = write_idx;
    if (count_ == 0U && is_visible()) {
      set_visible(false);
      changed = true;
    } else if (changed) {
      invalidate();
    }
    return changed;
  }

  void dismiss_all() noexcept {
    count_ = 0U;
    set_visible(false);
    invalidate();
  }

  [[nodiscard]] bool has_active_toast() const noexcept { return count_ > 0U && is_visible(); }

  void paint(graphics::Painter& painter, const ThemeTokens& theme) noexcept override {
    if (!has_active_toast() || bounds().is_empty()) {
      return;
    }
    graphics::Painter::ScopedClip clip{painter, bounds()};
    if (!clip.is_visible()) {
      return;
    }

    const ToastBannerItem& active = queue_[0];
    const bool critical = (active.priority == ToastPriority::CriticalStorageOrPower);
    const graphics::ColorRgb565 bg =
        critical ? theme.colors.error_accent : theme.colors.chrome_background;
    const graphics::ColorRgb565 fg =
        critical ? graphics::colors::kWhite : theme.colors.chrome_text;

    painter.fill_rect(bounds(), bg);
    painter.draw_hline(bounds().origin(), bounds().width,
                       critical ? graphics::colors::kWhite : theme.colors.status_accent);

    graphics::Rectangle inner = bounds().inset(8, 1);
    if (active.coalesced_count > 1U && inner.width > 36U) {
      foundation::StaticString<11U> count_tag{};
      (void)count_tag.assign("(+");
      (void)count_tag.append_unsigned(active.coalesced_count);
      (void)count_tag.append_char(')');
      const graphics::Rectangle right_tag = inner.take_right(34U);
      (void)painter.draw_text_ellipsized(right_tag, theme.typography.bold, count_tag.view(),
                                         critical ? fg : theme.colors.status_accent,
                                         graphics::TextEllipsisMode::None,
                                         graphics::TextAlignment::Right);
    }

    // DESIGN_SYSTEM.md §6 privacy rule: redact sender, text, OTP code, and attachment while locked!
    const std::string_view shown_text =
        (screen_locked_ && !critical) ? active.locked_redacted_message.view()
                                      : active.message.view();
    (void)painter.draw_text_ellipsized(inner, theme.typography.bold, shown_text, fg);
  }

 private:
  void sort_highest_priority_first() noexcept {
    for (std::size_t i = 1U; i < count_; ++i) {
      ToastBannerItem key = queue_[i];
      std::size_t j = i;
      while (j > 0U && static_cast<std::uint8_t>(queue_[j - 1U].priority) <
                           static_cast<std::uint8_t>(key.priority)) {
        queue_[j] = queue_[j - 1U];
        --j;
      }
      queue_[j] = key;
    }
  }

  std::array<ToastBannerItem, kMaxQueuedToasts> queue_{};
  std::size_t count_{0U};
  bool screen_locked_{false};
  bool quiet_mode_{false};
};

}  // namespace gbx::api::user_interface
