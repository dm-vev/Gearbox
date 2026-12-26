/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   StatusBarModel.hpp
 *
 * State model for top status bar indicators, clock, radio, and battery telemetry.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <cstdint>
#include <string_view>

#include "gbx/Api/Graphics/ColorRgb565.hpp"
#include "gbx/Api/Graphics/Painter.hpp"
#include "gbx/Api/Graphics/Point.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Size.hpp"
#include "gbx/Api/Graphics/TextMetrics.hpp"
#include "gbx/Api/Input/KeyModifiers.hpp"
#include "gbx/Api/Input/KeyboardLayout.hpp"
#include "gbx/Api/Input/TouchEvent.hpp"
#include "gbx/Api/UserInterface/LayoutConstraints.hpp"
#include "gbx/Api/UserInterface/ThemeTokens.hpp"
#include "gbx/Api/UserInterface/Widget.hpp"
#include "gbx/Foundation/Function.hpp"
#include "gbx/Foundation/StaticString.hpp"

namespace gbx::api::user_interface {

// Nokia-inspired communicator operating profiles from PRODUCT_VISION.md §5 & DESIGN_SYSTEM.md §6.
enum class CommunicatorProfile : std::uint8_t {
  Normal = 0U,    // Обычный
  Silent = 1U,    // Тихий
  Outdoor = 2U,   // Улица
  Eco = 3U,       // Эко
  Airplane = 4U,  // В самолёте
};

enum class ActiveLoraProtocol : std::uint8_t {
  Off = 0U,
  MeshCore = 1U,    // "MC" pill
  Meshtastic = 2U,  // "MT" pill
};

enum class WifiBurstState : std::uint8_t {
  Sleeping = 0U,
  Connecting = 1U,
  Connected = 2U,
  SyncingBurst = 3U,
  DisconnectedError = 4U,  // Crossed-out Wi-Fi indicator per DESIGN_SYSTEM.md §6
};

enum class GpsFixState : std::uint8_t {
  Off = 0U,
  Searching = 1U,
  LastKnownStale = 2U,
  Fix3D = 3U,
  RecordingTrack = 4U,
};

// Complete state snapshot for the 18px stationary communicator top bar (`0, 0, 320, 18`).
struct StatusBarSnapshot {
  // Slot 0 (`x=0..59`): LoRa protocol pill + RSSI bars (`?` if measurement stale)
  ActiveLoraProtocol lora_protocol{ActiveLoraProtocol::MeshCore};
  std::uint8_t lora_rssi_bars_0_to_4{3U};
  bool lora_signal_stale{false};

  // Slot 1 (`x=60..83`): Wi-Fi burst state + optional GPS fix dot
  WifiBurstState wifi_state{WifiBurstState::Sleeping};
  GpsFixState gps_state{GpsFixState::Off};

  // Slot 2 (`x=84..169`): Nokia profile + unread Mail/Telegram/Mesh aggregate counter
  CommunicatorProfile profile{CommunicatorProfile::Normal};
  std::uint16_t unread_mesh{0U};
  std::uint16_t unread_telegram{0U};
  std::uint16_t unread_mail{0U};

  // Slot 3 (`x=170..205`): Active input layout (`EN` / `RU`) & sticky modifier (`ALT` / `SYM`)
  input::KeyboardLayoutId keyboard_layout{input::KeyboardLayoutId::EnglishQwerty};
  input::KeyModifiers active_modifiers{};

  // Slot 4 (`x=206..246`): Minute-precision clock `HH:MM` or Home outbox queue `↑N`
  std::uint8_t clock_hour_24{12U};
  std::uint8_t clock_minute{0U};
  std::uint16_t outbox_pending_count{0U};
  bool prefer_outbox_counter_slot{false};

  // Slot 5 (`x=247..319`): Battery percentage, charging bolt `+`, low warning `!`
  std::uint8_t battery_percent{100U};
  bool battery_charging{false};
  bool battery_low_warning{false};

  [[nodiscard]] constexpr std::uint32_t total_unread() const noexcept {
    return static_cast<std::uint32_t>(unread_mesh) + static_cast<std::uint32_t>(unread_telegram) +
           static_cast<std::uint32_t>(unread_mail);
  }

