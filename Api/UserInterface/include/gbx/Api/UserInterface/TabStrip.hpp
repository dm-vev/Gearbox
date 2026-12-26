/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   TabStrip.hpp
 *
 * Horizontal tabbed navigation strip with focus highlight and overflow handling.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

#include "gbx/Api/Graphics/Painter.hpp"
#include "gbx/Api/Graphics/Point.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Size.hpp"
#include "gbx/Api/Graphics/TextMetrics.hpp"
#include "gbx/Api/Input/KeyboardEvent.hpp"
#include "gbx/Api/Input/PhysicalKeyCode.hpp"
#include "gbx/Api/Input/TouchEvent.hpp"
#include "gbx/Api/Input/TrackballEvent.hpp"
#include "gbx/Api/UserInterface/LayoutConstraints.hpp"
#include "gbx/Api/UserInterface/ThemeTokens.hpp"
#include "gbx/Api/UserInterface/Widget.hpp"
#include "gbx/Foundation/Function.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"

namespace gbx::api::user_interface {

// Compact 24px communicator tab bar (`DESIGN_SYSTEM.md` §2: `2 x 160` or `107 + 106 + 107` exact
// gap-free pixel columns across 320 px), switchable via `Alt+1..5` (both T-Deck keycap digit keys
// `W/E/R/S/D` and top-row `Q/W/E/R/T`), Trackball Left/Right, or capacitive touch tap.
class TabStrip : public Widget {
 public:
  static constexpr std::size_t kMaxTabs = 5U;
  using TabChangedCallback = foundation::InlineFunction<void(std::size_t), 32U>;

  struct TabItem {
    foundation::StaticString<23U> label{};
    std::uint16_t unread_badge{0U};
    bool enabled{true};
  };

  explicit TabStrip(WidgetId widget_id = WidgetId{30U}) noexcept
      : Widget(widget_id, WidgetKind::TabStrip,
               WidgetStateFlag::Visible | WidgetStateFlag::Enabled | WidgetStateFlag::Focusable) {}

  void clear_tabs() noexcept {
    tab_count_ = 0U;
    active_index_ = 0U;
    invalidate();
  }

  [[nodiscard]] bool add_tab(std::string_view label, std::uint16_t unread_count = 0U,
                             bool tab_enabled = true) noexcept {
    if (tab_count_ >= kMaxTabs) {
      return false;
    }
    TabItem& slot = tabs_[tab_count_++];
    (void)slot.label.assign(label);
    slot.unread_badge = unread_count;
    slot.enabled = tab_enabled;
    invalidate();
    return true;
  }

  bool set_tab_unread(std::size_t tab_index, std::uint16_t unread_count) noexcept {
    if (tab_index >= tab_count_) {
      return false;
    }
    if (tabs_[tab_index].unread_badge != unread_count) {
      tabs_[tab_index].unread_badge = unread_count;
      invalidate_subrect(tab_screen_rect(tab_index));
    }
    return true;
  }

  bool set_tab_enabled(std::size_t tab_index, bool enabled_state) noexcept {
    if (tab_index >= tab_count_) {
      return false;
    }
    tabs_[tab_index].enabled = enabled_state;
    invalidate_subrect(tab_screen_rect(tab_index));
    return true;
  }

  [[nodiscard]] std::size_t tab_count() const noexcept { return tab_count_; }
  [[nodiscard]] std::size_t active_tab_index() const noexcept { return active_index_; }

  bool select_tab(std::size_t target_index) noexcept {
    if (target_index >= tab_count_ || !tabs_[target_index].enabled) {
      return false;
    }
    if (active_index_ == target_index) {
      return true;
    }
    const std::size_t prev = active_index_;
    active_index_ = target_index;
    invalidate_subrect(tab_screen_rect(prev));
    invalidate_subrect(tab_screen_rect(active_index_));
    if (on_tab_changed_) {
      on_tab_changed_(active_index_);
    }
    return true;
  }

  void set_on_tab_changed(TabChangedCallback callback) noexcept {
    on_tab_changed_ = std::move(callback);
  }

  // Matches `Alt+1..5` chord from anywhere inside the parent Window (even when focus is in ListView!).
  [[nodiscard]] bool handle_alt_number_shortcut(const input::KeyboardEvent& event) noexcept {
    if (!is_enabled() || !event.is_press() || event.woke_from_sleep ||
        !event.modifiers.is_alt_active() || event.modifiers.is_sym_active()) {
      return false;
    }
    const auto idx = decode_alt_tab_digit(event);
    if (!idx.has_value() || idx.value() >= tab_count_) {
      return false;
    }
    return select_tab(idx.value());
  }

