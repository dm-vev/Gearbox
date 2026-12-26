/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   SoftKeyBar.hpp
 *
 * Bottom two-action soft-key bar synchronized with the active screen context.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <cstdint>
#include <string_view>
#include <utility>

#include "gbx/Api/Graphics/Painter.hpp"
#include "gbx/Api/Graphics/Point.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Size.hpp"
#include "gbx/Api/Graphics/TextMetrics.hpp"
#include "gbx/Api/Input/KeyModifiers.hpp"
#include "gbx/Api/Input/KeyboardEvent.hpp"
#include "gbx/Api/Input/KeyboardLayout.hpp"
#include "gbx/Api/Input/PhysicalKeyCode.hpp"
#include "gbx/Api/Input/TouchEvent.hpp"
#include "gbx/Api/UserInterface/LayoutConstraints.hpp"
#include "gbx/Api/UserInterface/ShortcutTable.hpp"
#include "gbx/Api/UserInterface/ThemeTokens.hpp"
#include "gbx/Api/UserInterface/Widget.hpp"
#include "gbx/Foundation/Function.hpp"
#include "gbx/Foundation/StaticString.hpp"

namespace gbx::api::user_interface {

// Nokia E-series / Deck UI 3-slot bottom command bar (`18 px` default height):
//   - Left `[0, 99)`   : Menu (`Меню` / `Alt+M`)
//   - Center `[99, 221)`: Primary contextual action (`Открыть` / `Click` / `Enter`)
//   - Right `[221, 320)`: Predictive back/cancel (`Назад` / `Отмена` / `Sym+Backspace`)
//     plus an optional inline `EN`/`RU`/`ALT`/`SYM` IME pill when editing text.
class SoftKeyBar : public Widget {
 public:
  using CommandCallback = foundation::InlineFunction<void(SoftKeySlot, ShortcutActionId), 32U>;

  explicit SoftKeyBar(WidgetId widget_id = WidgetId{3U}) noexcept
      : Widget(widget_id, WidgetKind::SoftKeyBar) {
    (void)left_label_.assign("Меню");
    (void)center_label_.assign("Открыть");
    (void)right_label_.assign("Назад");
    const ThemeTokens init_theme = ThemeTokens::night_obsidian_amber();
    SoftKeyBar::layout(init_theme.geometry.soft_key_bar_bounds(), init_theme);
  }

  void set_command_callback(CommandCallback callback) noexcept {
    callback_ = std::move(callback);
  }

  void set_slot(SoftKeySlot slot, std::string_view label,
                ShortcutActionId action_id = ShortcutActionId::invalid(),
                bool slot_enabled = true) noexcept {
    switch (slot) {
      case SoftKeySlot::LeftMenu:
        (void)left_label_.assign(label);
        left_action_ = action_id;
        left_enabled_ = slot_enabled;
        break;
      case SoftKeySlot::CenterPrimary:
        (void)center_label_.assign(label);
        center_action_ = action_id;
        center_enabled_ = slot_enabled;
        break;
      case SoftKeySlot::RightBackOrCancel:
        (void)right_label_.assign(label);
        right_action_ = action_id;
        right_enabled_ = slot_enabled;
        break;
      case SoftKeySlot::None:
        return;
    }
    invalidate();
  }

  // Synchronizes all 3 command slots automatically from a `ShortcutTable`.
  void sync_from_shortcut_table(const ShortcutTable& table) noexcept {
    if (const ShortcutBinding* left_b = table.find_for_soft_key(SoftKeySlot::LeftMenu);
        left_b != nullptr) {
      set_slot(SoftKeySlot::LeftMenu, left_b->command_label.view(), left_b->action_id,
               left_b->enabled);
    }
    if (const ShortcutBinding* center_b = table.find_for_soft_key(SoftKeySlot::CenterPrimary);
        center_b != nullptr) {
      set_slot(SoftKeySlot::CenterPrimary, center_b->command_label.view(), center_b->action_id,
               center_b->enabled);
    }
    if (const ShortcutBinding* right_b = table.find_for_soft_key(SoftKeySlot::RightBackOrCancel);
        right_b != nullptr) {
      set_slot(SoftKeySlot::RightBackOrCancel, right_b->command_label.view(), right_b->action_id,
               right_b->enabled);
    }
  }

