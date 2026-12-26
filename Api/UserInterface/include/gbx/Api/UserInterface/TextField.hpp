/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   TextField.hpp
 *
 * Single-line text input widget with masking, cursor navigation, and clipboard.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <utility>

#include "gbx/Api/Graphics/BitmapFont.hpp"
#include "gbx/Api/Graphics/Painter.hpp"
#include "gbx/Api/Graphics/Point.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Size.hpp"
#include "gbx/Api/Graphics/TextMetrics.hpp"
#include "gbx/Api/Graphics/TextShaper.hpp"
#include "gbx/Api/Input/KeyModifiers.hpp"
#include "gbx/Api/Input/KeyboardEvent.hpp"
#include "gbx/Api/Input/KeyboardLayout.hpp"
#include "gbx/Api/Input/PhysicalKeyCode.hpp"
#include "gbx/Api/Input/TouchEvent.hpp"
#include "gbx/Api/Input/TrackballEvent.hpp"
#include "gbx/Api/UserInterface/ClipboardBuffer.hpp"
#include "gbx/Api/UserInterface/LayoutConstraints.hpp"
#include "gbx/Api/UserInterface/ThemeTokens.hpp"
#include "gbx/Api/UserInterface/Widget.hpp"
#include "gbx/Foundation/Function.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::api::user_interface {

enum class TextFieldEchoMode : std::uint8_t {
  Normal = 0U,
  PasswordMasked = 1U,  // Masked `*` display + zero-scrub destructor for PIN / Vault secrets
};

// Single-line zero-heap UTF-8 (`EN`/`RU`) editable text field:
//   - Grapheme-accurate cursor navigation & Backspace/Delete (`TextShaper` boundaries)
//   - 2px crisp caret (`DESIGN_SYSTEM.md` §5: "Редактирование — каретка шириной 2 px")
//   - Selection range (`Shift + Trackball Left/Right`, `Sym+A`, `Sym+C/X/V` clipboard callbacks)
//   - Password mask mode with explicit memory scrubbing (`scrub_secret()`)
//   - Inline `EN`/`RU`/`ALT`/`SYM` IME indicator pill + instant filter/search `on_changed` hook
class TextField : public Widget {
 public:
  static constexpr std::size_t kMaxBytes = 255U;
  using TextCallback = foundation::InlineFunction<void(std::string_view), 32U>;
  using ClipboardReadHook = foundation::InlineFunction<std::string_view(), 24U>;
  using ClipboardWriteHook = foundation::InlineFunction<void(std::string_view), 24U>;

  explicit TextField(WidgetId widget_id = WidgetId{20U},
                     TextFieldEchoMode echo = TextFieldEchoMode::Normal) noexcept
      : Widget(widget_id, WidgetKind::TextField,
               WidgetStateFlag::Visible | WidgetStateFlag::Enabled | WidgetStateFlag::Focusable),
        echo_mode_(echo) {}

  ~TextField() noexcept override {
    if (echo_mode_ == TextFieldEchoMode::PasswordMasked) {
      scrub_secret();
    }
  }

  [[nodiscard]] bool captures_text_input() const noexcept override {
    return is_focused() && is_enabled() && !read_only_;
  }

  void set_text(std::string_view initial_utf8) noexcept {
    const std::size_t len = foundation::utf8::safe_prefix_length(initial_utf8, kMaxBytes);
    if (len > 0U) {
      std::memcpy(buffer_.data(), initial_utf8.data(), len);
    }
    buffer_[len] = '\0';
    length_ = len;
    caret_byte_ = len;
    selection_anchor_byte_ = len;
    scroll_x_px_ = 0;
    invalidate();
  }

  [[nodiscard]] std::string_view text() const noexcept {
    return std::string_view{buffer_.data(), length_};
  }

  void set_placeholder(std::string_view hint_utf8) noexcept {
    (void)placeholder_.assign(hint_utf8);
    invalidate();
  }

  [[nodiscard]] std::string_view placeholder() const noexcept { return placeholder_.view(); }

  void set_echo_mode(TextFieldEchoMode mode) noexcept {
    echo_mode_ = mode;
    invalidate();
  }
  [[nodiscard]] TextFieldEchoMode echo_mode() const noexcept { return echo_mode_; }

  void set_read_only(bool read_only_flag) noexcept {
    read_only_ = read_only_flag;
    invalidate();
  }
  [[nodiscard]] bool is_read_only() const noexcept { return read_only_; }

