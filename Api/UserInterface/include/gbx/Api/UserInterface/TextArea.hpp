/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   TextArea.hpp
 *
 * Multi-line editable text area with cursor movement, wrapping, and selection.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Graphics/BitmapFont.hpp"
#include "gbx/Api/Graphics/Painter.hpp"
#include "gbx/Api/Graphics/Point.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Size.hpp"
#include "gbx/Api/Graphics/TextMetrics.hpp"
#include "gbx/Api/Graphics/TextShaper.hpp"
#include "gbx/Api/Input/GestureRecognizer.hpp"
#include "gbx/Api/Input/KeyboardEvent.hpp"
#include "gbx/Api/Input/PhysicalKeyCode.hpp"
#include "gbx/Api/Input/TouchEvent.hpp"
#include "gbx/Api/Input/TrackballEvent.hpp"
#include "gbx/Api/UserInterface/ClipboardBuffer.hpp"
#include "gbx/Api/UserInterface/ThemeTokens.hpp"
#include "gbx/Api/UserInterface/Widget.hpp"
#include "gbx/Foundation/Function.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::api::user_interface {

// Multi-line zero-heap UTF-8 (`EN`/`RU`) editor & Markdown/ebook/mail reader viewport:
//   - Wraps ASCII & Cyrillic text via `graphics::TextShaper::step_next_wrapped_line` using a
//     decimated 64-checkpoint line index + 256-line sliding window cache (zero heap, zero 256-line
//     document truncation across arbitrary-size `bind_read_only_document()` chapters AND full
//     4095-byte inline buffers at `1x` or `2x` `LargePrint`)
//   - Pixel-X preserving vertical caret navigation across mixed ASCII/Cyrillic lines
//   - `Shift + Trackball` range selection, `Sym + A/C/X/V` select-all & clipboard copy/cut/paste,
//     `Backspace` / `Delete` grapheme editing, IME `replace_previous_graphemes` composition,
//     touch tap caret placement, and kinetic touch scroll inertia
class TextArea : public Widget {
 public:
  static constexpr std::size_t kInlineBufferCapacity = 4095U;
  static constexpr std::size_t kMaxWrappedLines = 256U;
  static constexpr std::size_t kMaxLineCheckpoints = 64U;

  using ModifiedChangedCallback = foundation::InlineFunction<void(bool), 24U>;
  using ClipboardReadHook = foundation::InlineFunction<std::string_view(), 24U>;
  using ClipboardWriteHook = foundation::InlineFunction<void(std::string_view), 24U>;

  explicit TextArea(WidgetId widget_id = WidgetId{21U}, bool editable = true) noexcept
      : Widget(widget_id, WidgetKind::TextArea,
               WidgetStateFlag::Visible | WidgetStateFlag::Enabled | WidgetStateFlag::Focusable),
        editable_(editable) {}

  [[nodiscard]] bool captures_text_input() const noexcept override {
    return is_focused() && is_enabled() && editable_;
  }

  void set_editable(bool can_edit) noexcept {
    if (editable_ != can_edit) {
      editable_ = can_edit;
      lines_dirty_ = true;
      invalidate();
    }
  }
  [[nodiscard]] bool is_editable() const noexcept { return editable_; }

  void set_show_line_numbers(bool show_gutter) noexcept {
    if (show_line_numbers_ != show_gutter) {
      show_line_numbers_ = show_gutter;
      lines_dirty_ = true;
      invalidate();
    }
  }
  [[nodiscard]] bool show_line_numbers() const noexcept { return show_line_numbers_; }

  void set_monospace_font_enabled(bool mono) noexcept {
    if (use_monospace_ != mono) {
      use_monospace_ = mono;
      lines_dirty_ = true;
      invalidate();
    }
  }

  // DESIGN_SYSTEM.md §4: `scale == 2` doubles the glyph mask for large-print ebook reading
  // while preserving byte-offset bookmarks across font scale switches!
  void set_reading_scale(std::uint8_t scale) noexcept {
    const std::uint8_t clamped = (scale >= 2U) ? 2U : 1U;
    if (pixel_scale_ != clamped) {
      const std::size_t anchor_byte = top_visible_byte_offset();
      pixel_scale_ = clamped;
      lines_dirty_ = true;
      pending_restore_byte_ = anchor_byte;
      has_pending_restore_ = true;
      preferred_caret_x_px_ = -1;
      invalidate();
    }
  }
  [[nodiscard]] std::uint8_t reading_scale() const noexcept { return pixel_scale_; }

  // Copies text into the mutable inline editing buffer and resets the modified indicator.
  void set_text(std::string_view initial_utf8) noexcept {
    external_read_only_view_ = {};
    using_external_view_ = false;
    const std::size_t len =
        foundation::utf8::safe_prefix_length(initial_utf8, kInlineBufferCapacity);
    if (len > 0U) {
      std::memcpy(buffer_.data(), initial_utf8.data(), len);
    }
    buffer_[len] = '\0';
    length_ = len;
    caret_byte_ = len;
    selection_anchor_byte_ = len;
    preferred_caret_x_px_ = -1;
    top_line_ = 0U;
    set_modified_state(false);
    lines_dirty_ = true;
    invalidate();
  }

  // Binds a zero-copy read-only UTF-8 view (e.g. mapped SD book chapter or cached RSS/Mail body)
  // of arbitrary byte length without truncating beyond 256 lines.
  void bind_read_only_document(std::string_view document_utf8,
                               std::size_t initial_byte_bookmark = 0U) noexcept {
    external_read_only_view_ = document_utf8;
    using_external_view_ = true;
    editable_ = false;
    const std::size_t clamped_bm =
        foundation::utf8::safe_prefix_length(document_utf8, initial_byte_bookmark);
    caret_byte_ = clamped_bm;
    selection_anchor_byte_ = clamped_bm;
    preferred_caret_x_px_ = -1;
    top_line_ = 0U;
    pending_restore_byte_ = clamped_bm;
    has_pending_restore_ = (clamped_bm > 0U);
    set_modified_state(false);
    lines_dirty_ = true;
    invalidate();
  }

  [[nodiscard]] std::string_view text() const noexcept {
    return using_external_view_ ? external_read_only_view_
                                : std::string_view{buffer_.data(), length_};
  }

