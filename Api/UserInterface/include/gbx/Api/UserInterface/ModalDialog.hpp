/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   ModalDialog.hpp
 *
 * Modal overlay dialog with soft-key actions and focus trapping.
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
#include "gbx/Api/Input/KeyboardLayout.hpp"
#include "gbx/Api/Input/PhysicalKeyCode.hpp"
#include "gbx/Api/Input/TouchEvent.hpp"
#include "gbx/Api/Input/TrackballEvent.hpp"
#include "gbx/Api/UserInterface/ShortcutTable.hpp"
#include "gbx/Api/UserInterface/ThemeTokens.hpp"
#include "gbx/Api/UserInterface/Widget.hpp"
#include "gbx/Foundation/Function.hpp"
#include "gbx/Foundation/StaticString.hpp"

namespace gbx::api::user_interface {

enum class ModalActionStyle : std::uint8_t {
  Standard = 0U,
  DefaultCancel = 1U,
  Destructive = 2U,  // Marked with `!` & red accent per DESIGN_SYSTEM.md §3 & §6
};

struct ModalCommandItem {
  ShortcutActionId action_id{};
  foundation::StaticString<31U> label{};
  foundation::StaticString<11U> shortcut_hint{};
  ModalActionStyle style{ModalActionStyle::Standard};
  bool enabled{true};
};

// Keyboard-trapped action sheet, destructive confirmation dialog, unsaved-draft exit prompt, and
// BlackBerry OS context menu (`Menu` / `Alt+M` popup) strictly matching DESIGN_SYSTEM.md §6:
//   - Dims workspace backdrop while keeping persistent system chrome bars (`StatusBar`, `SoftKeyBar`)
//     un-dimmed
//   - Dialog width `250 px`, header height `26 px`, command row height `26 px`, max `5` visible rows
//     with proportional `3 px` scrollbar indicator when `action_count_ > 5`
//   - Partial 2-row card invalidation on cursor movement (zero full-screen re-dimming!)
//   - Balanced `Window` focus-trap lifecycle hook safe across re-entrant `open_modal_dialog()` and
//     direct `modal_dialog().dismiss()` calls
class ModalDialog : public Widget {
 public:
  static constexpr std::size_t kMaxActions = 12U;
  static constexpr std::size_t kMaxVisibleActionRows = 5U;

  using ActionSelectedCallback = foundation::InlineFunction<void(ShortcutActionId), 32U>;
  using DismissedCallback = foundation::InlineFunction<void(), 24U>;
  using LifecycleSyncHook = foundation::InlineFunction<void(bool), 16U>;

  explicit ModalDialog(WidgetId widget_id = WidgetId{40U}) noexcept
      : Widget(widget_id, WidgetKind::ModalDialog,
               WidgetStateFlag::Enabled | WidgetStateFlag::Focusable) {
    // Initially hidden (`Visible` flag omitted above) until `open()` is called.
    const ThemeTokens init_theme = ThemeTokens::night_obsidian_amber();
    cached_theme_ = init_theme;
    Widget::layout(init_theme.geometry.workspace_bounds(), init_theme);
  }

  // Internal hook wired by `Window` so `FocusNavigator` modal focus trapping remains balanced
  // across re-entrant `open_modal_dialog()` calls and direct `modal_dialog().dismiss()` calls.
  void bind_window_lifecycle_hook(LifecycleSyncHook hook) noexcept {
    lifecycle_hook_ = std::move(hook);
  }

  void clear_commands() noexcept {
    action_count_ = 0U;
    selected_index_ = 0U;
    top_index_ = 0U;
    row_pressed_ = false;
    body_detail_.clear();
    invalidate();
  }

  void set_title(std::string_view header_title) noexcept {
    (void)title_.assign(header_title);
    invalidate();
  }

  void set_detail_message(std::string_view detail_text) noexcept {
    (void)body_detail_.assign(detail_text);
    invalidate();
  }