  void set_ime_indicator(input::KeyboardLayoutId layout_id,
                         input::KeyModifiers modifiers = {},
                         bool show_badge = true) noexcept {
    if (show_ime_badge_ != show_badge || active_layout_ != layout_id ||
        active_modifiers_ != modifiers) {
      show_ime_badge_ = show_badge;
      active_layout_ = layout_id;
      active_modifiers_ = modifiers;
      invalidate();
    }
  }

  [[nodiscard]] bool shows_ime_badge() const noexcept { return show_ime_badge_; }

  void set_on_changed(TextCallback callback) noexcept { on_changed_ = std::move(callback); }
  void set_on_submitted(TextCallback callback) noexcept { on_submitted_ = std::move(callback); }

  void set_clipboard_hooks(ClipboardReadHook reader, ClipboardWriteHook writer) noexcept {
    clipboard_read_ = std::move(reader);
    clipboard_write_ = std::move(writer);
  }

  [[nodiscard]] std::size_t caret_byte_offset() const noexcept { return caret_byte_; }

  void set_caret_byte_offset(std::size_t offset) noexcept {
    const std::size_t clamped = foundation::utf8::safe_prefix_length(text(), offset);
    caret_byte_ = clamped;
    selection_anchor_byte_ = clamped;
    invalidate();
  }

  [[nodiscard]] bool has_selection() const noexcept {
    return selection_anchor_byte_ != caret_byte_;
  }

  [[nodiscard]] std::string_view selected_text() const noexcept {
    if (!has_selection()) {
      return {};
    }
    const std::size_t lo =
        (selection_anchor_byte_ < caret_byte_) ? selection_anchor_byte_ : caret_byte_;
    const std::size_t hi =
        (selection_anchor_byte_ > caret_byte_) ? selection_anchor_byte_ : caret_byte_;
    return text().substr(lo, hi - lo);
  }

  void select_all() noexcept {
    selection_anchor_byte_ = 0U;
    caret_byte_ = length_;
    invalidate();
  }

  // Wipes underlying secret buffer bytes deterministically (DESIGN_SYSTEM.md §7 PIN/Vault rule).
  void scrub_secret() noexcept {
    volatile char* dst = buffer_.data();
    for (std::size_t i = 0U; i < buffer_.size(); ++i) {
      dst[i] = '\0';
    }
    std::atomic_signal_fence(std::memory_order_seq_cst);
    length_ = 0U;
    caret_byte_ = 0U;
    selection_anchor_byte_ = 0U;
    scroll_x_px_ = 0;
    invalidate();
  }

  // Atomically replaces up to `previous_graphemes` preceding committed graphemes with `snippet`
  // (used by `InputMethodEngine` for 420ms press-and-hold uppercase `a -> A` and `RussianTranslit`
  // digraph composition `з + h -> ж`).
  bool replace_previous_graphemes_with_utf8(std::uint8_t previous_graphemes,
                                            std::string_view snippet) noexcept {
    if (read_only_) {
      return false;
    }
    if (has_selection()) {
      delete_selection_internal();
    } else if (previous_graphemes > 0U && caret_byte_ > 0U) {
      std::size_t erase_from = caret_byte_;
      for (std::uint8_t step = 0U; step < previous_graphemes && erase_from > 0U; ++step) {
        erase_from = graphics::TextShaper::previous_grapheme_boundary(text(), erase_from);
      }
      erase_byte_range(erase_from, caret_byte_);
      caret_byte_ = erase_from;
      selection_anchor_byte_ = caret_byte_;
    }
    if (snippet.empty()) {
      notify_changed();
      return true;
    }
    const std::size_t free_space = kMaxBytes - length_;
    const std::size_t insert_len = foundation::utf8::safe_prefix_length(snippet, free_space);
    if (insert_len == 0U) {
      notify_changed();
      return false;
    }
    if (caret_byte_ < length_) {
      std::memmove(buffer_.data() + caret_byte_ + insert_len, buffer_.data() + caret_byte_,
                   length_ - caret_byte_);
    }
    std::memcpy(buffer_.data() + caret_byte_, snippet.data(), insert_len);
    length_ += insert_len;
    buffer_[length_] = '\0';
    caret_byte_ += insert_len;
    selection_anchor_byte_ = caret_byte_;
    notify_changed();
    return true;
  }