  void set_ime_pill(bool visible_pill,
                    input::KeyboardLayoutId layout_id = input::KeyboardLayoutId::EnglishQwerty,
                    input::KeyModifiers modifiers = {}) noexcept {
    show_ime_pill_ = visible_pill;
    const std::string_view mod_text = modifiers.indicator_badge();
    (void)ime_pill_text_.assign(!mod_text.empty() ? mod_text
                                                  : input::KeyboardLayout::short_badge(layout_id));
    ime_pill_highlighted_ = !mod_text.empty();
    invalidate();
  }

  [[nodiscard]] std::string_view slot_label(SoftKeySlot slot) const noexcept {
    switch (slot) {
      case SoftKeySlot::LeftMenu: return left_label_.view();
      case SoftKeySlot::CenterPrimary: return center_label_.view();
      case SoftKeySlot::RightBackOrCancel: return right_label_.view();
      case SoftKeySlot::None: return {};
    }
    return {};
  }

  [[nodiscard]] graphics::Size measure(BoxConstraints constraints,
                                       const ThemeTokens& theme) noexcept override {
    return constraints.constrain(graphics::Size{ChromeGeometryTokens::kDisplayWidthPx,
                                                theme.geometry.soft_key_bar_height_px});
  }

  void layout(graphics::Rectangle assigned_bounds, const ThemeTokens& theme) noexcept override {
    left_end_x_ = theme.geometry.soft_key_left_end_x;
    right_start_x_ = theme.geometry.soft_key_right_start_x;
    Widget::layout(assigned_bounds, theme);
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
    painter.draw_hline(bounds().origin(), bounds().width, theme.colors.chrome_border);

    const std::uint16_t left_end = theme.geometry.soft_key_left_end_x;
    const std::uint16_t right_start = theme.geometry.soft_key_right_start_x;
    const std::int16_t ty = static_cast<std::int16_t>(bounds().y + 1);
    const std::uint16_t th =
        static_cast<std::uint16_t>((bounds().height > 1U) ? (bounds().height - 1U) : bounds().height);

    const graphics::Rectangle left_box{
        static_cast<std::int16_t>(bounds().x + 6), ty,
        static_cast<std::uint16_t>((left_end > 8U) ? (left_end - 8U) : 0U), th};
    const graphics::Rectangle center_box{
        static_cast<std::int16_t>(bounds().x + static_cast<std::int16_t>(left_end)), ty,
        static_cast<std::uint16_t>((right_start > left_end) ? (right_start - left_end) : 0U), th};
    graphics::Rectangle right_box{
        static_cast<std::int16_t>(bounds().x + static_cast<std::int16_t>(right_start)), ty,
        static_cast<std::uint16_t>(
            (bounds().width > right_start + 6U) ? (bounds().width - right_start - 6U) : 0U),
        th};

    (void)painter.draw_text_ellipsized(
        left_box, theme.typography.regular, left_label_.view(),
        left_enabled_ ? theme.colors.chrome_text : theme.colors.text_disabled,
        graphics::TextEllipsisMode::End, graphics::TextAlignment::Left);

    (void)painter.draw_text_ellipsized(
        center_box, theme.typography.bold, center_label_.view(),
        center_enabled_ ? theme.colors.focus_glint : theme.colors.text_disabled,
        graphics::TextEllipsisMode::End, graphics::TextAlignment::Center);

    if (show_ime_pill_ && !ime_pill_text_.empty() && right_box.width > 34U) {
      const graphics::Rectangle pill = right_box.take_left(28U).inset(0, 2);
      painter.fill_rounded_rect(
          pill, 2U, ime_pill_highlighted_ ? theme.colors.status_accent : theme.colors.chrome_border);
      (void)painter.draw_text_ellipsized(
          pill, theme.typography.bold, ime_pill_text_.view(),
          ime_pill_highlighted_ ? graphics::colors::kBlack : theme.colors.chrome_text,
          graphics::TextEllipsisMode::None, graphics::TextAlignment::Center);
    }

    (void)painter.draw_text_ellipsized(
        right_box, theme.typography.regular, right_label_.view(),
        right_enabled_ ? theme.colors.chrome_text : theme.colors.text_disabled,
        graphics::TextEllipsisMode::End, graphics::TextAlignment::Right);
  }