  [[nodiscard]] constexpr bool operator==(const StatusBarSnapshot&) const noexcept = default;
};

// Persistent 18px top status bar widget implementing DESIGN_SYSTEM.md §2, §6, and §8:
// stationary pixel slots with fine-grained per-slot dirty rectangle invalidation so changing battery
// percentage or toggling `EN`/`RU` never repaints the entire 320px bar.
class StatusBarModel : public Widget {
 public:
  // Exact horizontal slot boundaries from DESIGN_SYSTEM.md §6.
  static constexpr graphics::Rectangle kSlotLora{0, 0, 60U, 18U};
  static constexpr graphics::Rectangle kSlotWifi{60, 0, 24U, 18U};
  static constexpr graphics::Rectangle kSlotProfile{84, 0, 86U, 18U};
  static constexpr graphics::Rectangle kSlotLayout{170, 0, 36U, 18U};
  static constexpr graphics::Rectangle kSlotClockOrQueue{206, 0, 41U, 18U};
  static constexpr graphics::Rectangle kSlotBattery{247, 0, 73U, 18U};

  using ProfileTapCallback = foundation::InlineFunction<void(), 24U>;

  explicit StatusBarModel(WidgetId widget_id = WidgetId{2U}) noexcept
      : Widget(widget_id, WidgetKind::StatusBar) {
    const ThemeTokens init_theme = ThemeTokens::night_obsidian_amber();
    Widget::layout(init_theme.geometry.status_bar_bounds(), init_theme);
  }

  [[nodiscard]] const StatusBarSnapshot& snapshot() const noexcept { return state_; }

  void set_on_profile_tapped(ProfileTapCallback callback) noexcept {
    on_profile_tap_ = std::move(callback);
  }

  // Updates snapshot and invalidates ONLY the stationary slot rectangles whose contents changed
  // (DESIGN_SYSTEM.md §8: "при изменении заряда только его слот").
  void update_snapshot(const StatusBarSnapshot& next) noexcept {
    const std::int16_t oy = bounds().y;
    const std::uint16_t h = bounds().height;

    if (state_.lora_protocol != next.lora_protocol ||
        state_.lora_rssi_bars_0_to_4 != next.lora_rssi_bars_0_to_4 ||
        state_.lora_signal_stale != next.lora_signal_stale) {
      invalidate_subrect(graphics::Rectangle{kSlotLora.x, oy, kSlotLora.width, h});
    }
    if (state_.wifi_state != next.wifi_state || state_.gps_state != next.gps_state) {
      invalidate_subrect(graphics::Rectangle{kSlotWifi.x, oy, kSlotWifi.width, h});
    }
    if (state_.profile != next.profile || state_.total_unread() != next.total_unread()) {
      invalidate_subrect(graphics::Rectangle{kSlotProfile.x, oy, kSlotProfile.width, h});
    }
    if (state_.keyboard_layout != next.keyboard_layout ||
        state_.active_modifiers != next.active_modifiers) {
      invalidate_subrect(graphics::Rectangle{kSlotLayout.x, oy, kSlotLayout.width, h});
    }
    if (state_.clock_hour_24 != next.clock_hour_24 || state_.clock_minute != next.clock_minute ||
        state_.outbox_pending_count != next.outbox_pending_count ||
        state_.prefer_outbox_counter_slot != next.prefer_outbox_counter_slot) {
      invalidate_subrect(
          graphics::Rectangle{kSlotClockOrQueue.x, oy, kSlotClockOrQueue.width, h});
    }
    if (state_.battery_percent != next.battery_percent ||
        state_.battery_charging != next.battery_charging ||
        state_.battery_low_warning != next.battery_low_warning) {
      invalidate_subrect(graphics::Rectangle{kSlotBattery.x, oy, kSlotBattery.width, h});
    }
    state_ = next;
  }

  void set_keyboard_indicator(input::KeyboardLayoutId layout_id,
                              input::KeyModifiers modifiers = {}) noexcept {
    StatusBarSnapshot copy = state_;
    copy.keyboard_layout = layout_id;
    copy.active_modifiers = modifiers;
    update_snapshot(copy);
  }

  [[nodiscard]] static constexpr std::string_view profile_label(
      CommunicatorProfile prof) noexcept {
    switch (prof) {
      case CommunicatorProfile::Normal: return "Обычный";
      case CommunicatorProfile::Silent: return "Тихий";
      case CommunicatorProfile::Outdoor: return "Улица";
      case CommunicatorProfile::Eco: return "Эко";
      case CommunicatorProfile::Airplane: return "Полёт";
    }
    return "Обычный";
  }