  bool insert_utf8(std::string_view snippet) noexcept {
    if (read_only_ || snippet.empty()) {
      return false;
    }
    if (has_selection()) {
      delete_selection_internal();
    }
    const std::size_t free_space = kMaxBytes - length_;
    const std::size_t insert_len = foundation::utf8::safe_prefix_length(snippet, free_space);
    if (insert_len == 0U) {
      return false;
    }
    if (caret_byte_ < length_) {
      std::memmove(buffer_.data() + caret_byte_ + insert_len, buffer_.data() + caret_byte_,
                   length_ - caret_byte_);
    }
    std::memcpy(buffer_.data() + caret_byte_, snippet.data(), insert_len);
    length_ += insert_len;
    buffer_[length_] = '\0';
    caret_byte_ += insert_len;
    selection_anchor_byte_ = caret_byte_;
    notify_changed();
    return true;
  }

  bool backspace_grapheme() noexcept {
    if (read_only_) {
      return false;
    }
    if (has_selection()) {
      delete_selection_internal();
      notify_changed();
      return true;
    }
    if (caret_byte_ == 0U) {
      return false;
    }
    const std::size_t prev = graphics::TextShaper::previous_grapheme_boundary(text(), caret_byte_);
    erase_byte_range(prev, caret_byte_);
    caret_byte_ = prev;
    selection_anchor_byte_ = caret_byte_;
    notify_changed();
    return true;
  }

  bool delete_forward_grapheme() noexcept {
    if (read_only_) {
      return false;
    }
    if (has_selection()) {
      delete_selection_internal();
      notify_changed();
      return true;
    }
    if (caret_byte_ >= length_) {
      return false;
    }
    const std::size_t next = graphics::TextShaper::next_grapheme_boundary(text(), caret_byte_);
    erase_byte_range(caret_byte_, next);
    selection_anchor_byte_ = caret_byte_;
    notify_changed();
    return true;
  }

  [[nodiscard]] graphics::Size measure(BoxConstraints constraints,
                                       const ThemeTokens& theme) noexcept override {
    const auto h = static_cast<std::uint16_t>(theme.typography.regular.line_height() + 8U);
    return constraints.constrain(graphics::Size{constraints.max_width, h});
  }

  void layout(graphics::Rectangle assigned_bounds, const ThemeTokens& theme) noexcept override {
    cached_font_ = theme.typography.regular;
    cached_caret_width_px_ = theme.geometry.caret_width_px;
    Widget::layout(assigned_bounds, theme);
  }

