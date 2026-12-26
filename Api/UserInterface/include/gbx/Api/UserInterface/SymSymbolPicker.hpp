/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   SymSymbolPicker.hpp
 *
 * Modal character and symbol picker grid for hardware-keyboard text entry.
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
#include "gbx/Api/Graphics/TextMetrics.hpp"
#include "gbx/Api/Input/KeyboardEvent.hpp"
#include "gbx/Api/Input/KeyboardLayout.hpp"
#include "gbx/Api/Input/PhysicalKeyCode.hpp"
#include "gbx/Api/Input/TouchEvent.hpp"
#include "gbx/Api/Input/TrackballEvent.hpp"
#include "gbx/Api/UserInterface/ThemeTokens.hpp"
#include "gbx/Api/UserInterface/Widget.hpp"
#include "gbx/Foundation/Function.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::api::user_interface {

// Hardware `Sym` 28-symbol picker overlay (`7 x 4` grid covering every symbol in
// `input::KeyboardLayout::sym_picker_symbols()`: `№, «, », —, …, @, #, $, %, &, *, (, ), [, ],`
// `{, }, <, >, /, \, |, ^, ~, `, =, +, _`) plus the non-focus-stealing `Sym`-hold layer hint bar
// mandated by DESIGN_SYSTEM.md §5 ("На удержании Sym показывать подсказку текущего слоя, в полях
// скрывать неуместные команды").
class SymSymbolPicker : public Widget {
 public:
  static constexpr std::size_t kColumns = 7U;
  static constexpr std::size_t kRows = 4U;
  static constexpr std::size_t kSymbolCount = kColumns * kRows;
  static constexpr std::uint16_t kCellWidthPx = 36U;
  static constexpr std::uint16_t kCellHeightPx = 26U;
  static constexpr std::uint16_t kHeaderHeightPx = 22U;
  static constexpr std::uint16_t kCardWidthPx =
      static_cast<std::uint16_t>((kColumns * kCellWidthPx) + 2U);
  static constexpr std::uint16_t kCardHeightPx =
      static_cast<std::uint16_t>(kHeaderHeightPx + (kRows * kCellHeightPx) + 2U);
  static constexpr std::uint16_t kHintBarHeightPx = 20U;

  using SymbolSelectedCallback = foundation::InlineFunction<void(char32_t), 24U>;
  using DismissedCallback = foundation::InlineFunction<void(), 24U>;

  explicit SymSymbolPicker(WidgetId widget_id = WidgetId{42U}) noexcept
      : Widget(widget_id, WidgetKind::SymSymbolPicker,
               WidgetStateFlag::Enabled | WidgetStateFlag::Focusable) {
    const ThemeTokens init_theme = ThemeTokens::night_obsidian_amber();
    cached_theme_ = init_theme;
    Widget::layout(init_theme.geometry.workspace_bounds(), init_theme);
  }

  void set_on_symbol_selected(SymbolSelectedCallback callback) noexcept {
    on_selected_ = std::move(callback);
  }

  void set_on_dismissed(DismissedCallback callback) noexcept {
    on_dismissed_ = std::move(callback);
  }

  [[nodiscard]] bool is_picker_open() const noexcept { return picker_open_; }
  [[nodiscard]] bool is_layer_hint_visible() const noexcept {
    return hint_visible_ && !picker_open_;
  }
  [[nodiscard]] std::size_t selected_index() const noexcept { return selected_index_; }

  void open_picker(std::size_t initial_index = 0U) noexcept {
    selected_index_ = (initial_index < kSymbolCount) ? initial_index : 0U;
    cell_pressed_ = false;
    tap_tracker_.reset();
    picker_open_ = true;
    set_visible(true);
    invalidate();
  }

  void dismiss_picker() noexcept {
    if (!picker_open_) {
      return;
    }
    dismiss_silent();
    if (on_dismissed_) {
      on_dismissed_();
    }
  }