  [[nodiscard]] bool add_command(ShortcutActionId action_id, std::string_view label,
                                 std::string_view shortcut_hint = {},
                                 ModalActionStyle style = ModalActionStyle::Standard,
                                 bool command_enabled = true) noexcept {
    if (action_count_ >= kMaxActions) {
      return false;
    }
    ModalCommandItem& item = actions_[action_count_++];
    item.action_id = action_id;
    (void)item.label.assign(label);
    (void)item.shortcut_hint.assign(shortcut_hint);
    item.style = style;
    item.enabled = command_enabled;
    invalidate();
    return true;
  }

  // Configures a BlackBerry context menu directly from a `ShortcutTable`.
  void configure_context_menu(std::string_view menu_title, const ShortcutTable& shortcuts) noexcept {
    clear_commands();
    set_title(menu_title);
    for (const ShortcutBinding& b : shortcuts.bindings()) {
      if (action_count_ >= kMaxActions) {
        break;
      }
      (void)add_command(b.action_id, b.command_label.view(), b.shortcut_badge.view(),
                        ModalActionStyle::Standard, b.enabled);
    }
    selected_index_ = 0U;
  }

  // Configures a destructive delete confirmation (`DESIGN_SYSTEM.md` §6: displays object name,
  // size/consequence, and defaults cursor to `Отмена`!).
  void configure_destructive_confirmation(std::string_view object_name,
                                          std::string_view size_and_consequence,
                                          ShortcutActionId cancel_action,
                                          ShortcutActionId confirm_delete_action) noexcept {
    clear_commands();
    set_title(object_name);
    set_detail_message(size_and_consequence);
    (void)add_command(cancel_action, "Отмена", "Esc", ModalActionStyle::DefaultCancel, true);
    (void)add_command(confirm_delete_action, "! Удалить", {}, ModalActionStyle::Destructive, true);
    selected_index_ = 0U;
  }

  // Configures the DESIGN_SYSTEM.md §1 unsaved changes prompt: `Сохранить / Отменить выход / Не сохранять`.
  void configure_unsaved_changes_prompt(std::string_view document_title,
                                        ShortcutActionId save_action,
                                        ShortcutActionId cancel_exit_action,
                                        ShortcutActionId discard_action) noexcept {
    clear_commands();
    set_title(document_title);
    set_detail_message("Есть несохранённые изменения");
    (void)add_command(save_action, "Сохранить", "Enter", ModalActionStyle::Standard, true);
    (void)add_command(cancel_exit_action, "Отменить выход", "Esc", ModalActionStyle::DefaultCancel,
                      true);
    (void)add_command(discard_action, "! Не сохранять", {}, ModalActionStyle::Destructive, true);
    selected_index_ = 0U;
  }

  void set_on_action_selected(ActionSelectedCallback callback) noexcept {
    on_selected_ = std::move(callback);
  }

  void set_on_dismissed(DismissedCallback callback) noexcept {
    on_dismissed_ = std::move(callback);
  }

  void open(std::size_t initial_selection = 0U) noexcept {
    selected_index_ = (initial_selection < action_count_) ? initial_selection : 0U;
    if (selected_index_ < action_count_ && !actions_[selected_index_].enabled) {
      for (std::size_t i = 0U; i < action_count_; ++i) {
        if (actions_[i].enabled) {
          selected_index_ = i;
          break;
        }
      }
    }
    top_index_ = 0U;
    row_pressed_ = false;
    tap_tracker_.reset();
    ensure_selection_visible();
    set_visible(true);
    invalidate();
    if (lifecycle_hook_) {
      lifecycle_hook_(true);
    }
  }

  void dismiss() noexcept {
    if (!is_visible()) {
      return;
    }
    row_pressed_ = false;
    tap_tracker_.reset();
    set_visible(false);
    if (lifecycle_hook_) {
      lifecycle_hook_(false);
    }
    if (on_dismissed_) {
      on_dismissed_();
    }
  }

  [[nodiscard]] bool is_open() const noexcept { return is_visible(); }
  [[nodiscard]] std::size_t selected_command_index() const noexcept { return selected_index_; }
  [[nodiscard]] std::size_t top_visible_command_index() const noexcept { return top_index_; }