  void paint(graphics::Painter& painter, const ThemeTokens& theme) noexcept override {
    if (!is_visible() || bounds().is_empty()) {
      return;
    }
    cached_font_ = theme.typography.regular;
    cached_caret_width_px_ = theme.geometry.caret_width_px;
    graphics::Painter::ScopedClip clip{painter, bounds()};
    if (!clip.is_visible()) {
      return;
    }

    painter.fill_rect(bounds(), theme.colors.surface_elevated);
    painter.stroke_rect(
        bounds(), is_focused() ? theme.colors.focus_fill_top : theme.colors.border, 1U);

    graphics::Rectangle inner = bounds().inset(4, 2);

    // Optional trailing `EN`/`RU`/`ALT`/`SYM` pill inside the input box.
    if (show_ime_badge_ && inner.width > 38U) {
      const std::string_view mod_b = active_modifiers_.indicator_badge();
      const std::string_view pill_txt =
          !mod_b.empty() ? mod_b : input::KeyboardLayout::short_badge(active_layout_);
      const graphics::Rectangle pill = inner.take_right(26U).inset(0, 1);
      painter.fill_rounded_rect(
          pill, 2U, !mod_b.empty() ? theme.colors.status_accent : theme.colors.border);
      (void)painter.draw_text_ellipsized(
          pill, theme.typography.bold, pill_txt,
          !mod_b.empty() ? graphics::colors::kBlack : theme.colors.text_primary,
          graphics::TextEllipsisMode::None, graphics::TextAlignment::Center);
      (void)inner.take_right(3U);
    }

    if (inner.is_empty()) {
      return;
    }

    // Build masked representation on stack when `PasswordMasked` is active.
    std::array<char, kMaxBytes + 1U> masked_buf{};
    std::string_view rendered_view = text();
    std::size_t rendered_caret_byte = caret_byte_;
    std::size_t rendered_anchor_byte = selection_anchor_byte_;

    if (echo_mode_ == TextFieldEchoMode::PasswordMasked && length_ > 0U) {
      const std::size_t total_cp = foundation::utf8::count_codepoints(text());
      const std::size_t clamped_cp = (total_cp <= kMaxBytes) ? total_cp : kMaxBytes;
      for (std::size_t i = 0U; i < clamped_cp; ++i) {
        masked_buf[i] = '*';
      }
      rendered_view = std::string_view{masked_buf.data(), clamped_cp};
      rendered_caret_byte = foundation::utf8::count_codepoints(text().substr(0U, caret_byte_));
      rendered_anchor_byte =
          foundation::utf8::count_codepoints(text().substr(0U, selection_anchor_byte_));
    }

    const std::int16_t caret_rel_x = graphics::TextShaper::caret_x_for_byte_offset(
        theme.typography.regular, rendered_view, rendered_caret_byte);
    const auto viewport_w = static_cast<std::int16_t>(
        (inner.width > theme.geometry.caret_width_px)
            ? (inner.width - theme.geometry.caret_width_px)
            : inner.width);
    if (caret_rel_x - scroll_x_px_ > viewport_w) {
      scroll_x_px_ = static_cast<std::int16_t>(caret_rel_x - viewport_w);
    } else if (caret_rel_x < scroll_x_px_) {
      scroll_x_px_ = caret_rel_x;
    }

    graphics::Painter::ScopedClip text_clip{painter, inner};
    if (!text_clip.is_visible()) {
      return;
    }

    const auto text_y = static_cast<std::int16_t>(
        inner.y + ((inner.height > theme.typography.regular.line_height())
                       ? ((inner.height - theme.typography.regular.line_height()) / 2U)
                       : 0U));

    if (length_ == 0U && !placeholder_.empty()) {
      (void)painter.draw_text(graphics::Point{inner.x, text_y}, theme.typography.regular,
                              placeholder_.view(), theme.colors.text_muted);
    } else if (length_ > 0U) {
      if (is_focused() && rendered_anchor_byte != rendered_caret_byte) {
        const std::int16_t anchor_x = graphics::TextShaper::caret_x_for_byte_offset(
            theme.typography.regular, rendered_view, rendered_anchor_byte);
        const std::int16_t sel_l = (anchor_x < caret_rel_x) ? anchor_x : caret_rel_x;
        const std::int16_t sel_r = (anchor_x > caret_rel_x) ? anchor_x : caret_rel_x;
        painter.fill_rect(
            graphics::Rectangle{
                graphics::Point::saturate_i16(inner.x + sel_l - scroll_x_px_),
                text_y,
                static_cast<std::uint16_t>(sel_r - sel_l),
                theme.typography.regular.line_height(),
            },
            theme.colors.focus_fill_top);
      }
      (void)painter.draw_text(
          graphics::Point{graphics::Point::saturate_i16(inner.x - scroll_x_px_), text_y},
          theme.typography.regular, rendered_view,
          is_enabled() ? theme.colors.text_primary : theme.colors.text_disabled);
    }

    // 2px crisp caret (`DESIGN_SYSTEM.md` §5).
    if (is_focused() && !read_only_) {
      painter.fill_rect(
          graphics::Rectangle{
              graphics::Point::saturate_i16(inner.x + caret_rel_x - scroll_x_px_),
              text_y,
              theme.geometry.caret_width_px,
              theme.typography.regular.line_height(),
          },
          theme.colors.focus_fill_top);
    }
  }