  [[nodiscard]] graphics::Size measure(BoxConstraints constraints,
                                       const ThemeTokens& theme) noexcept override {
    return constraints.constrain(
        graphics::Size{ChromeGeometryTokens::kDisplayWidthPx, theme.geometry.status_bar_height_px});
  }

  void paint(graphics::Painter& painter, const ThemeTokens& theme) noexcept override {
    if (!is_visible() || bounds().is_empty()) {
      return;
    }
    graphics::Painter::ScopedClip clip{painter, bounds()};
    if (!clip.is_visible()) {
      return;
    }

    painter.fill_rect(bounds(), theme.colors.chrome_background);
    // Bottom 1px light edge per DESIGN_SYSTEM.md §2 ("Статус: Одна строка, нижняя светлая грань").
    painter.draw_hline(
        graphics::Point{bounds().x, static_cast<std::int16_t>(bounds().bottom() - 1)},
        bounds().width, theme.colors.chrome_border);

    const std::int16_t top_y = bounds().y;
    const std::uint16_t bar_h = static_cast<std::uint16_t>(
        (bounds().height > 1U) ? (bounds().height - 1U) : bounds().height);

    // 1. LoRa slot (`x=0..59`)
    paint_lora_slot(painter, theme, graphics::Rectangle{0, top_y, 60U, bar_h});
    // 2. Wi-Fi & GPS slot (`x=60..83`)
    paint_wifi_slot(painter, theme, graphics::Rectangle{60, top_y, 24U, bar_h});
    // 3. Profile & unread pill (`x=84..169`)
    paint_profile_slot(painter, theme, graphics::Rectangle{84, top_y, 86U, bar_h});
    // 4. Layout / modifier indicator (`x=170..205`)
    paint_layout_slot(painter, theme, graphics::Rectangle{170, top_y, 36U, bar_h});
    // 5. Clock or outbox queue (`x=206..246`)
    paint_clock_slot(painter, theme, graphics::Rectangle{206, top_y, 41U, bar_h});
    // 6. Battery (`x=247..319`)
    paint_battery_slot(painter, theme, graphics::Rectangle{247, top_y, 73U, bar_h});
  }

  // DESIGN_SYSTEM.md §6: tapping the left half of the status bar opens the Nokia profile selector
  // (validated with `Began` origin and `<= 7 px` touch-slop drift per DESIGN_SYSTEM.md §5).
  [[nodiscard]] EventOutcome on_touch_event(const input::TouchEvent& event) noexcept override {
    if (!is_visible() || !is_enabled() || event.woke_from_sleep) {
      tap_tracker_.reset();
      return EventOutcome::Ignored;
    }
    const std::uint16_t profile_zone_w =
        (bounds().width > static_cast<std::uint16_t>(kSlotLayout.x))
            ? static_cast<std::uint16_t>(kSlotLayout.x)
            : bounds().width;
    const graphics::Rectangle profile_hit_zone{bounds().x, bounds().y, profile_zone_w,
                                               bounds().height};
    bool tracking = false;
    const auto tap_pt = tap_tracker_.feed(event, profile_hit_zone, &tracking);
    if (tap_pt.has_value()) {
      if (on_profile_tap_) {
        on_profile_tap_();
      }
      return EventOutcome::HandledNeedsRepaint;
    }
    return tracking ? EventOutcome::Handled : EventOutcome::Ignored;
  }