  // Returns the opaque centered dialog card rectangle so `Window::render_damaged` can skip
  // background repaint + `dim_rect` blending during partial 2-row selection updates.
  [[nodiscard]] graphics::Rectangle opaque_card_bounds() const noexcept {
    return is_visible() ? compute_card_rect(cached_theme_) : graphics::Rectangle{};
  }

  void layout(graphics::Rectangle assigned_bounds, const ThemeTokens& theme) noexcept override {
    cached_theme_ = theme;
    Widget::layout(assigned_bounds, theme);
  }

  void paint(graphics::Painter& painter, const ThemeTokens& theme) noexcept override {
    if (!is_visible() || bounds().is_empty()) {
      return;
    }
    cached_theme_ = theme;
    graphics::Painter::ScopedClip clip{painter, bounds()};
    if (!clip.is_visible()) {
      return;
    }

    const graphics::Rectangle card = compute_card_rect(theme);
    // Only dim the freshly-painted workspace backdrop when the active clip extends outside `card`
    // (skipping 71k-pixel software dimming on partial 2-row selection changes inside `card`).
    if (!card.contains_rect(painter.current_clip())) {
      painter.dim_rect(bounds(), 150U);
    }

    painter.fill_rect(card, theme.colors.surface);
    painter.stroke_rect(card, theme.colors.border, 1U);

    const std::uint16_t row_h = theme.geometry.modal_row_height_px;
    std::int16_t cur_y = static_cast<std::int16_t>(card.y + 1);

    // 26px header bar.
    const graphics::Rectangle header_box{
        static_cast<std::int16_t>(card.x + 1), cur_y,
        static_cast<std::uint16_t>((card.width > 2U) ? (card.width - 2U) : card.width), row_h};
    if (header_box.intersects(painter.current_clip())) {
      painter.fill_rect(header_box, theme.colors.surface_elevated);
      painter.draw_hline(graphics::Point{card.x, static_cast<std::int16_t>(cur_y + row_h - 1)},
                         card.width, theme.colors.border);
      (void)painter.draw_text_ellipsized(header_box.inset(8, 0), theme.typography.bold,
                                         title_.view(), theme.colors.text_primary);
    }
    cur_y = static_cast<std::int16_t>(cur_y + row_h);

    // Optional detail/consequence subtitle line (`22 px`).
    if (!body_detail_.empty()) {
      const graphics::Rectangle detail_box{card.x, cur_y, card.width, kDetailRowHeightPx};
      if (detail_box.intersects(painter.current_clip())) {
        (void)painter.draw_text_ellipsized(detail_box.inset(8, 0), theme.typography.regular,
                                           body_detail_.view(), theme.colors.text_muted);
        painter.draw_hline(
            graphics::Point{card.x, static_cast<std::int16_t>(cur_y + kDetailRowHeightPx - 1)},
            card.width, theme.colors.border);
      }
      cur_y = static_cast<std::int16_t>(cur_y + kDetailRowHeightPx);
    }

    const std::size_t vis_rows = visible_row_count();
    const bool needs_scrollbar = action_count_ > vis_rows && vis_rows > 0U;
    const std::uint16_t sb_reserve =
        needs_scrollbar ? static_cast<std::uint16_t>(theme.geometry.scrollbar_width_px + 1U) : 0U;
    const std::uint16_t row_inner_w =
        (card.width > (2U + sb_reserve)) ? static_cast<std::uint16_t>(card.width - 2U - sb_reserve)
                                         : 0U;
    const std::int16_t actions_top_y = cur_y;

    // Up to 5 visible 26px command rows.
    for (std::size_t vis = 0U; vis < vis_rows; ++vis) {
      const std::size_t idx = top_index_ + vis;
      if (idx >= action_count_) {
        break;
      }
      const graphics::Rectangle row_box{
          static_cast<std::int16_t>(card.x + 1), cur_y, row_inner_w, row_h};
      if (row_box.intersects(painter.current_clip())) {
        const ModalCommandItem& item = actions_[idx];
        const bool row_focused = (idx == selected_index_);
        if (row_focused) {
          painter.draw_focus_cursor(row_box, theme.colors.focus_border, theme.colors.focus_fill_top,
                                    theme.colors.focus_fill_bottom, theme.colors.focus_glint,
                                    row_pressed_);
        } else if (vis + 1U < vis_rows) {
          painter.draw_hline(
              graphics::Point{row_box.x, static_cast<std::int16_t>(row_box.bottom() - 1)},
              row_box.width, theme.colors.border);
        }

        const graphics::ColorRgb565 label_fg =
            row_focused ? theme.colors.focus_text
                        : (!item.enabled
                               ? theme.colors.text_disabled
                               : ((item.style == ModalActionStyle::Destructive)
                                      ? theme.colors.error_accent
                                      : theme.colors.text_primary));

        graphics::Rectangle text_box = row_box.inset(8, 0);
        if (!item.shortcut_hint.empty() && text_box.width > 56U) {
          const graphics::Rectangle hint_box = text_box.take_right(48U);
          (void)painter.draw_text_ellipsized(
              hint_box, theme.typography.mono, item.shortcut_hint.view(),
              row_focused ? theme.colors.focus_text : theme.colors.text_muted,
              graphics::TextEllipsisMode::None, graphics::TextAlignment::Right);
        }
        (void)painter.draw_text_ellipsized(text_box, theme.typography.bold, item.label.view(),
                                           label_fg);
      }
      cur_y = static_cast<std::int16_t>(cur_y + row_h);
    }

    // Proportional 3px overflow scrollbar when `action_count_ > 5` (`DESIGN_SYSTEM.md` §2 & §6).
    if (needs_scrollbar) {
      const std::uint8_t sb_w = theme.geometry.scrollbar_width_px;
      const auto track_h = static_cast<std::uint16_t>(vis_rows * row_h);
      const graphics::Rectangle track{
          static_cast<std::int16_t>(card.right() - 1 - sb_w), actions_top_y, sb_w, track_h};
      if (track.intersects(painter.current_clip())) {
        painter.fill_rect(track, theme.colors.surface_elevated);
        const std::uint32_t raw_th =
            (static_cast<std::uint32_t>(track_h) * static_cast<std::uint32_t>(vis_rows)) /
            static_cast<std::uint32_t>(action_count_);
        const std::uint16_t min_th = theme.geometry.scrollbar_min_thumb_height_px;
        const std::uint16_t thumb_h =
            (raw_th < min_th)
                ? min_th
                : ((raw_th > track_h) ? track_h : static_cast<std::uint16_t>(raw_th));
        const std::size_t max_top = action_count_ - vis_rows;
        const std::uint32_t travel = (track_h > thumb_h) ? (track_h - thumb_h) : 0U;
        const auto thumb_y = static_cast<std::int16_t>(
            (travel * static_cast<std::uint32_t>((top_index_ <= max_top) ? top_index_ : max_top)) /
            static_cast<std::uint32_t>(max_top));
        painter.fill_rect(
            graphics::Rectangle{track.x, static_cast<std::int16_t>(track.y + thumb_y), sb_w,
                                thumb_h},
            theme.colors.focus_fill_top);
      }
    }
  }