  [[nodiscard]] EventOutcome on_key_event(const input::KeyboardEvent& event) noexcept override {
    if (!is_enabled() || !event.is_press_or_repeat() || event.woke_from_sleep) {
      return EventOutcome::Ignored;
    }

    const bool shift_held = event.modifiers.is_shift_active();

    // `Sym + A/C/X/V` clipboard & selection chords (`DESIGN_SYSTEM.md` §5).
    if (event.is_press() && event.modifiers.is_sym_active() && !event.modifiers.is_alt_active() &&
        !event.modifiers.is_ctrl_active()) {
      if (event.physical_key == input::PhysicalKeyCode::A) {
        select_all();
        return EventOutcome::HandledNeedsRepaint;
      }
      if (event.physical_key == input::PhysicalKeyCode::C &&
          echo_mode_ != TextFieldEchoMode::PasswordMasked) {
        if (has_selection()) {
          const std::string_view sel = selected_text();
          ClipboardBuffer::write(sel);
          if (clipboard_write_) {
            clipboard_write_(sel);
          }
        }
        return EventOutcome::Handled;
      }
      if (event.physical_key == input::PhysicalKeyCode::X && !read_only_ &&
          echo_mode_ != TextFieldEchoMode::PasswordMasked) {
        if (has_selection()) {
          const std::string_view sel = selected_text();
          ClipboardBuffer::write(sel);
          if (clipboard_write_) {
            clipboard_write_(sel);
          }
          delete_selection_internal();
          notify_changed();
          return EventOutcome::HandledNeedsRepaint;
        }
        return EventOutcome::Handled;
      }
      if (event.physical_key == input::PhysicalKeyCode::V && !read_only_) {
        const std::string_view clip =
            clipboard_read_ ? clipboard_read_() : ClipboardBuffer::read();
        if (!clip.empty()) {
          return insert_utf8(clip) ? EventOutcome::HandledNeedsRepaint : EventOutcome::Handled;
        }
        return EventOutcome::Handled;
      }
    }

    switch (event.physical_key) {
      case input::PhysicalKeyCode::Backspace:
        if (!event.modifiers.is_sym_active()) {
          return backspace_grapheme() ? EventOutcome::HandledNeedsRepaint : EventOutcome::Handled;
        }
        return EventOutcome::Ignored;
      case input::PhysicalKeyCode::Delete:
        return delete_forward_grapheme() ? EventOutcome::HandledNeedsRepaint
                                         : EventOutcome::Handled;
      case input::PhysicalKeyCode::TrackballLeft:
        if (event.modifiers.is_alt_active()) {
          return EventOutcome::Ignored;
        }
        return move_caret_horizontal(-1, shift_held) ? EventOutcome::HandledNeedsRepaint
                                                     : EventOutcome::Handled;
      case input::PhysicalKeyCode::TrackballRight:
        if (event.modifiers.is_alt_active()) {
          return EventOutcome::Ignored;
        }
        return move_caret_horizontal(1, shift_held) ? EventOutcome::HandledNeedsRepaint
                                                    : EventOutcome::Handled;
      case input::PhysicalKeyCode::Enter:
        if (event.is_press() && on_submitted_) {
          on_submitted_(text());
          return EventOutcome::HandledNeedsRepaint;
        }
        return EventOutcome::Ignored;
      default:
        break;
    }

    if (event.has_text() && event.translated_codepoint_utf32 != U'\n' &&
        !event.modifiers.is_ctrl_active() && !event.modifiers.is_fn_active()) {
      if (event.replace_previous_graphemes > 0U) {
        return replace_previous_graphemes_with_utf8(event.replace_previous_graphemes,
                                                    event.utf8_view())
                   ? EventOutcome::HandledNeedsRepaint
                   : EventOutcome::Handled;
      }
      return insert_utf8(event.utf8_view()) ? EventOutcome::HandledNeedsRepaint
                                            : EventOutcome::Handled;
    }
    return EventOutcome::Ignored;
  }

  [[nodiscard]] EventOutcome on_trackball_event(
      const input::TrackballEvent& event) noexcept override {
    if (!is_enabled() || event.woke_from_sleep || event.delta_x == 0) {
      return EventOutcome::Ignored;
    }
    return move_caret_horizontal(event.delta_x, event.is_range_selection())
               ? EventOutcome::HandledNeedsRepaint
               : EventOutcome::Handled;
  }