  // DESIGN_SYSTEM.md §7 Notes rule: "После успешной записи снять индикатор изменений."
  [[nodiscard]] bool is_modified() const noexcept { return modified_; }
  void mark_saved() noexcept { set_modified_state(false); }

  void set_on_modified_changed(ModifiedChangedCallback callback) noexcept {
    on_modified_changed_ = std::move(callback);
  }

  void set_clipboard_hooks(ClipboardReadHook reader, ClipboardWriteHook writer) noexcept {
    clipboard_read_ = std::move(reader);
    clipboard_write_ = std::move(writer);
  }

  [[nodiscard]] std::size_t caret_byte_offset() const noexcept { return caret_byte_; }
  void set_caret_byte_offset(std::size_t offset) noexcept {
    const std::size_t clamped = foundation::utf8::safe_prefix_length(text(), offset);
    caret_byte_ = clamped;
    selection_anchor_byte_ = clamped;
    preferred_caret_x_px_ = -1;
    ensure_caret_visible_pending_ = true;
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
    const std::string_view doc = text();
    if (lo >= doc.size()) {
      return {};
    }
    const std::size_t capped_hi = (hi <= doc.size()) ? hi : doc.size();
    return doc.substr(lo, capped_hi - lo);
  }

  void select_all() noexcept {
    selection_anchor_byte_ = 0U;
    caret_byte_ = text().size();
    preferred_caret_x_px_ = -1;
    invalidate();
  }

  void clear_selection() noexcept {
    if (selection_anchor_byte_ != caret_byte_) {
      selection_anchor_byte_ = caret_byte_;
      invalidate();
    }
  }

  [[nodiscard]] std::size_t top_line_index() const noexcept {
    ensure_reflowed_const();
    return top_line_;
  }

  [[nodiscard]] std::size_t total_line_count() const noexcept {
    ensure_reflowed_const();
    return total_line_count_;
  }

  [[nodiscard]] std::size_t top_visible_byte_offset() const noexcept {
    ensure_reflowed_const();
    if (top_line_ >= total_line_count_) {
      return 0U;
    }
    ensure_window_covers(top_line_, 1U);
    return span_for_global_line(top_line_).byte_offset;
  }

  void scroll_to_byte_offset(std::size_t target_byte) noexcept {
    pending_restore_byte_ = foundation::utf8::safe_prefix_length(text(), target_byte);
    has_pending_restore_ = true;
    if (!lines_dirty_) {
      top_line_ = locate_line_for_byte(pending_restore_byte_);
      has_pending_restore_ = false;
      clamp_scroll();
    }
    invalidate();
  }

  bool insert_utf8(std::string_view snippet) noexcept {
    if (!editable_ || using_external_view_ || snippet.empty()) {
      return false;
    }
    if (has_selection()) {
      delete_selection_internal();
    }
    const std::size_t free_bytes = kInlineBufferCapacity - length_;
    const std::size_t ins = foundation::utf8::safe_prefix_length(snippet, free_bytes);
    if (ins == 0U) {
      return false;
    }
    if (caret_byte_ < length_) {
      std::memmove(buffer_.data() + caret_byte_ + ins, buffer_.data() + caret_byte_,
                   length_ - caret_byte_);
    }
    std::memcpy(buffer_.data() + caret_byte_, snippet.data(), ins);
    length_ += ins;
    buffer_[length_] = '\0';
    caret_byte_ += ins;
    selection_anchor_byte_ = caret_byte_;
    preferred_caret_x_px_ = -1;
    lines_dirty_ = true;
    ensure_caret_visible_pending_ = true;
    set_modified_state(true);
    invalidate();
    return true;
  }

  // Atomically replaces `previous_graphemes` preceding committed graphemes with `snippet`
  // (420ms press-and-hold uppercase `a -> A` and `RussianTranslit` digraphs `з + h -> ж`).
  bool replace_previous_graphemes_with_utf8(std::uint8_t previous_graphemes,
                                            std::string_view snippet) noexcept {
    if (!editable_ || using_external_view_) {
      return false;
    }
    if (has_selection()) {
      delete_selection_internal();
    } else if (previous_graphemes > 0U && caret_byte_ > 0U) {
      std::size_t erase_from = caret_byte_;
      for (std::uint8_t step = 0U; step < previous_graphemes && erase_from > 0U; ++step) {
        erase_from = previous_grapheme_or_crlf(text(), erase_from);
      }
      erase_byte_range(erase_from, caret_byte_);
      caret_byte_ = erase_from;
      selection_anchor_byte_ = caret_byte_;
    }
    if (!snippet.empty()) {
      const std::size_t free_bytes = kInlineBufferCapacity - length_;
      const std::size_t ins = foundation::utf8::safe_prefix_length(snippet, free_bytes);
      if (ins > 0U) {
        if (caret_byte_ < length_) {
          std::memmove(buffer_.data() + caret_byte_ + ins, buffer_.data() + caret_byte_,
                       length_ - caret_byte_);
        }
        std::memcpy(buffer_.data() + caret_byte_, snippet.data(), ins);
        length_ += ins;
        buffer_[length_] = '\0';
        caret_byte_ += ins;
        selection_anchor_byte_ = caret_byte_;
      }
    }
    preferred_caret_x_px_ = -1;
    lines_dirty_ = true;
    ensure_caret_visible_pending_ = true;
    set_modified_state(true);
    invalidate();
    return true;
  }

  bool backspace_grapheme() noexcept {
    if (!editable_ || using_external_view_) {
      return false;
    }
    if (has_selection()) {
      delete_selection_internal();
      preferred_caret_x_px_ = -1;
      lines_dirty_ = true;
      ensure_caret_visible_pending_ = true;
      set_modified_state(true);
      invalidate();
      return true;
    }
    if (caret_byte_ == 0U) {
      return false;
    }
    const std::size_t prev = previous_grapheme_or_crlf(text(), caret_byte_);
    erase_byte_range(prev, caret_byte_);
    caret_byte_ = prev;
    selection_anchor_byte_ = caret_byte_;
    preferred_caret_x_px_ = -1;
    lines_dirty_ = true;
    ensure_caret_visible_pending_ = true;
    set_modified_state(true);
    invalidate();
    return true;
  }