  // Modal dialog traps 100% of keyboard events while open (`DESIGN_SYSTEM.md` §5 & §6).
  [[nodiscard]] EventOutcome on_key_event(const input::KeyboardEvent& event) noexcept override {
    if (!is_visible() || event.woke_from_sleep) {
      return EventOutcome::Ignored;
    }
    if (event.is_release()) {
      if (row_pressed_) {
        row_pressed_ = false;
        invalidate_selected_row();
        return EventOutcome::HandledNeedsRepaint;
      }
      return EventOutcome::Handled;
    }
    if (event.is_press() &&
        (event.physical_key == input::PhysicalKeyCode::Escape ||
         event.physical_key == input::PhysicalKeyCode::Back ||
         event.physical_key == input::PhysicalKeyCode::SoftKeyRight ||
         event.matches_chord(input::PhysicalKeyCode::Backspace, true, false))) {
      dismiss();
      return EventOutcome::HandledNeedsRepaint;
    }
    if (event.physical_key == input::PhysicalKeyCode::TrackballUp) {
      return move_selection(-1) ? EventOutcome::HandledNeedsRepaint : EventOutcome::Handled;
    }
    if (event.physical_key == input::PhysicalKeyCode::TrackballDown) {
      return move_selection(1) ? EventOutcome::HandledNeedsRepaint : EventOutcome::Handled;
    }
    if (event.is_press() &&
        (event.physical_key == input::PhysicalKeyCode::Enter ||
         event.physical_key == input::PhysicalKeyCode::TrackballClick ||
         event.physical_key == input::PhysicalKeyCode::SoftKeyCenter)) {
      activate_selected();
      return EventOutcome::HandledNeedsRepaint;
    }
    if (event.is_press() && try_trigger_shortcut_hint(event)) {
      return EventOutcome::HandledNeedsRepaint;
    }
    return EventOutcome::Handled;
  }