  [[nodiscard]] graphics::Size measure(BoxConstraints constraints,
                                       const ThemeTokens& theme) noexcept override {
    return constraints.constrain(
        graphics::Size{constraints.max_width, theme.geometry.tab_strip_height_px});
  }

  void paint(graphics::Painter& painter, const ThemeTokens& theme) noexcept override {
    if (!is_visible() || bounds().is_empty()) {
      return;
    }
    graphics::Painter::ScopedClip clip{painter, bounds()};
    if (!clip.is_visible()) {
      return;
    }

    painter.fill_rect(bounds(), theme.colors.surface_elevated);
    painter.draw_hline(
        graphics::Point{bounds().x, static_cast<std::int16_t>(bounds().bottom() - 1)},
        bounds().width, theme.colors.border);

    for (std::size_t i = 0U; i < tab_count_; ++i) {
      const graphics::Rectangle cell = tab_screen_rect(i);
      if (!cell.intersects(painter.current_clip())) {
        continue;
      }
      const bool selected = (i == active_index_);
      if (selected && is_focused()) {
        painter.draw_focus_cursor(cell, theme.colors.focus_border, theme.colors.focus_fill_top,
                                  theme.colors.focus_fill_bottom, theme.colors.focus_glint);
      } else if (selected) {
        painter.fill_rect(cell, theme.colors.surface);
        painter.fill_rect(
            graphics::Rectangle{cell.x, static_cast<std::int16_t>(cell.bottom() - 2), cell.width,
                                2U},
            theme.colors.focus_fill_top);
      }
      if (i + 1U < tab_count_) {
        painter.draw_vline(
            graphics::Point{static_cast<std::int16_t>(cell.right() - 1), cell.y}, cell.height,
            theme.colors.border);
      }

      graphics::Rectangle label_box = cell.inset(4, 1);
      if (tabs_[i].unread_badge > 0U && label_box.width > 24U) {
        foundation::StaticString<7U> badge{};
        if (tabs_[i].unread_badge > 99U) {
          (void)badge.assign("99+");
        } else {
          (void)badge.append_unsigned(tabs_[i].unread_badge);
        }
        const std::uint16_t bw = (tabs_[i].unread_badge > 99U) ? 24U : 16U;
        const graphics::Rectangle pill = label_box.take_right(bw).inset(0, 3);
        painter.fill_rounded_rect(pill, 2U, theme.colors.unread_badge_fill);
        (void)painter.draw_text_ellipsized(pill, theme.typography.bold, badge.view(),
                                           theme.colors.unread_badge_text,
                                           graphics::TextEllipsisMode::None,
                                           graphics::TextAlignment::Center);
      }

      const graphics::ColorRgb565 fg =
          (selected && is_focused())
              ? theme.colors.focus_text
              : (!tabs_[i].enabled
                     ? theme.colors.text_disabled
                     : (selected ? theme.colors.text_primary : theme.colors.text_muted));
      (void)painter.draw_text_ellipsized(
          label_box, selected ? theme.typography.bold : theme.typography.regular,
          tabs_[i].label.view(), fg, graphics::TextEllipsisMode::End,
          graphics::TextAlignment::Center);
    }
  }

  [[nodiscard]] EventOutcome on_key_event(const input::KeyboardEvent& event) noexcept override {
    if (!is_enabled() || !event.is_press_or_repeat() || event.woke_from_sleep) {
      return EventOutcome::Ignored;
    }
    if (handle_alt_number_shortcut(event)) {
      return EventOutcome::HandledNeedsRepaint;
    }
    if (event.physical_key == input::PhysicalKeyCode::TrackballLeft) {
      return step_tab(-1) ? EventOutcome::HandledNeedsRepaint : EventOutcome::Handled;
    }
    if (event.physical_key == input::PhysicalKeyCode::TrackballRight) {
      return step_tab(1) ? EventOutcome::HandledNeedsRepaint : EventOutcome::Handled;
    }
    return EventOutcome::Ignored;
  }