  bool delete_forward_grapheme() noexcept {
    if (!editable_ || using_external_view_) {
      return false;
    }
    if (has_selection()) {
      delete_selection_internal();
      preferred_caret_x_px_ = -1;
      lines_dirty_ = true;
      ensure_caret_visible_pending_ = true;
      set_modified_state(true);
      invalidate();
      return true;
    }
    if (caret_byte_ >= length_) {
      return false;
    }
    const std::size_t next = next_grapheme_or_crlf(text(), caret_byte_);
    erase_byte_range(caret_byte_, next);
    selection_anchor_byte_ = caret_byte_;
    preferred_caret_x_px_ = -1;
    lines_dirty_ = true;
    ensure_caret_visible_pending_ = true;
    set_modified_state(true);
    invalidate();
    return true;
  }

  void layout(graphics::Rectangle assigned_bounds, const ThemeTokens& theme) noexcept override {
    if (bounds().extent() != assigned_bounds.extent()) {
      lines_dirty_ = true;
    }
    cached_theme_ = theme;
    Widget::layout(assigned_bounds, theme);
    reflow_if_needed(theme);
  }

  void paint(graphics::Painter& painter, const ThemeTokens& theme) noexcept override {
    if (!is_visible() || bounds().is_empty()) {
      return;
    }
    cached_theme_ = theme;
    reflow_if_needed(theme);

    graphics::Painter::ScopedClip clip{painter, bounds()};
    if (!clip.is_visible()) {
      return;
    }

    painter.fill_rect(bounds(), theme.colors.surface);

    const graphics::BitmapFont& active_font = cached_font_;
    const std::uint16_t row_h = cached_row_h_;
    const std::size_t vis_cap = cached_vis_lines_;
    const std::uint16_t gutter_w = show_line_numbers_ ? 24U : 0U;

    if (show_line_numbers_ && bounds().width > gutter_w) {
      const graphics::Rectangle gutter_box{bounds().x, bounds().y, gutter_w, bounds().height};
      painter.fill_rect(gutter_box, theme.colors.surface_elevated);
      painter.draw_vline(
          graphics::Point{static_cast<std::int16_t>(bounds().x + gutter_w - 1U), bounds().y},
          bounds().height, theme.colors.border);
    }

    const std::int16_t text_left =
        static_cast<std::int16_t>(bounds().x + static_cast<std::int16_t>(gutter_w) + 6);
    const std::string_view doc = text();
    const std::size_t caret_line = locate_line_for_byte(caret_byte_);
    ensure_window_covers(top_line_, vis_cap + 2U);

    const bool draw_sel = is_focused() && has_selection();
    const std::size_t sel_lo =
        (selection_anchor_byte_ < caret_byte_) ? selection_anchor_byte_ : caret_byte_;
    const std::size_t sel_hi =
        (selection_anchor_byte_ > caret_byte_) ? selection_anchor_byte_ : caret_byte_;
    const std::uint16_t glyph_h =
        static_cast<std::uint16_t>(active_font.line_height() * pixel_scale_);

    for (std::size_t vis = 0U; vis <= vis_cap; ++vis) {
      const std::size_t idx = top_line_ + vis;
      if (idx >= total_line_count_) {
        break;
      }
      const auto row_y =
          graphics::Point::saturate_i16(bounds().top() + 2 + static_cast<std::int32_t>(vis * row_h));
      if (row_y >= bounds().bottom()) {
        break;
      }

      if (show_line_numbers_) {
        foundation::StaticString<7U> num{};
        (void)num.append_unsigned(idx + 1U);
        (void)painter.draw_text_ellipsized(
            graphics::Rectangle{bounds().x, row_y, static_cast<std::uint16_t>(gutter_w - 3U),
                                row_h},
            theme.typography.mono, num.view(), theme.colors.text_muted,
            graphics::TextEllipsisMode::None, graphics::TextAlignment::Right,
            graphics::VerticalTextAlignment::Top);
      }

      const graphics::TextLineSpan line_span = span_for_global_line(idx);
      const std::string_view line_sv = line_span.slice(doc);
      const std::size_t line_end_b = line_span.byte_offset + line_span.byte_length;

      if (draw_sel && sel_hi > line_span.byte_offset &&
          (sel_lo < line_end_b || (sel_lo == line_end_b && line_span.terminated_by_newline))) {
        const std::size_t rel_s0 =
            (sel_lo > line_span.byte_offset) ? (sel_lo - line_span.byte_offset) : 0U;
        const std::size_t rel_s1 =
            (sel_hi < line_end_b) ? (sel_hi - line_span.byte_offset) : line_span.byte_length;
        const std::int16_t sx0 = graphics::TextShaper::caret_x_for_byte_offset(
            active_font, line_sv, rel_s0, pixel_scale_);
        std::int16_t sx1 = graphics::TextShaper::caret_x_for_byte_offset(
            active_font, line_sv, rel_s1, pixel_scale_);
        if (sel_hi > line_end_b && line_span.terminated_by_newline) {
          sx1 = graphics::Point::saturate_i16(
              static_cast<std::int32_t>(sx1) +
              static_cast<std::int32_t>(active_font.metrics().average_advance_px * pixel_scale_));
        }
        if (sx1 > sx0) {
          painter.fill_rect(
              graphics::Rectangle{graphics::Point::saturate_i16(text_left + sx0), row_y,
                                  static_cast<std::uint16_t>(sx1 - sx0), glyph_h},
              theme.colors.focus_fill_top);
        }
      }

      const std::uint16_t drawn_w = painter.draw_text(
          graphics::Point{text_left, row_y}, active_font, line_sv, theme.colors.text_primary,
          pixel_scale_);
      if (line_span.soft_hyphen_break) {
        (void)painter.draw_text(
            graphics::Point{graphics::Point::saturate_i16(text_left + drawn_w), row_y},
            active_font, "-", theme.colors.text_muted, pixel_scale_);
      }

      if (editable_ && is_focused() && idx == caret_line) {
        const std::size_t rel_b = (caret_byte_ >= line_span.byte_offset)
                                      ? (caret_byte_ - line_span.byte_offset)
                                      : 0U;
        const std::int16_t cx = graphics::TextShaper::caret_x_for_byte_offset(
            active_font, line_sv, rel_b, pixel_scale_);
        painter.fill_rect(
            graphics::Rectangle{graphics::Point::saturate_i16(text_left + cx), row_y,
                                theme.geometry.caret_width_px, glyph_h},
            theme.colors.focus_fill_top);
      }
    }

    // Empty-editor caret rendering.
    if (editable_ && is_focused() && total_line_count_ == 0U) {
      painter.fill_rect(
          graphics::Rectangle{text_left, static_cast<std::int16_t>(bounds().top() + 2),
                              theme.geometry.caret_width_px, glyph_h},
          theme.colors.focus_fill_top);
    }

    // 3px right scrollbar when content overflows viewport.
    if (total_line_count_ > vis_cap && vis_cap > 0U) {
      const std::uint8_t sb_w = theme.geometry.scrollbar_width_px;
      const graphics::Rectangle track{
          static_cast<std::int16_t>(bounds().right() - sb_w), bounds().y, sb_w, bounds().height};
      painter.fill_rect(track, theme.colors.surface_elevated);
      const std::uint32_t raw_th =
          (static_cast<std::uint32_t>(bounds().height) * static_cast<std::uint32_t>(vis_cap)) /
          static_cast<std::uint32_t>(total_line_count_);
      const std::uint16_t th =
          (raw_th < theme.geometry.scrollbar_min_thumb_height_px)
              ? theme.geometry.scrollbar_min_thumb_height_px
              : ((raw_th > bounds().height) ? bounds().height
                                            : static_cast<std::uint16_t>(raw_th));
      const std::size_t max_top = total_line_count_ - vis_cap;
      const std::uint32_t travel = (bounds().height > th) ? (bounds().height - th) : 0U;
      const auto ty = static_cast<std::int16_t>(
          (travel * static_cast<std::uint32_t>((top_line_ <= max_top) ? top_line_ : max_top)) /
          static_cast<std::uint32_t>(max_top));
      painter.fill_rect(
          graphics::Rectangle{track.x, static_cast<std::int16_t>(track.y + ty), sb_w, th},
          is_focused() ? theme.colors.focus_fill_top : theme.colors.text_muted);
    }
  }