  [[nodiscard]] EventOutcome on_trackball_event(
      const input::TrackballEvent& event) noexcept override {
    if (!is_visible() || event.woke_from_sleep) {
      return EventOutcome::Ignored;
    }
    if (event.is_click_press()) {
      row_pressed_ = true;
      activate_selected();
      return EventOutcome::HandledNeedsRepaint;
    }
    if (event.is_click_release()) {
      if (row_pressed_) {
        row_pressed_ = false;
        invalidate_selected_row();
        return EventOutcome::HandledNeedsRepaint;
      }
      return EventOutcome::Handled;
    }
    if (event.delta_y != 0) {
      return move_selection((event.delta_y > 0) ? 1 : -1) ? EventOutcome::HandledNeedsRepaint
                                                          : EventOutcome::Handled;
    }
    return EventOutcome::Handled;
  }

  [[nodiscard]] EventOutcome on_touch_event(const input::TouchEvent& event) noexcept override {
    if (!is_visible()) {
      return EventOutcome::Ignored;
    }
    if (event.woke_from_sleep) {
      tap_tracker_.reset();
      return EventOutcome::Handled;
    }
    const graphics::Point origin_before = tap_tracker_.origin();
    const bool was_tracking = tap_tracker_.is_tracking();
    bool tracking = false;
    const auto tap_pt = tap_tracker_.feed(event, bounds(), &tracking);
    (void)tracking;
    if (!tap_pt.has_value()) {
      return EventOutcome::Handled;
    }

    const graphics::Point start_pt = was_tracking ? origin_before : tap_pt.value();
    const graphics::Rectangle card = compute_card_rect(cached_theme_);
    if (!card.contains(start_pt) && !card.contains(tap_pt.value())) {
      dismiss();
      return EventOutcome::HandledNeedsRepaint;
    }

    if (card.contains(start_pt) && card.contains(tap_pt.value())) {
      const std::uint16_t row_h =
          (cached_theme_.geometry.modal_row_height_px > 0U)
              ? cached_theme_.geometry.modal_row_height_px
              : 26U;
      const std::int32_t actions_top =
          card.top() + 1 + static_cast<std::int32_t>(row_h) +
          (body_detail_.empty() ? 0 : static_cast<std::int32_t>(kDetailRowHeightPx));
      if (start_pt.y >= actions_top && tap_pt.value().y >= actions_top) {
        const auto r0 = static_cast<std::size_t>(start_pt.y - actions_top) / row_h;
        const auto r1 = static_cast<std::size_t>(tap_pt.value().y - actions_top) / row_h;
        if (r0 == r1 && r1 < visible_row_count() && (top_index_ + r1) < action_count_ &&
            actions_[top_index_ + r1].enabled) {
          selected_index_ = top_index_ + r1;
          activate_selected();
          return EventOutcome::HandledNeedsRepaint;
        }
      }
    }
    return EventOutcome::Handled;
  }

 private:
  static constexpr std::uint16_t kDetailRowHeightPx = 22U;

  [[nodiscard]] std::size_t visible_row_count() const noexcept {
    return (action_count_ <= kMaxVisibleActionRows) ? action_count_ : kMaxVisibleActionRows;
  }