  [[nodiscard]] EventOutcome on_trackball_event(
      const input::TrackballEvent& event) noexcept override {
    if (!is_enabled() || event.woke_from_sleep || event.delta_x == 0) {
      return EventOutcome::Ignored;
    }
    return step_tab((event.delta_x > 0) ? 1 : -1) ? EventOutcome::HandledNeedsRepaint
                                                  : EventOutcome::Handled;
  }

  [[nodiscard]] EventOutcome on_touch_event(const input::TouchEvent& event) noexcept override {
    if (!is_visible() || !is_enabled() || event.woke_from_sleep) {
      tap_tracker_.reset();
      return EventOutcome::Ignored;
    }
    const graphics::Point origin_before = tap_tracker_.origin();
    const bool was_tracking = tap_tracker_.is_tracking();
    bool tracking = false;
    const auto tap_pt = tap_tracker_.feed(event, bounds(), &tracking);
    if (tap_pt.has_value()) {
      const graphics::Point start_pt = was_tracking ? origin_before : tap_pt.value();
      for (std::size_t i = 0U; i < tab_count_; ++i) {
        const graphics::Rectangle cell = tab_screen_rect(i);
        if (cell.contains(start_pt) && cell.contains(tap_pt.value())) {
          return select_tab(i) ? EventOutcome::HandledNeedsRepaint : EventOutcome::Handled;
        }
      }
      return EventOutcome::Handled;
    }
    return tracking ? EventOutcome::Handled : EventOutcome::Ignored;
  }

 private:
  // Exact remainder-distributed column partitioning (`3 -> 107 + 106 + 107 = 320` px).
  [[nodiscard]] graphics::Rectangle tab_screen_rect(std::size_t idx) const noexcept {
    if (tab_count_ == 0U || idx >= tab_count_) {
      return graphics::Rectangle{};
    }
    const std::uint32_t w = bounds().width;
    const std::uint32_t x0 = (w * static_cast<std::uint32_t>(idx) + (tab_count_ / 2U)) / tab_count_;
    const std::uint32_t x1 =
        (w * static_cast<std::uint32_t>(idx + 1U) + (tab_count_ / 2U)) / tab_count_;
    return graphics::Rectangle{
        graphics::Point::saturate_i16(bounds().left() + static_cast<std::int32_t>(x0)),
        bounds().y,
        static_cast<std::uint16_t>(x1 - x0),
        bounds().height,
    };
  }

  [[nodiscard]] bool step_tab(int delta) noexcept {
    if (tab_count_ <= 1U) {
      return false;
    }
    std::size_t idx = active_index_;
    for (std::size_t step = 1U; step < tab_count_; ++step) {
      idx = (delta > 0) ? ((idx + 1U) % tab_count_) : ((idx + tab_count_ - 1U) % tab_count_);
      if (tabs_[idx].enabled) {
        return select_tab(idx);
      }
    }
    return false;
  }

  [[nodiscard]] static constexpr foundation::Optional<std::size_t> decode_alt_tab_digit(
      const input::KeyboardEvent& event) noexcept {
    // When the IME has already translated the Alt symbol layer, strictly honor `'1'..'5'` so
    // non-digit keycaps (`Alt+Q -> '#'`, `Alt+T -> '('`, `Alt+Y -> ')'`) are never hijacked.
    if (event.translated_codepoint_utf32 != 0U) {
      if (event.translated_codepoint_utf32 >= U'1' && event.translated_codepoint_utf32 <= U'5') {
        return static_cast<std::size_t>(event.translated_codepoint_utf32 - U'1');
      }
      return foundation::kNullOpt;
    }
    // Raw untranslated chord fallback for T-Deck keycap silkscreen digit keys `1..5` (`W/E/R/S/D`).
    switch (event.physical_key) {
      case input::PhysicalKeyCode::W: return std::size_t{0U};
      case input::PhysicalKeyCode::E: return std::size_t{1U};
      case input::PhysicalKeyCode::R: return std::size_t{2U};
      case input::PhysicalKeyCode::S: return std::size_t{3U};
      case input::PhysicalKeyCode::D: return std::size_t{4U};
      default: return foundation::kNullOpt;
    }
  }

  std::array<TabItem, kMaxTabs> tabs_{};
  std::size_t tab_count_{0U};
  std::size_t active_index_{0U};
  input::TapSlopTracker tap_tracker_{};
  TabChangedCallback on_tab_changed_{};
};

}  // namespace gbx::api::user_interface