  void dismiss_silent() noexcept {
    if (!picker_open_) {
      return;
    }
    picker_open_ = false;
    cell_pressed_ = false;
    tap_tracker_.reset();
    if (hint_visible_) {
      invalidate();
    } else {
      set_visible(false);
    }
  }

  // Updates the non-focus-stealing `Sym`-hold layer hint strip (`DESIGN_SYSTEM.md` §5).
  void set_layer_hint(bool show_hint, input::KeyboardLayoutId layout_id,
                      bool editor_capturing) noexcept {
    if (hint_visible_ == show_hint && hint_layout_ == layout_id &&
        hint_for_editor_ == editor_capturing) {
      return;
    }
    const graphics::Rectangle bar = hint_bar_rect();
    const bool was_showing_hint = is_layer_hint_visible();
    hint_visible_ = show_hint;
    hint_layout_ = layout_id;
    hint_for_editor_ = editor_capturing;

    if (picker_open_) {
      return;
    }
    if (hint_visible_) {
      if (!is_visible()) {
        // Make visible and invalidate strictly the 20px bottom hint strip instead of full workspace.
        set_visible(true);
        clear_dirty();
      }
      invalidate_subrect(bar);
    } else if (was_showing_hint) {
      hide_with_dirty_subrect(bar);
    }
  }

  [[nodiscard]] graphics::Rectangle opaque_card_bounds() const noexcept {
    return picker_open_ ? compute_card_rect() : graphics::Rectangle{};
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
    if (picker_open_) {
      paint_picker_modal(painter, theme);
    } else if (hint_visible_) {
      paint_layer_hint_bar(painter, theme);
    }
  }

  [[nodiscard]] EventOutcome on_key_event(const input::KeyboardEvent& event) noexcept override {
    if (!picker_open_ || event.woke_from_sleep) {
      return EventOutcome::Ignored;
    }
    if (event.is_release()) {
      if (cell_pressed_) {
        cell_pressed_ = false;
        invalidate_subrect(cell_screen_rect(selected_index_));
        return EventOutcome::HandledNeedsRepaint;
      }
      return EventOutcome::Handled;
    }

    if (event.is_press() &&
        (event.physical_key == input::PhysicalKeyCode::Escape ||
         event.physical_key == input::PhysicalKeyCode::Back ||
         event.physical_key == input::PhysicalKeyCode::SoftKeyRight ||
         event.matches_chord(input::PhysicalKeyCode::Backspace, true, false))) {
      dismiss_picker();
      return EventOutcome::HandledNeedsRepaint;
    }

    switch (event.physical_key) {
      case input::PhysicalKeyCode::TrackballLeft:
        return move_cursor(-1, 0);
      case input::PhysicalKeyCode::TrackballRight:
        return move_cursor(1, 0);
      case input::PhysicalKeyCode::TrackballUp:
        return move_cursor(0, -1);
      case input::PhysicalKeyCode::TrackballDown:
        return move_cursor(0, 1);
      case input::PhysicalKeyCode::Enter:
      case input::PhysicalKeyCode::TrackballClick:
      case input::PhysicalKeyCode::SoftKeyCenter:
        if (event.is_press()) {
          commit_index(selected_index_);
          return EventOutcome::HandledNeedsRepaint;
        }
        return EventOutcome::Handled;
      default:
        break;
    }

    // Single-press physical QWERTY quick-pick across the 28-key matrix.
    if (event.is_press() && !event.modifiers.is_alt_active() && !event.modifiers.is_ctrl_active()) {
      if (const auto quick_idx = quick_key_to_index(event.physical_key); quick_idx.has_value()) {
        commit_index(quick_idx.value());
        return EventOutcome::HandledNeedsRepaint;
      }
    }
    return EventOutcome::Handled;
  }