  [[nodiscard]] graphics::Rectangle compute_card_rect(const ThemeTokens& theme) const noexcept {
    const std::uint16_t card_w =
        (theme.geometry.modal_dialog_width_px <= bounds().width)
            ? theme.geometry.modal_dialog_width_px
            : bounds().width;
    const std::uint16_t row_h = theme.geometry.modal_row_height_px;
    const std::uint16_t detail_h = body_detail_.empty() ? 0U : kDetailRowHeightPx;
    const auto card_h = static_cast<std::uint16_t>(
        row_h + detail_h + (visible_row_count() * row_h) + 2U);
    const auto cx =
        static_cast<std::int16_t>(bounds().left() + ((bounds().width - card_w) / 2U));
    const auto cy = static_cast<std::int16_t>(
        bounds().top() + ((bounds().height > card_h) ? ((bounds().height - card_h) / 2U) : 0U));
    return graphics::Rectangle{cx, cy, card_w, card_h};
  }

  [[nodiscard]] graphics::Rectangle action_row_screen_rect(
      const ThemeTokens& theme, std::size_t visible_slot) const noexcept {
    if (visible_slot >= visible_row_count()) {
      return graphics::Rectangle{};
    }
    const graphics::Rectangle card = compute_card_rect(theme);
    const std::uint16_t row_h = theme.geometry.modal_row_height_px;
    const std::uint16_t detail_h = body_detail_.empty() ? 0U : kDetailRowHeightPx;
    const auto ry = static_cast<std::int16_t>(
        card.top() + 1 + row_h + detail_h + static_cast<std::int32_t>(visible_slot * row_h));
    const std::uint16_t rw =
        (card.width > 2U) ? static_cast<std::uint16_t>(card.width - 2U) : card.width;
    return graphics::Rectangle{static_cast<std::int16_t>(card.x + 1), ry, rw, row_h};
  }

  void invalidate_selected_row() noexcept {
    if (selected_index_ >= top_index_ && (selected_index_ - top_index_) < visible_row_count()) {
      invalidate_subrect(action_row_screen_rect(cached_theme_, selected_index_ - top_index_));
    }
  }

  void ensure_selection_visible() noexcept {
    const std::size_t vis = visible_row_count();
    if (vis == 0U) {
      top_index_ = 0U;
      return;
    }
    if (selected_index_ < top_index_) {
      top_index_ = selected_index_;
    } else if (selected_index_ >= top_index_ + vis) {
      top_index_ = (selected_index_ + 1U) - vis;
    }
  }

  [[nodiscard]] bool move_selection(int delta) noexcept {
    if (action_count_ == 0U) {
      return false;
    }
    const std::size_t old_selected = selected_index_;
    const std::size_t old_top = top_index_;

    std::size_t idx = selected_index_;
    for (std::size_t step = 0U; step < action_count_; ++step) {
      if (delta > 0) {
        idx = (idx + 1U) % action_count_;
      } else {
        idx = (idx + action_count_ - 1U) % action_count_;
      }
      if (actions_[idx].enabled) {
        if (idx == old_selected) {
          return false;
        }
        selected_index_ = idx;
        ensure_selection_visible();
        if (top_index_ != old_top) {
          // Scroll stays completely inside the opaque 250px card (zero backdrop re-dimming!).
          invalidate_subrect(compute_card_rect(cached_theme_));
        } else {
          if (old_selected >= top_index_ && (old_selected - top_index_) < visible_row_count()) {
            invalidate_subrect(action_row_screen_rect(cached_theme_, old_selected - top_index_));
          }
          if (selected_index_ >= top_index_ &&
              (selected_index_ - top_index_) < visible_row_count()) {
            invalidate_subrect(
                action_row_screen_rect(cached_theme_, selected_index_ - top_index_));
          }
        }
        return true;
      }
    }
    return false;
  }

  [[nodiscard]] static constexpr char to_upper_ascii(char ch) noexcept {
    return (ch >= 'a' && ch <= 'z') ? static_cast<char>(ch - ('a' - 'A')) : ch;
  }

  [[nodiscard]] static constexpr bool ascii_iequals(std::string_view a,
                                                    std::string_view b) noexcept {
    if (a.size() != b.size()) {
      return false;
    }
    for (std::size_t i = 0U; i < a.size(); ++i) {
      if (to_upper_ascii(a[i]) != to_upper_ascii(b[i])) {
        return false;
      }
    }
    return true;
  }