  [[nodiscard]] EventOutcome on_touch_event(const input::TouchEvent& event) noexcept override {
    if (!is_visible() || !is_enabled() || event.woke_from_sleep) {
      tap_tracker_.reset();
      return EventOutcome::Ignored;
    }
    bool tracking = false;
    const auto tap_pt = tap_tracker_.feed(event, bounds(), &tracking);
    if (!tap_pt.has_value()) {
      return tracking ? EventOutcome::Handled : EventOutcome::Ignored;
    }

    graphics::Rectangle inner = bounds().inset(4, 2);
    if (show_ime_badge_ && inner.width > 38U) {
      (void)inner.take_right(26U);
      (void)inner.take_right(3U);
    }
    const auto local_x =
        static_cast<std::int16_t>((tap_pt.value().x - inner.x) + scroll_x_px_);

    if (echo_mode_ == TextFieldEchoMode::PasswordMasked && length_ > 0U) {
      std::array<char, kMaxBytes + 1U> masked_buf{};
      const std::size_t total_cp = foundation::utf8::count_codepoints(text());
      const std::size_t clamped_cp = (total_cp <= kMaxBytes) ? total_cp : kMaxBytes;
      for (std::size_t i = 0U; i < clamped_cp; ++i) {
        masked_buf[i] = '*';
      }
      const std::string_view masked_view{masked_buf.data(), clamped_cp};
      const graphics::CaretHitTestResult hit =
          graphics::TextShaper::hit_test_line(cached_font_, masked_view, local_x);
      std::size_t byte_pos = 0U;
      for (std::size_t cp_idx = 0U; cp_idx < hit.byte_offset && byte_pos < length_; ++cp_idx) {
        const auto dec = foundation::utf8::decode_one(text().substr(byte_pos));
        byte_pos += (dec.byte_length == 0U) ? 1U : dec.byte_length;
      }
      set_caret_byte_offset(byte_pos);
      return EventOutcome::HandledNeedsRepaint;
    }

    const graphics::CaretHitTestResult hit =
        graphics::TextShaper::hit_test_line(cached_font_, text(), local_x);
    set_caret_byte_offset(hit.byte_offset);
    return EventOutcome::HandledNeedsRepaint;
  }

 private:
  bool move_caret_horizontal(int step_dir, bool extend_selection) noexcept {
    std::size_t next = caret_byte_;
    if (step_dir < 0) {
      if (!extend_selection && has_selection()) {
        next = (selection_anchor_byte_ < caret_byte_) ? selection_anchor_byte_ : caret_byte_;
      } else {
        next = graphics::TextShaper::previous_grapheme_boundary(text(), caret_byte_);
      }
    } else if (step_dir > 0) {
      if (!extend_selection && has_selection()) {
        next = (selection_anchor_byte_ > caret_byte_) ? selection_anchor_byte_ : caret_byte_;
      } else {
        next = graphics::TextShaper::next_grapheme_boundary(text(), caret_byte_);
      }
    }
    const bool changed = (next != caret_byte_) || (!extend_selection && has_selection());
    caret_byte_ = next;
    if (!extend_selection) {
      selection_anchor_byte_ = caret_byte_;
    }
    if (changed) {
      invalidate();
    }
    return changed;
  }

  void erase_byte_range(std::size_t start_b, std::size_t end_b) noexcept {
    if (end_b <= start_b || end_b > length_) {
      return;
    }
    const std::size_t tail = length_ - end_b;
    if (tail > 0U) {
      std::memmove(buffer_.data() + start_b, buffer_.data() + end_b, tail);
    }
    length_ -= (end_b - start_b);
    buffer_[length_] = '\0';
  }

  void delete_selection_internal() noexcept {
    const std::size_t lo =
        (selection_anchor_byte_ < caret_byte_) ? selection_anchor_byte_ : caret_byte_;
    const std::size_t hi =
        (selection_anchor_byte_ > caret_byte_) ? selection_anchor_byte_ : caret_byte_;
    erase_byte_range(lo, hi);
    caret_byte_ = lo;
    selection_anchor_byte_ = lo;
  }

  void notify_changed() noexcept {
    invalidate();
    if (on_changed_) {
      on_changed_(text());
    }
  }

  std::array<char, kMaxBytes + 1U> buffer_{};
  std::size_t length_{0U};
  std::size_t caret_byte_{0U};
  std::size_t selection_anchor_byte_{0U};
  std::int16_t scroll_x_px_{0};

  foundation::StaticString<63U> placeholder_{};
  TextFieldEchoMode echo_mode_{TextFieldEchoMode::Normal};
  bool read_only_{false};

  bool show_ime_badge_{true};
  input::KeyboardLayoutId active_layout_{input::KeyboardLayoutId::EnglishQwerty};
  input::KeyModifiers active_modifiers_{};
  graphics::BitmapFont cached_font_{
      graphics::BitmapFont::builtin_fallback_mono(graphics::SystemFontRole::Regular12)};
  std::uint8_t cached_caret_width_px_{2U};
  input::TapSlopTracker tap_tracker_{};

  TextCallback on_changed_{};
  TextCallback on_submitted_{};
  ClipboardReadHook clipboard_read_{};
  ClipboardWriteHook clipboard_write_{};
};

}  // namespace gbx::api::user_interface