 private:
  void paint_lora_slot(graphics::Painter& painter, const ThemeTokens& theme,
                       graphics::Rectangle slot) const noexcept {
    if (!slot.intersects(painter.current_clip())) {
      return;
    }
    if (state_.lora_protocol == ActiveLoraProtocol::Off ||
        state_.profile == CommunicatorProfile::Airplane) {
      (void)painter.draw_text_ellipsized(slot.inset(3, 0), theme.typography.regular, "LoRa-",
                                         theme.colors.text_disabled);
      return;
    }
    const bool is_mc = (state_.lora_protocol == ActiveLoraProtocol::MeshCore);
    const graphics::Rectangle pill{static_cast<std::int16_t>(slot.x + 2),
                                   static_cast<std::int16_t>(slot.y + 2), 20U,
                                   static_cast<std::uint16_t>((slot.height > 4U) ? (slot.height - 4U) : 12U)};
    painter.fill_rounded_rect(
        pill, 2U, is_mc ? theme.colors.meshcore_badge_fill : theme.colors.meshtastic_badge_fill);
    (void)painter.draw_text_ellipsized(
        pill, theme.typography.bold, is_mc ? "MC" : "MT",
        is_mc ? theme.colors.meshcore_badge_text : theme.colors.meshtastic_badge_text,
        graphics::TextEllipsisMode::None, graphics::TextAlignment::Center);

    if (state_.lora_signal_stale) {
      (void)painter.draw_text_ellipsized(
          graphics::Rectangle{static_cast<std::int16_t>(slot.x + 25), slot.y, 20U, slot.height},
          theme.typography.bold, "?", theme.colors.status_accent);
    } else {
      for (std::uint8_t b = 0U; b < 4U; ++b) {
        const auto bh = static_cast<std::uint16_t>(3U + (b * 3U));
        const auto bx = static_cast<std::int16_t>(slot.x + 26 + (b * 5));
        const auto by = static_cast<std::int16_t>(slot.bottom() - 3 - bh);
        const graphics::ColorRgb565 col = (b < state_.lora_rssi_bars_0_to_4)
                                              ? theme.colors.status_ready
                                              : theme.colors.chrome_border;
        painter.fill_rect(graphics::Rectangle{bx, by, 3U, bh}, col);
      }
    }
  }

  void paint_wifi_slot(graphics::Painter& painter, const ThemeTokens& theme,
                       graphics::Rectangle slot) const noexcept {
    if (!slot.intersects(painter.current_clip())) {
      return;
    }
    std::string_view label = "W.";
    graphics::ColorRgb565 col = theme.colors.text_muted;
    switch (state_.wifi_state) {
      case WifiBurstState::Sleeping:
        label = "W-";
        col = theme.colors.text_disabled;
        break;
      case WifiBurstState::Connecting:
        label = "W~";
        col = theme.colors.status_accent;
        break;
      case WifiBurstState::Connected:
        label = "W+";
        col = theme.colors.status_ready;
        break;
      case WifiBurstState::SyncingBurst:
        label = "W↑";
        col = theme.colors.accent_link;
        break;
      case WifiBurstState::DisconnectedError:
        label = "Wx";
        col = theme.colors.error_accent;
        break;
    }
    (void)painter.draw_text_ellipsized(slot, theme.typography.regular, label, col,
                                       graphics::TextEllipsisMode::None,
                                       graphics::TextAlignment::Center);
    if (state_.gps_state == GpsFixState::Fix3D || state_.gps_state == GpsFixState::RecordingTrack) {
      painter.fill_rect(
          graphics::Rectangle{static_cast<std::int16_t>(slot.right() - 4),
                              static_cast<std::int16_t>(slot.y + 2), 3U, 3U},
          (state_.gps_state == GpsFixState::RecordingTrack) ? theme.colors.unread_badge_fill
                                                            : theme.colors.status_ready);
    }
  }

  void paint_profile_slot(graphics::Painter& painter, const ThemeTokens& theme,
                          graphics::Rectangle slot) const noexcept {
    if (!slot.intersects(painter.current_clip())) {
      return;
    }
    const std::uint32_t unread = state_.total_unread();
    graphics::Rectangle text_box = slot.inset(2, 0);
    if (unread > 0U) {
      foundation::StaticString<7U> badge{};
      if (unread > 99U) {
        (void)badge.assign("99+");
      } else {
        (void)badge.append_unsigned(unread);
      }
      const std::uint16_t pill_w = (unread > 99U) ? 24U : ((unread > 9U) ? 18U : 13U);
      const graphics::Rectangle pill = text_box.take_right(pill_w).inset(0, 2);
      painter.fill_rounded_rect(pill, 2U, theme.colors.unread_badge_fill);
      (void)painter.draw_text_ellipsized(pill, theme.typography.bold, badge.view(),
                                         theme.colors.unread_badge_text,
                                         graphics::TextEllipsisMode::None,
                                         graphics::TextAlignment::Center);
    }
    (void)painter.draw_text_ellipsized(text_box, theme.typography.regular,
                                       profile_label(state_.profile), theme.colors.chrome_text);
  }