  [[nodiscard]] EventOutcome on_trackball_event(
      const input::TrackballEvent& event) noexcept override {
    if (!picker_open_ || event.woke_from_sleep) {
      return EventOutcome::Ignored;
    }
    if (event.is_click_press()) {
      cell_pressed_ = true;
      commit_index(selected_index_);
      return EventOutcome::HandledNeedsRepaint;
    }
    if (event.is_click_release()) {
      if (cell_pressed_) {
        cell_pressed_ = false;
        invalidate_subrect(cell_screen_rect(selected_index_));
      }
      return EventOutcome::HandledNeedsRepaint;
    }
    const int dx = (event.delta_x > 0) ? 1 : ((event.delta_x < 0) ? -1 : 0);
    const int dy = (event.delta_y > 0) ? 1 : ((event.delta_y < 0) ? -1 : 0);
    if (dx != 0 || dy != 0) {
      return move_cursor(dx, dy);
    }
    return EventOutcome::Handled;
  }

  [[nodiscard]] EventOutcome on_touch_event(const input::TouchEvent& event) noexcept override {
    if (!picker_open_) {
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
    const graphics::Rectangle card = compute_card_rect();
    if (!card.contains(start_pt) && !card.contains(tap_pt.value())) {
      dismiss_picker();
      return EventOutcome::HandledNeedsRepaint;
    }
    for (std::size_t idx = 0U; idx < kSymbolCount; ++idx) {
      const graphics::Rectangle cell = cell_screen_rect(idx);
      if (cell.contains(start_pt) && cell.contains(tap_pt.value())) {
        commit_index(idx);
        return EventOutcome::HandledNeedsRepaint;
      }
    }
    return EventOutcome::Handled;
  }

 private:
  [[nodiscard]] graphics::Rectangle hint_bar_rect() const noexcept {
    const std::uint16_t h =
        (bounds().height >= kHintBarHeightPx) ? kHintBarHeightPx : bounds().height;
    return graphics::Rectangle{
        bounds().x,
        static_cast<std::int16_t>(bounds().bottom() - static_cast<std::int32_t>(h)),
        bounds().width,
        h,
    };
  }

  [[nodiscard]] graphics::Rectangle compute_card_rect() const noexcept {
    const std::uint16_t w = (kCardWidthPx <= bounds().width) ? kCardWidthPx : bounds().width;
    const std::uint16_t h = (kCardHeightPx <= bounds().height) ? kCardHeightPx : bounds().height;
    const auto cx = static_cast<std::int16_t>(bounds().left() + ((bounds().width - w) / 2U));
    const auto cy = static_cast<std::int16_t>(bounds().top() + ((bounds().height - h) / 2U));
    return graphics::Rectangle{cx, cy, w, h};
  }

  [[nodiscard]] graphics::Rectangle cell_screen_rect(std::size_t index) const noexcept {
    if (index >= kSymbolCount) {
      return graphics::Rectangle{};
    }
    const graphics::Rectangle card = compute_card_rect();
    const std::size_t col = index % kColumns;
    const std::size_t row = index / kColumns;
    return graphics::Rectangle{
        static_cast<std::int16_t>(card.x + 1 + static_cast<std::int32_t>(col * kCellWidthPx)),
        static_cast<std::int16_t>(card.y + kHeaderHeightPx +
                                  static_cast<std::int32_t>(row * kCellHeightPx)),
        kCellWidthPx,
        kCellHeightPx,
    };
  }

  [[nodiscard]] EventOutcome move_cursor(int dx, int dy) noexcept {
    const int cur_col = static_cast<int>(selected_index_ % kColumns);
    const int cur_row = static_cast<int>(selected_index_ / kColumns);
    const int next_col =
        (cur_col + dx + static_cast<int>(kColumns)) % static_cast<int>(kColumns);
    const int next_row = (cur_row + dy + static_cast<int>(kRows)) % static_cast<int>(kRows);
    const auto next_idx =
        static_cast<std::size_t>(next_row) * kColumns + static_cast<std::size_t>(next_col);
    if (next_idx != selected_index_) {
      const std::size_t prev = selected_index_;
      selected_index_ = next_idx;
      invalidate_subrect(cell_screen_rect(prev));
      invalidate_subrect(cell_screen_rect(selected_index_));
      return EventOutcome::HandledNeedsRepaint;
    }
    return EventOutcome::Handled;
  }

  void commit_index(std::size_t idx) noexcept {
    const auto symbols = input::KeyboardLayout::sym_picker_symbols();
    if (idx >= symbols.size()) {
      return;
    }
    const char32_t chosen = symbols[idx];
    selected_index_ = idx;
    dismiss_silent();
    if (on_selected_) {
      on_selected_(chosen);
    }
  }

  [[nodiscard]] static constexpr foundation::Optional<std::size_t> quick_key_to_index(
      input::PhysicalKeyCode key) noexcept {
    constexpr std::array<input::PhysicalKeyCode, kSymbolCount> kQuickKeys{{
        input::PhysicalKeyCode::Q,     input::PhysicalKeyCode::W,
        input::PhysicalKeyCode::E,     input::PhysicalKeyCode::R,
        input::PhysicalKeyCode::T,     input::PhysicalKeyCode::Y,
        input::PhysicalKeyCode::U,     input::PhysicalKeyCode::I,
        input::PhysicalKeyCode::O,     input::PhysicalKeyCode::P,
        input::PhysicalKeyCode::A,     input::PhysicalKeyCode::S,
        input::PhysicalKeyCode::D,     input::PhysicalKeyCode::F,
        input::PhysicalKeyCode::G,     input::PhysicalKeyCode::H,
        input::PhysicalKeyCode::J,     input::PhysicalKeyCode::K,
        input::PhysicalKeyCode::L,     input::PhysicalKeyCode::Z,
        input::PhysicalKeyCode::X,     input::PhysicalKeyCode::C,
        input::PhysicalKeyCode::V,     input::PhysicalKeyCode::B,
        input::PhysicalKeyCode::N,     input::PhysicalKeyCode::M,
        input::PhysicalKeyCode::CurrencySpeaker,
        input::PhysicalKeyCode::Space,
    }};
    for (std::size_t i = 0U; i < kQuickKeys.size(); ++i) {
      if (kQuickKeys[i] == key) {
        return i;
      }
    }
    return foundation::kNullOpt;
  }

  [[nodiscard]] static constexpr std::string_view quick_key_legend(std::size_t idx) noexcept {
    constexpr std::array<std::string_view, kSymbolCount> kLegends{{
        "Q", "W", "E", "R", "T", "Y", "U",
        "I", "O", "P", "A", "S", "D", "F",
        "G", "H", "J", "K", "L", "Z", "X",
        "C", "V", "B", "N", "M", "$", "␣",
    }};
    return (idx < kLegends.size()) ? kLegends[idx] : std::string_view{};
  }

  void paint_picker_modal(graphics::Painter& painter, const ThemeTokens& theme) const noexcept {
    graphics::Painter::ScopedClip clip{painter, bounds()};
    if (!clip.is_visible()) {
      return;
    }
    const graphics::Rectangle card = compute_card_rect();
    if (!card.contains_rect(painter.current_clip())) {
      painter.dim_rect(bounds(), 150U);
    }

    painter.fill_rect(card, theme.colors.surface);
    painter.stroke_rect(card, theme.colors.border, 1U);

    const graphics::Rectangle hdr{card.x, card.y, card.width, kHeaderHeightPx};
    if (hdr.intersects(painter.current_clip())) {
      painter.fill_rect(hdr.inset(1), theme.colors.surface_elevated);
      painter.draw_hline(
          graphics::Point{card.x, static_cast<std::int16_t>(card.y + kHeaderHeightPx - 1)},
          card.width, theme.colors.border);
      graphics::Rectangle hdr_inner = hdr.inset(6, 0);
      const graphics::Rectangle esc_box = hdr_inner.take_right(36U);
      (void)painter.draw_text_ellipsized(esc_box, theme.typography.mono, "Esc",
                                         theme.colors.text_muted, graphics::TextEllipsisMode::None,
                                         graphics::TextAlignment::Right);
      (void)painter.draw_text_ellipsized(hdr_inner, theme.typography.bold, "Символы SYM",
                                         theme.colors.text_primary);
    }

    const auto symbols = input::KeyboardLayout::sym_picker_symbols();
    for (std::size_t idx = 0U; idx < kSymbolCount && idx < symbols.size(); ++idx) {
      const graphics::Rectangle cell = cell_screen_rect(idx);
      if (!cell.intersects(painter.current_clip())) {
        continue;
      }
      const bool focused = (idx == selected_index_);
      if (focused) {
        painter.draw_focus_cursor(cell, theme.colors.focus_border, theme.colors.focus_fill_top,
                                  theme.colors.focus_fill_bottom, theme.colors.focus_glint,
                                  cell_pressed_);
      } else {
        if ((idx % kColumns) + 1U < kColumns) {
          painter.draw_vline(
              graphics::Point{static_cast<std::int16_t>(cell.right() - 1), cell.y}, cell.height,
              theme.colors.border);
        }
        if ((idx / kColumns) + 1U < kRows) {
          painter.draw_hline(
              graphics::Point{cell.x, static_cast<std::int16_t>(cell.bottom() - 1)}, cell.width,
              theme.colors.border);
        }
      }

      char sym_utf8[5]{};
      const std::uint8_t len = foundation::utf8::encode_one(symbols[idx], sym_utf8);
      const std::string_view sym_sv{sym_utf8, len};

      const std::string_view key_sv = quick_key_legend(idx);
      if (!key_sv.empty()) {
        (void)painter.draw_text(
            graphics::Point{static_cast<std::int16_t>(cell.x + 2),
                            static_cast<std::int16_t>(cell.y + 1)},
            theme.typography.mono, key_sv,
            focused ? theme.colors.focus_glint : theme.colors.text_muted);
      }

      const graphics::Rectangle glyph_box{
          static_cast<std::int16_t>(cell.x + 8), cell.y,
          static_cast<std::uint16_t>((cell.width > 8U) ? (cell.width - 8U) : cell.width),
          cell.height};
      (void)painter.draw_text_ellipsized(
          glyph_box, theme.typography.bold, sym_sv,
          focused ? theme.colors.focus_text : theme.colors.text_primary,
          graphics::TextEllipsisMode::None, graphics::TextAlignment::Center);
    }
  }

  void paint_layer_hint_bar(graphics::Painter& painter, const ThemeTokens& theme) const noexcept {
    const graphics::Rectangle bar = hint_bar_rect();
    graphics::Painter::ScopedClip clip{painter, bar};
    if (!clip.is_visible()) {
      return;
    }
    painter.fill_rect(bar, theme.colors.chrome_background);
    painter.draw_hline(bar.origin(), bar.width, theme.colors.status_accent);

    std::string_view hint_text{};
    if (hint_for_editor_) {
      if (hint_layout_ == input::KeyboardLayoutId::RussianJcuken) {
        hint_text = "SYM: QЁ WХ EЪ RЖ TЭ YБ UЮ · ␣ RU/EN · C/X/V";
      } else if (hint_layout_ == input::KeyboardLayoutId::RussianPhonetic) {
        hint_text = "SYM: QЁ WЮ EЪ RШ TЩ YЧ UЭ · ␣ RU/EN · C/X/V";
      } else {
        hint_text = "SYM: 2xSYM №«»—…{}[] · ␣ RU/EN · A/C/X/V";
      }
    } else {
      hint_text = "SYM: H Дом · F Поиск · Bksp Назад · L Блок";
    }
    (void)painter.draw_text_ellipsized(bar.inset(6, 1), theme.typography.regular, hint_text,
                                       theme.colors.chrome_text);
  }

  ThemeTokens cached_theme_{ThemeTokens::night_obsidian_amber()};
  std::size_t selected_index_{0U};
  bool picker_open_{false};
  bool cell_pressed_{false};

  bool hint_visible_{false};
  bool hint_for_editor_{false};
  input::KeyboardLayoutId hint_layout_{input::KeyboardLayoutId::EnglishQwerty};

  input::TapSlopTracker tap_tracker_{};
  SymbolSelectedCallback on_selected_{};
  DismissedCallback on_dismissed_{};
};

}  // namespace gbx::api::user_interface