  [[nodiscard]] EventOutcome on_key_event(const input::KeyboardEvent& event) noexcept override {
    if (!is_enabled() || !event.is_press_or_repeat() || event.woke_from_sleep) {
      return EventOutcome::Ignored;
    }
    reflow_if_needed(cached_theme_);

    const bool shift_held = event.modifiers.is_shift_active();

    // `Sym + A/C/X/V` selection & clipboard chords (`DESIGN_SYSTEM.md` §5).
    if (event.is_press() && event.modifiers.is_sym_active() && !event.modifiers.is_alt_active() &&
        !event.modifiers.is_ctrl_active()) {
      if (event.physical_key == input::PhysicalKeyCode::A) {
        select_all();
        return EventOutcome::HandledNeedsRepaint;
      }
      if (event.physical_key == input::PhysicalKeyCode::C) {
        if (has_selection()) {
          const std::string_view sel = selected_text();
          ClipboardBuffer::write(sel);
          if (clipboard_write_) {
            clipboard_write_(sel);
          }
        }
        return EventOutcome::Handled;
      }
      if (event.physical_key == input::PhysicalKeyCode::X && editable_ && !using_external_view_) {
        if (has_selection()) {
          const std::string_view sel = selected_text();
          ClipboardBuffer::write(sel);
          if (clipboard_write_) {
            clipboard_write_(sel);
          }
          delete_selection_internal();
          preferred_caret_x_px_ = -1;
          lines_dirty_ = true;
          ensure_caret_visible_pending_ = true;
          set_modified_state(true);
          invalidate();
          return EventOutcome::HandledNeedsRepaint;
        }
        return EventOutcome::Handled;
      }
      if (event.physical_key == input::PhysicalKeyCode::V && editable_ && !using_external_view_) {
        const std::string_view clip =
            clipboard_read_ ? clipboard_read_() : ClipboardBuffer::read();
        if (!clip.empty()) {
          return insert_utf8(clip) ? EventOutcome::HandledNeedsRepaint : EventOutcome::Handled;
        }
        return EventOutcome::Handled;
      }
    }

    switch (event.physical_key) {
      case input::PhysicalKeyCode::PageUp:
        return (editable_ || shift_held)
                   ? move_caret_vertical(-static_cast<std::int32_t>(cached_vis_lines_), shift_held)
                   : (scroll_lines_by(-static_cast<std::int32_t>(cached_vis_lines_))
                          ? EventOutcome::HandledNeedsRepaint
                          : EventOutcome::Handled);
      case input::PhysicalKeyCode::PageDown:
        return (editable_ || shift_held)
                   ? move_caret_vertical(static_cast<std::int32_t>(cached_vis_lines_), shift_held)
                   : (scroll_lines_by(static_cast<std::int32_t>(cached_vis_lines_))
                          ? EventOutcome::HandledNeedsRepaint
                          : EventOutcome::Handled);
      case input::PhysicalKeyCode::TrackballUp:
        return (editable_ || shift_held)
                   ? move_caret_vertical(-1, shift_held)
                   : (scroll_lines_by(-1) ? EventOutcome::HandledNeedsRepaint
                                          : EventOutcome::Handled);
      case input::PhysicalKeyCode::TrackballDown:
        return (editable_ || shift_held)
                   ? move_caret_vertical(1, shift_held)
                   : (scroll_lines_by(1) ? EventOutcome::HandledNeedsRepaint
                                         : EventOutcome::Handled);
      case input::PhysicalKeyCode::TrackballLeft:
        if (event.modifiers.is_alt_active()) {
          return EventOutcome::Ignored;
        }
        if (editable_ || shift_held) {
          return move_caret_horizontal(-1, shift_held) ? EventOutcome::HandledNeedsRepaint
                                                       : EventOutcome::Handled;
        }
        return EventOutcome::Ignored;
      case input::PhysicalKeyCode::TrackballRight:
        if (event.modifiers.is_alt_active()) {
          return EventOutcome::Ignored;
        }
        if (editable_ || shift_held) {
          return move_caret_horizontal(1, shift_held) ? EventOutcome::HandledNeedsRepaint
                                                      : EventOutcome::Handled;
        }
        return EventOutcome::Ignored;
      case input::PhysicalKeyCode::Backspace:
        if (editable_ && !event.modifiers.is_sym_active()) {
          return backspace_grapheme() ? EventOutcome::HandledNeedsRepaint : EventOutcome::Handled;
        }
        return EventOutcome::Ignored;
      case input::PhysicalKeyCode::Delete:
        if (editable_) {
          return delete_forward_grapheme() ? EventOutcome::HandledNeedsRepaint
                                           : EventOutcome::Handled;
        }
        return EventOutcome::Ignored;
      case input::PhysicalKeyCode::Enter:
        if (editable_ && !event.modifiers.has_command_modifier()) {
          return insert_utf8("\n") ? EventOutcome::HandledNeedsRepaint : EventOutcome::Handled;
        }
        return EventOutcome::Ignored;
      default:
        break;
    }

    if (editable_ && event.has_text() && !event.modifiers.is_ctrl_active() &&
        !event.modifiers.is_fn_active()) {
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
    if (!is_enabled() || event.woke_from_sleep) {
      return EventOutcome::Ignored;
    }
    reflow_if_needed(cached_theme_);
    const bool extend_sel = event.is_range_selection();

    if (event.delta_x != 0 && (editable_ || extend_sel)) {
      return move_caret_horizontal(event.delta_x, extend_sel) ? EventOutcome::HandledNeedsRepaint
                                                              : EventOutcome::Handled;
    }
    const std::int32_t dy =
        (event.accelerated_steps_y != 0) ? event.accelerated_steps_y : event.delta_y;
    if (dy != 0) {
      if (editable_ || extend_sel) {
        return move_caret_vertical(dy, extend_sel);
      }
      return scroll_lines_by(dy) ? EventOutcome::HandledNeedsRepaint : EventOutcome::Handled;
    }
    return EventOutcome::Ignored;
  }

  [[nodiscard]] EventOutcome on_touch_event(const input::TouchEvent& event) noexcept override {
    if (!is_visible() || !is_enabled() || event.woke_from_sleep) {
      if (event.woke_from_sleep) {
        gesture_recognizer_.reset();
      }
      return EventOutcome::Ignored;
    }
    reflow_if_needed(cached_theme_);

    const auto primary = event.primary_contact();
    const bool began_inside =
        primary.has_value() && primary.value().phase == input::TouchPhase::Began &&
        bounds().contains(primary.value().position);

    const input::RecognizedGesture gesture = gesture_recognizer_.feed_touch(event);
    if (const auto* tap = gesture.get_if<input::TapGesture>(); tap != nullptr) {
      if (!bounds().contains(tap->position)) {
        return EventOutcome::Ignored;
      }
      preferred_caret_x_px_ = -1;
      if (total_line_count_ == 0U) {
        caret_byte_ = 0U;
        selection_anchor_byte_ = 0U;
        invalidate();
        return EventOutcome::HandledNeedsRepaint;
      }
      const std::int32_t rel_y = tap->position.y - (bounds().top() + 2);
      const std::uint16_t step_h = (cached_row_h_ > 0U) ? cached_row_h_ : 16U;
      const std::size_t vis_row =
          (rel_y > 0) ? (static_cast<std::size_t>(rel_y) / step_h) : 0U;
      std::size_t target_line = top_line_ + vis_row;
      if (target_line >= total_line_count_) {
        target_line = total_line_count_ - 1U;
      }
      ensure_window_covers(target_line, 1U);
      const graphics::TextLineSpan line_span = span_for_global_line(target_line);
      const std::uint16_t gutter_w = show_line_numbers_ ? 24U : 0U;
      const std::int16_t text_left =
          static_cast<std::int16_t>(bounds().x + static_cast<std::int16_t>(gutter_w) + 6);
      const auto local_x = static_cast<std::int16_t>(tap->position.x - text_left);
      const graphics::CaretHitTestResult hit = graphics::TextShaper::hit_test_line(
          cached_font_, line_span.slice(text()), local_x, 0U, pixel_scale_);
      caret_byte_ = line_span.byte_offset + hit.byte_offset;
      selection_anchor_byte_ = caret_byte_;
      invalidate();
      return EventOutcome::HandledNeedsRepaint;
    }
    if (const auto* swipe = gesture.get_if<input::SwipeScrollGesture>(); swipe != nullptr) {
      return apply_swipe_scroll_delta(swipe->delta_y);
    }
    return began_inside ? EventOutcome::Handled : EventOutcome::Ignored;
  }

  [[nodiscard]] bool on_timer_tick(foundation::MonotonicTime now) noexcept override {
    if (!is_visible() || !gesture_recognizer_.is_kinetic_coasting()) {
      return false;
    }
    const input::RecognizedGesture gesture = gesture_recognizer_.on_timer_tick(now);
    if (const auto* swipe = gesture.get_if<input::SwipeScrollGesture>(); swipe != nullptr) {
      return apply_swipe_scroll_delta(swipe->delta_y) == EventOutcome::HandledNeedsRepaint;
    }
    return false;
  }

  [[nodiscard]] bool has_active_animation() const noexcept override {
    return is_visible() && gesture_recognizer_.is_kinetic_coasting();
  }

 private:
  struct LineCheckpoint {
    std::size_t line_index{0U};
    std::size_t byte_offset{0U};
  };

  [[nodiscard]] static constexpr std::size_t previous_grapheme_or_crlf(
      std::string_view doc, std::size_t offset) noexcept {
    if (offset >= 2U && offset <= doc.size() && doc[offset - 2U] == '\r' &&
        doc[offset - 1U] == '\n') {
      return offset - 2U;
    }
    return graphics::TextShaper::previous_grapheme_boundary(doc, offset);
  }

  [[nodiscard]] static constexpr std::size_t next_grapheme_or_crlf(
      std::string_view doc, std::size_t offset) noexcept {
    if (offset + 1U < doc.size() && doc[offset] == '\r' && doc[offset + 1U] == '\n') {
      return offset + 2U;
    }
    return graphics::TextShaper::next_grapheme_boundary(doc, offset);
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

  [[nodiscard]] EventOutcome apply_swipe_scroll_delta(std::int16_t delta_y) noexcept {
    pixel_scroll_acc_ -= delta_y;
    const auto step = static_cast<std::int32_t>((cached_row_h_ > 0U) ? cached_row_h_ : 16U);
    if (pixel_scroll_acc_ >= step || pixel_scroll_acc_ <= -step) {
      const std::int32_t rows = pixel_scroll_acc_ / step;
      pixel_scroll_acc_ %= step;
      return scroll_lines_by(rows) ? EventOutcome::HandledNeedsRepaint : EventOutcome::Handled;
    }
    return EventOutcome::Handled;
  }

  [[nodiscard]] const graphics::BitmapFont& select_font(
      const ThemeTokens& theme) const noexcept {
    return use_monospace_ ? theme.typography.mono : theme.typography.regular;
  }

  [[nodiscard]] std::uint16_t line_step_px(const graphics::BitmapFont& font) const noexcept {
    const std::uint8_t base = editable_ ? font.line_height() : font.reading_line_height();
    return static_cast<std::uint16_t>(base * pixel_scale_);
  }

  [[nodiscard]] std::size_t visible_line_capacity(std::uint16_t row_h) const noexcept {
    if (row_h == 0U || bounds().height <= 4U) {
      return 8U;
    }
    const std::size_t cap = (bounds().height - 4U) / row_h;
    return (cap > 0U) ? cap : 1U;
  }

  void set_modified_state(bool mod) noexcept {
    if (modified_ != mod) {
      modified_ = mod;
      if (on_modified_changed_) {
        on_modified_changed_(modified_);
      }
    }
  }

  void ensure_reflowed_const() const noexcept {
    if (lines_dirty_) {
      const_cast<TextArea*>(this)->reflow_if_needed(cached_theme_);
    }
  }

  void reflow_if_needed(const ThemeTokens& theme) noexcept {
    cached_font_ = select_font(theme);
    cached_row_h_ = line_step_px(cached_font_);
    cached_vis_lines_ = visible_line_capacity(cached_row_h_);

    const std::uint16_t gutter_w = show_line_numbers_ ? 24U : 0U;
    const std::uint16_t chrome_pad =
        static_cast<std::uint16_t>(gutter_w + 12U + theme.geometry.scrollbar_width_px);
    const std::uint16_t eff_bounds_w =
        (bounds().width > 0U) ? bounds().width : ChromeGeometryTokens::kDisplayWidthPx;
    const std::uint16_t avail_w =
        (eff_bounds_w > chrome_pad) ? static_cast<std::uint16_t>(eff_bounds_w - chrome_pad) : 32U;
    if (avail_w != cached_wrap_width_px_) {
      cached_wrap_width_px_ = avail_w;
      lines_dirty_ = true;
    }

    if (lines_dirty_) {
      rebuild_document_index();
    }

    if (has_pending_restore_) {
      top_line_ = locate_line_for_byte(pending_restore_byte_);
      has_pending_restore_ = false;
    }
    if (ensure_caret_visible_pending_) {
      const std::size_t c_line = locate_line_for_byte(caret_byte_);
      if (c_line < top_line_) {
        top_line_ = c_line;
      } else if (c_line >= top_line_ + cached_vis_lines_) {
        top_line_ = (c_line + 1U) - cached_vis_lines_;
      }
      ensure_caret_visible_pending_ = false;
    }
    clamp_scroll();
  }

  void rebuild_document_index() noexcept {
    const std::string_view doc = text();
    checkpoint_count_ = 0U;
    window_start_line_ = 0U;
    window_line_count_ = 0U;
    total_line_count_ = 0U;
    lines_dirty_ = false;

    if (doc.empty()) {
      return;
    }

    std::size_t pos = 0U;
    std::size_t line_idx = 0U;
    std::size_t ckpt_stride = 16U;
    bool ended_with_hard_newline = false;

    while (pos < doc.size()) {
      if ((line_idx % ckpt_stride) == 0U) {
        if (checkpoint_count_ >= kMaxLineCheckpoints) {
          std::size_t compact = 0U;
          for (std::size_t i = 0U; i < checkpoint_count_; i += 2U) {
            checkpoints_[compact++] = checkpoints_[i];
          }
          checkpoint_count_ = compact;
          ckpt_stride *= 2U;
        }
        if ((line_idx % ckpt_stride) == 0U && checkpoint_count_ < kMaxLineCheckpoints) {
          checkpoints_[checkpoint_count_++] = LineCheckpoint{line_idx, pos};
        }
      }

      const graphics::WrappedLineStep step = graphics::TextShaper::step_next_wrapped_line(
          cached_font_, doc, pos, cached_wrap_width_px_, pixel_scale_);
      ended_with_hard_newline = step.span.terminated_by_newline;
      pos = (step.next_byte_offset > pos) ? step.next_byte_offset : (pos + 1U);
      ++line_idx;
    }

    if (ended_with_hard_newline) {
      if ((line_idx % ckpt_stride) == 0U && checkpoint_count_ < kMaxLineCheckpoints) {
        checkpoints_[checkpoint_count_++] = LineCheckpoint{line_idx, doc.size()};
      }
      ++line_idx;
    }

    total_line_count_ = line_idx;
    ensure_window_covers(top_line_, cached_vis_lines_ + 2U);
  }

  void ensure_window_covers(std::size_t target_line, std::size_t needed_count = 1U) const noexcept {
    if (total_line_count_ == 0U) {
      window_start_line_ = 0U;
      window_line_count_ = 0U;
      return;
    }
    const std::size_t clamped_target =
        (target_line < total_line_count_) ? target_line : (total_line_count_ - 1U);
    const std::size_t span = (needed_count > kMaxWrappedLines) ? kMaxWrappedLines : needed_count;
    const std::size_t want_end =
        (clamped_target + span <= total_line_count_) ? (clamped_target + span) : total_line_count_;

    if (window_line_count_ > 0U && clamped_target >= window_start_line_ &&
        want_end <= (window_start_line_ + window_line_count_)) {
      return;
    }

    std::size_t new_start = (clamped_target > 64U) ? (clamped_target - 64U) : 0U;
    if (total_line_count_ > kMaxWrappedLines &&
        (new_start + kMaxWrappedLines) > total_line_count_) {
      new_start = total_line_count_ - kMaxWrappedLines;
    } else if (total_line_count_ <= kMaxWrappedLines) {
      new_start = 0U;
    }

    std::size_t cur_line = 0U;
    std::size_t pos = 0U;
    if (checkpoint_count_ > 0U) {
      std::size_t lo = 0U;
      std::size_t hi = checkpoint_count_;
      while (lo + 1U < hi) {
        const std::size_t mid = lo + ((hi - lo) / 2U);
        if (checkpoints_[mid].line_index <= new_start) {
          lo = mid;
        } else {
          hi = mid;
        }
      }
      if (checkpoints_[lo].line_index <= new_start) {
        cur_line = checkpoints_[lo].line_index;
        pos = checkpoints_[lo].byte_offset;
      }
    }

    const std::string_view doc = text();
    while (cur_line < new_start && pos < doc.size()) {
      const graphics::WrappedLineStep step = graphics::TextShaper::step_next_wrapped_line(
          cached_font_, doc, pos, cached_wrap_width_px_, pixel_scale_);
      pos = (step.next_byte_offset > pos) ? step.next_byte_offset : (pos + 1U);
      ++cur_line;
    }

    std::size_t filled = 0U;
    bool last_was_newline = false;
    while (filled < kMaxWrappedLines && (new_start + filled) < total_line_count_ &&
           pos < doc.size()) {
      const graphics::WrappedLineStep step = graphics::TextShaper::step_next_wrapped_line(
          cached_font_, doc, pos, cached_wrap_width_px_, pixel_scale_);
      wrapped_lines_[filled++] = step.span;
      last_was_newline = step.span.terminated_by_newline;
      pos = (step.next_byte_offset > pos) ? step.next_byte_offset : (pos + 1U);
    }
    if (filled < kMaxWrappedLines && (new_start + filled) < total_line_count_ &&
        pos >= doc.size() && (last_was_newline || (new_start + filled + 1U == total_line_count_))) {
      wrapped_lines_[filled++] = graphics::TextLineSpan{doc.size(), 0U, 0U, false, false};
    }

    window_start_line_ = new_start;
    window_line_count_ = filled;
  }

  [[nodiscard]] graphics::TextLineSpan span_for_global_line(std::size_t line_idx) const noexcept {
    ensure_window_covers(line_idx, 1U);
    if (line_idx >= window_start_line_ &&
        (line_idx - window_start_line_) < window_line_count_) {
      return wrapped_lines_[line_idx - window_start_line_];
    }
    return graphics::TextLineSpan{text().size(), 0U, 0U, false, false};
  }

  void clamp_scroll() noexcept {
    if (total_line_count_ <= cached_vis_lines_) {
      top_line_ = 0U;
      return;
    }
    const std::size_t max_top = total_line_count_ - cached_vis_lines_;
    if (top_line_ > max_top) {
      top_line_ = max_top;
    }
  }

  [[nodiscard]] bool scroll_lines_by(std::int32_t delta) noexcept {
    if (total_line_count_ <= cached_vis_lines_ || delta == 0) {
      return false;
    }
    const std::size_t max_top = total_line_count_ - cached_vis_lines_;
    std::int64_t next = static_cast<std::int64_t>(top_line_) + delta;
    if (next < 0) {
      next = 0;
    } else if (static_cast<std::size_t>(next) > max_top) {
      next = static_cast<std::int64_t>(max_top);
    }
    if (static_cast<std::size_t>(next) == top_line_) {
      return false;
    }
    top_line_ = static_cast<std::size_t>(next);
    ensure_window_covers(top_line_, cached_vis_lines_ + 2U);
    invalidate();
    return true;
  }

  [[nodiscard]] std::size_t locate_line_for_byte(std::size_t target_byte) const noexcept {
    if (total_line_count_ == 0U) {
      return 0U;
    }
    const std::size_t doc_len = text().size();
    const std::size_t clamped_b = (target_byte <= doc_len) ? target_byte : doc_len;

    // Fast path if `clamped_b` lies within the currently materialized 256-line sliding window.
    if (window_line_count_ > 0U) {
      const std::size_t win_first_b = wrapped_lines_[0].byte_offset;
      const graphics::TextLineSpan& last_sp = wrapped_lines_[window_line_count_ - 1U];
      const std::size_t win_last_b = last_sp.byte_offset + last_sp.byte_length;
      const bool covers_eof = (window_start_line_ + window_line_count_) >= total_line_count_;
      if (clamped_b >= win_first_b &&
          (clamped_b < win_last_b || (covers_eof && clamped_b <= doc_len))) {
        if (const auto hit = match_byte_in_current_window(clamped_b); hit != kNoLineMatch) {
          return hit;
        }
      }
    }

    // Binary search decimated checkpoints to jump within O(stride) of `clamped_b`.
    std::size_t probe_line = 0U;
    if (checkpoint_count_ > 0U) {
      std::size_t lo = 0U;
      std::size_t hi = checkpoint_count_;
      while (lo + 1U < hi) {
        const std::size_t mid = lo + ((hi - lo) / 2U);
        if (checkpoints_[mid].byte_offset <= clamped_b) {
          lo = mid;
        } else {
          hi = mid;
        }
      }
      if (checkpoints_[lo].byte_offset <= clamped_b) {
        probe_line = checkpoints_[lo].line_index;
      }
    }

    while (probe_line < total_line_count_) {
      ensure_window_covers(probe_line, kMaxWrappedLines);
      if (window_line_count_ == 0U) {
        break;
      }
      if (const auto hit = match_byte_in_current_window(clamped_b); hit != kNoLineMatch) {
        return hit;
      }
      const std::size_t next_probe = window_start_line_ + window_line_count_;
      if (next_probe <= probe_line) {
        break;
      }
      probe_line = next_probe;
    }
    return total_line_count_ - 1U;
  }

  static constexpr std::size_t kNoLineMatch = static_cast<std::size_t>(-1);

  [[nodiscard]] std::size_t match_byte_in_current_window(std::size_t target_byte) const noexcept {
    for (std::size_t i = 0U; i < window_line_count_; ++i) {
      const graphics::TextLineSpan& sp = wrapped_lines_[i];
      const std::size_t start = sp.byte_offset;
      const std::size_t end = start + sp.byte_length;
      if (target_byte >= start && target_byte <= end) {
        if (target_byte == end && !sp.terminated_by_newline &&
            (i + 1U) < window_line_count_ && wrapped_lines_[i + 1U].byte_offset == end) {
          return window_start_line_ + i + 1U;
        }
        if (target_byte == end && sp.terminated_by_newline && (i + 1U) < window_line_count_ &&
            wrapped_lines_[i + 1U].byte_offset == target_byte) {
          return window_start_line_ + i + 1U;
        }
        return window_start_line_ + i;
      }
      // Whitespace skipped between soft-wrapped words (`end < target_byte < next.byte_offset`).
      if ((i + 1U) < window_line_count_ && target_byte > end &&
          target_byte < wrapped_lines_[i + 1U].byte_offset) {
        return window_start_line_ + i;
      }
    }
    return kNoLineMatch;
  }

  [[nodiscard]] bool move_caret_horizontal(int step_dir, bool extend_selection) noexcept {
    const std::string_view doc = text();
    std::size_t next = caret_byte_;
    if (step_dir < 0) {
      if (!extend_selection && has_selection()) {
        next = (selection_anchor_byte_ < caret_byte_) ? selection_anchor_byte_ : caret_byte_;
      } else if (caret_byte_ > 0U) {
        next = previous_grapheme_or_crlf(doc, caret_byte_);
      }
    } else if (step_dir > 0) {
      if (!extend_selection && has_selection()) {
        next = (selection_anchor_byte_ > caret_byte_) ? selection_anchor_byte_ : caret_byte_;
      } else if (caret_byte_ < doc.size()) {
        next = next_grapheme_or_crlf(doc, caret_byte_);
      }
    }
    const bool changed = (next != caret_byte_) || (!extend_selection && has_selection());
    caret_byte_ = next;
    if (!extend_selection) {
      selection_anchor_byte_ = caret_byte_;
    }
    preferred_caret_x_px_ = -1;
    if (changed) {
      ensure_caret_visible_pending_ = true;
      invalidate();
    }
    return changed;
  }

  // Moves the caret vertically by `delta_lines` while matching horizontal pixel X via
  // `TextShaper::caret_x_for_byte_offset` + `TextShaper::hit_test_line` (preventing 2x jumps
  // across mixed 1-byte ASCII and 2-byte Russian Cyrillic lines).
  [[nodiscard]] EventOutcome move_caret_vertical(std::int32_t delta_lines,
                                                 bool extend_selection = false) noexcept {
    if (total_line_count_ == 0U || delta_lines == 0) {
      return EventOutcome::Handled;
    }
    const std::string_view doc = text();
    const std::size_t cur_line = locate_line_for_byte(caret_byte_);
    const graphics::TextLineSpan cur_span = span_for_global_line(cur_line);

    if (preferred_caret_x_px_ < 0) {
      const std::size_t rel_bytes =
          (caret_byte_ >= cur_span.byte_offset) ? (caret_byte_ - cur_span.byte_offset) : 0U;
      preferred_caret_x_px_ = graphics::TextShaper::caret_x_for_byte_offset(
          cached_font_, cur_span.slice(doc), rel_bytes, pixel_scale_);
    }

    std::int64_t target_line = static_cast<std::int64_t>(cur_line) + delta_lines;
    if (target_line < 0) {
      target_line = 0;
    } else if (static_cast<std::size_t>(target_line) >= total_line_count_) {
      target_line = static_cast<std::int64_t>(total_line_count_ - 1U);
    }

    const auto tl = static_cast<std::size_t>(target_line);
    const graphics::TextLineSpan target_span = span_for_global_line(tl);
    const graphics::CaretHitTestResult hit = graphics::TextShaper::hit_test_line(
        cached_font_, target_span.slice(doc), preferred_caret_x_px_, 0U, pixel_scale_);
    caret_byte_ = target_span.byte_offset + hit.byte_offset;
    if (!extend_selection) {
      selection_anchor_byte_ = caret_byte_;
    }
    ensure_caret_visible_pending_ = true;
    invalidate();
    return EventOutcome::HandledNeedsRepaint;
  }

  std::array<char, kInlineBufferCapacity + 1U> buffer_{};
  std::size_t length_{0U};
  std::string_view external_read_only_view_{};
  bool using_external_view_{false};

  std::array<LineCheckpoint, kMaxLineCheckpoints> checkpoints_{};
  std::size_t checkpoint_count_{0U};
  mutable std::array<graphics::TextLineSpan, kMaxWrappedLines> wrapped_lines_{};
  mutable std::size_t window_start_line_{0U};
  mutable std::size_t window_line_count_{0U};
  std::size_t total_line_count_{0U};

  std::size_t top_line_{0U};
  std::size_t caret_byte_{0U};
  std::size_t selection_anchor_byte_{0U};
  std::size_t pending_restore_byte_{0U};
  std::int16_t preferred_caret_x_px_{-1};

  ThemeTokens cached_theme_{ThemeTokens::night_obsidian_amber()};
  graphics::BitmapFont cached_font_{
      graphics::BitmapFont::builtin_fallback_mono(graphics::SystemFontRole::Regular12)};
  std::uint16_t cached_wrap_width_px_{296U};
  std::uint16_t cached_row_h_{16U};
  std::size_t cached_vis_lines_{8U};
  std::uint8_t pixel_scale_{1U};

  bool editable_{true};
  bool modified_{false};
  bool show_line_numbers_{false};
  bool use_monospace_{false};
  bool lines_dirty_{true};
  bool has_pending_restore_{false};
  bool ensure_caret_visible_pending_{false};

  std::int32_t pixel_scroll_acc_{0};
  input::GestureRecognizer gesture_recognizer_{};
  ModifiedChangedCallback on_modified_changed_{};
  ClipboardReadHook clipboard_read_{};
  ClipboardWriteHook clipboard_write_{};
};

}  // namespace gbx::api::user_interface