  void paint_layout_slot(graphics::Painter& painter, const ThemeTokens& theme,
                         graphics::Rectangle slot) const noexcept {
    if (!slot.intersects(painter.current_clip())) {
      return;
    }
    const std::string_view mod_badge = state_.active_modifiers.indicator_badge();
    const std::string_view text =
        !mod_badge.empty() ? mod_badge : input::KeyboardLayout::short_badge(state_.keyboard_layout);
    const graphics::ColorRgb565 col =
        !mod_badge.empty() ? theme.colors.status_accent : theme.colors.chrome_text;
    (void)painter.draw_text_ellipsized(slot, theme.typography.bold, text, col,
                                       graphics::TextEllipsisMode::None,
                                       graphics::TextAlignment::Center);
  }

  void paint_clock_slot(graphics::Painter& painter, const ThemeTokens& theme,
                        graphics::Rectangle slot) const noexcept {
    if (!slot.intersects(painter.current_clip())) {
      return;
    }
    foundation::StaticString<11U> text{};
    graphics::ColorRgb565 col = theme.colors.chrome_text;
    if (state_.prefer_outbox_counter_slot && state_.outbox_pending_count > 0U) {
      (void)text.assign("↑");
      (void)text.append_unsigned(state_.outbox_pending_count);
      col = theme.colors.status_accent;
    } else {
      const std::uint8_t hh = static_cast<std::uint8_t>(state_.clock_hour_24 % 24U);
      const std::uint8_t mm = static_cast<std::uint8_t>(state_.clock_minute % 60U);
      if (hh < 10U) {
        (void)text.append_char('0');
      }
      (void)text.append_unsigned(hh);
      (void)text.append_char(':');
      if (mm < 10U) {
        (void)text.append_char('0');
      }
      (void)text.append_unsigned(mm);
    }
    (void)painter.draw_text_ellipsized(slot, theme.typography.bold, text.view(), col,
                                       graphics::TextEllipsisMode::None,
                                       graphics::TextAlignment::Center);
  }

  void paint_battery_slot(graphics::Painter& painter, const ThemeTokens& theme,
                          graphics::Rectangle slot) const noexcept {
    if (!slot.intersects(painter.current_clip())) {
      return;
    }
    const std::uint8_t pct = (state_.battery_percent <= 100U) ? state_.battery_percent : 100U;
    foundation::StaticString<11U> label{};
    if (state_.battery_charging) {
      (void)label.append_char('+');
    } else if (state_.battery_low_warning || pct <= 15U) {
      (void)label.append_char('!');
    }
    (void)label.append_unsigned(pct);
    (void)label.append_char('%');

    const graphics::ColorRgb565 col =
        (state_.battery_low_warning || (!state_.battery_charging && pct <= 15U))
            ? theme.colors.error_accent
            : (state_.battery_charging ? theme.colors.status_ready : theme.colors.chrome_text);

    const graphics::Rectangle icon_box{static_cast<std::int16_t>(slot.right() - 18),
                                       static_cast<std::int16_t>(slot.y + 4), 14U, 9U};
    painter.stroke_rect(icon_box, col, 1U);
    painter.fill_rect(graphics::Rectangle{static_cast<std::int16_t>(icon_box.right()),
                                          static_cast<std::int16_t>(icon_box.y + 2), 2U, 5U},
                      col);
    const auto fill_w = static_cast<std::uint16_t>((10U * pct) / 100U);
    if (fill_w > 0U) {
      painter.fill_rect(graphics::Rectangle{static_cast<std::int16_t>(icon_box.x + 2),
                                            static_cast<std::int16_t>(icon_box.y + 2), fill_w, 5U},
                        col);
    }

    const graphics::Rectangle pct_box{
        slot.x, slot.y, static_cast<std::uint16_t>((slot.width > 21U) ? (slot.width - 21U) : 0U),
        slot.height};
    (void)painter.draw_text_ellipsized(pct_box, theme.typography.regular, label.view(), col,
                                       graphics::TextEllipsisMode::None,
                                       graphics::TextAlignment::Right);
  }

  StatusBarSnapshot state_{};
  input::TapSlopTracker tap_tracker_{};
  ProfileTapCallback on_profile_tap_{};
};

}  // namespace gbx::api::user_interface