  [[nodiscard]] EventOutcome on_key_event(const input::KeyboardEvent& event) noexcept override {
    if (!event.is_press() || event.woke_from_sleep) {
      return EventOutcome::Ignored;
    }
    if (event.physical_key == input::PhysicalKeyCode::SoftKeyLeft ||
        event.physical_key == input::PhysicalKeyCode::Menu ||
        event.matches_chord(input::PhysicalKeyCode::M, false, true)) {
      return invoke_slot(SoftKeySlot::LeftMenu);
    }
    if (event.physical_key == input::PhysicalKeyCode::SoftKeyCenter) {
      return invoke_slot(SoftKeySlot::CenterPrimary);
    }
    if (event.physical_key == input::PhysicalKeyCode::SoftKeyRight ||
        event.physical_key == input::PhysicalKeyCode::Back ||
        event.physical_key == input::PhysicalKeyCode::Escape ||
        event.matches_chord(input::PhysicalKeyCode::Backspace, true, false)) {
      return invoke_slot(SoftKeySlot::RightBackOrCancel);
    }
    return EventOutcome::Ignored;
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
      const SoftKeySlot down_slot = slot_for_screen_x(start_pt.x);
      const SoftKeySlot up_slot = slot_for_screen_x(tap_pt.value().x);
      if (down_slot == up_slot) {
        const EventOutcome res = invoke_slot(up_slot);
        return (res != EventOutcome::Ignored) ? EventOutcome::HandledNeedsRepaint
                                              : EventOutcome::Handled;
      }
      return EventOutcome::Handled;
    }
    return tracking ? EventOutcome::Handled : EventOutcome::Ignored;
  }

 private:
  [[nodiscard]] SoftKeySlot slot_for_screen_x(std::int16_t screen_x) const noexcept {
    const std::int32_t rel_x = static_cast<std::int32_t>(screen_x) - bounds().left();
    if (rel_x < static_cast<std::int32_t>(left_end_x_)) {
      return SoftKeySlot::LeftMenu;
    }
    if (rel_x < static_cast<std::int32_t>(right_start_x_)) {
      return SoftKeySlot::CenterPrimary;
    }
    return SoftKeySlot::RightBackOrCancel;
  }
  [[nodiscard]] EventOutcome invoke_slot(SoftKeySlot slot) noexcept {
    bool ok = false;
    ShortcutActionId act{};
    switch (slot) {
      case SoftKeySlot::LeftMenu:
        ok = left_enabled_ && !left_label_.empty();
        act = left_action_;
        break;
      case SoftKeySlot::CenterPrimary:
        ok = center_enabled_ && !center_label_.empty();
        act = center_action_;
        break;
      case SoftKeySlot::RightBackOrCancel:
        ok = right_enabled_ && !right_label_.empty();
        act = right_action_;
        break;
      case SoftKeySlot::None:
        break;
    }
    if (!ok) {
      return EventOutcome::Ignored;
    }
    if (callback_) {
      callback_(slot, act);
    }
    return EventOutcome::Handled;
  }

  foundation::StaticString<23U> left_label_{};
  foundation::StaticString<23U> center_label_{};
  foundation::StaticString<23U> right_label_{};
  ShortcutActionId left_action_{};
  ShortcutActionId center_action_{};
  ShortcutActionId right_action_{};
  bool left_enabled_{true};
  bool center_enabled_{true};
  bool right_enabled_{true};

  bool show_ime_pill_{false};
  bool ime_pill_highlighted_{false};
  std::uint16_t left_end_x_{99U};
  std::uint16_t right_start_x_{221U};
  input::TapSlopTracker tap_tracker_{};
  foundation::StaticString<7U> ime_pill_text_{};
  CommandCallback callback_{};
};

}  // namespace gbx::api::user_interface