  [[nodiscard]] static constexpr bool matches_shortcut_hint(const input::KeyboardEvent& event,
                                                            std::string_view hint) noexcept {
    if (hint.empty() || ascii_iequals(hint, "Enter") || ascii_iequals(hint, "Esc")) {
      return false;
    }
    if (hint.size() == 1U) {
      const char ch = hint[0];
      // Digit hints `'1'..'9'` match active-layout or `Alt+keycap` translated digits.
      if (ch >= '1' && ch <= '9') {
        if (event.translated_codepoint_utf32 == static_cast<char32_t>(ch)) {
          return true;
        }
        if (event.modifiers.is_alt_active() && !event.modifiers.is_sym_active() &&
            event.translated_codepoint_utf32 == 0U &&
            input::KeyboardLayout::map_alt_symbol(event.physical_key) ==
                static_cast<char32_t>(ch)) {
          return true;
        }
        return false;
      }
      // Single-letter hints (`"P"`, `"A"`, `"F"`, `"G"`) match invariant physical keycode.
      const char upper = to_upper_ascii(ch);
      if (upper >= 'A' && upper <= 'Z' && !event.modifiers.has_command_modifier()) {
        const std::string_view key_name = input::key_code_name(event.physical_key);
        return key_name.size() == 1U && key_name[0] == upper;
      }
      return false;
    }

    // Chord hints (`"Sym+P"`, `"Alt+M"`, `"Sym+V"`).
    if (hint.size() >= 5U && (hint[3] == '+' || (hint.size() >= 6U && hint[4] == '+'))) {
      const std::size_t plus_pos = (hint[3] == '+') ? 3U : 4U;
      const std::string_view mod_part = hint.substr(0U, plus_pos);
      const std::string_view key_part = hint.substr(plus_pos + 1U);
      const bool want_sym = ascii_iequals(mod_part, "Sym");
      const bool want_alt = ascii_iequals(mod_part, "Alt");
      if ((want_sym || want_alt) &&
          event.modifiers.is_sym_active() == want_sym &&
          event.modifiers.is_alt_active() == want_alt &&
          !event.modifiers.is_ctrl_active()) {
        if (ascii_iequals(key_part, "Bksp") || ascii_iequals(key_part, "Backspace")) {
          return event.physical_key == input::PhysicalKeyCode::Backspace;
        }
        return ascii_iequals(key_part, input::key_code_name(event.physical_key));
      }
    }
    return false;
  }

  [[nodiscard]] bool try_trigger_shortcut_hint(const input::KeyboardEvent& event) noexcept {
    for (std::size_t i = 0U; i < action_count_; ++i) {
      if (actions_[i].enabled && matches_shortcut_hint(event, actions_[i].shortcut_hint.view())) {
        selected_index_ = i;
        activate_selected();
        return true;
      }
    }
    return false;
  }

  void activate_selected() noexcept {
    if (selected_index_ >= action_count_ || !actions_[selected_index_].enabled) {
      return;
    }
    const ShortcutActionId chosen = actions_[selected_index_].action_id;
    row_pressed_ = false;
    tap_tracker_.reset();
    set_visible(false);
    if (lifecycle_hook_) {
      lifecycle_hook_(false);
    }
    if (on_selected_) {
      on_selected_(chosen);
    }
  }

  ThemeTokens cached_theme_{ThemeTokens::night_obsidian_amber()};
  foundation::StaticString<47U> title_{};
  foundation::StaticString<63U> body_detail_{};
  std::array<ModalCommandItem, kMaxActions> actions_{};
  std::size_t action_count_{0U};
  std::size_t selected_index_{0U};
  std::size_t top_index_{0U};
  bool row_pressed_{false};

  input::TapSlopTracker tap_tracker_{};
  LifecycleSyncHook lifecycle_hook_{};
  ActionSelectedCallback on_selected_{};
  DismissedCallback on_dismissed_{};
};

}  // namespace gbx::api::user_interface
