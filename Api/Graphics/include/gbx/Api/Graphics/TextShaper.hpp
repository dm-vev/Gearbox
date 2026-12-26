/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiGraphics
 * File:   TextShaper.hpp
 *
 * ASCII/UTF-8 line wrapper, ellipsis truncation, and alignment shaper.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

#include "gbx/Api/Graphics/BitmapFont.hpp"
#include "gbx/Api/Graphics/TextMetrics.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::api::graphics {

struct DisplayGrapheme {
  char32_t display_codepoint{0U};
  std::size_t byte_length{0U};
  bool is_soft_hyphen{false};
};

// Single wrapped-line step returned by `TextShaper::step_next_wrapped_line` for O(1)-RAM
// sliding-window document readers and word-wrapped text editors.
struct WrappedLineStep {
  TextLineSpan span{};
  std::size_t next_byte_offset{0U};
  std::size_t grapheme_count{0U};
};

// Zero-heap UTF-8 text shaper, Cyrillic normalizer, word-wrapper, filename/list ellipsizer, and
// bidirectional cursor pixel-X <-> byte-offset hit-tester for 320x240 communicator widgets.
class TextShaper {
 public:
  static constexpr std::string_view kEllipsisUtf8 = "\xE2\x80\xA6";  // U+2026 '…'
  static constexpr char32_t kEllipsisCodepoint = U'\u2026';

  TextShaper() = delete;

  [[nodiscard]] static constexpr bool is_combining_mark(char32_t cp) noexcept {
    return (cp >= 0x0300U && cp <= 0x036FU) || (cp >= 0x0483U && cp <= 0x0489U);
  }

  // Decodes one user-perceived grapheme cluster while losslessly normalizing decomposed
  // Cyrillic `Е/е + U+0308 -> Ё/ё` and `И/и + U+0306 -> Й/й` for rendering (DESIGN_SYSTEM.md §4).
  [[nodiscard]] static constexpr DisplayGrapheme decode_grapheme(
      std::string_view remaining_utf8) noexcept {
    if (remaining_utf8.empty()) {
      return DisplayGrapheme{0U, 0U, false};
    }
    const foundation::utf8::DecodedCodepoint base = foundation::utf8::decode_one(remaining_utf8);
    std::size_t consumed = (base.byte_length == 0U) ? 1U : base.byte_length;
    char32_t normalized = base.valid ? base.codepoint : BitmapFont::kMissingGlyphBoxCodepoint;

    if (normalized == 0x00ADU) {
      return DisplayGrapheme{U'-', consumed, true};
    }

    while (consumed < remaining_utf8.size()) {
      const foundation::utf8::DecodedCodepoint next =
          foundation::utf8::decode_one(remaining_utf8.substr(consumed));
      if (!next.valid || !is_combining_mark(next.codepoint)) {
        break;
      }
      if (next.codepoint == 0x0308U) {
        if (normalized == U'\u0415') {
          normalized = U'\u0401';  // Е + ¨ -> Ё
        } else if (normalized == U'\u0435') {
          normalized = U'\u0451';  // е + ¨ -> ё
        }
      } else if (next.codepoint == 0x0306U) {
        if (normalized == U'\u0418') {
          normalized = U'\u0419';  // И + breve -> Й
        } else if (normalized == U'\u0438') {
          normalized = U'\u0439';  // и + breve -> й
        }
      }
      consumed += next.byte_length;
    }
    return DisplayGrapheme{normalized, consumed, false};
  }

  [[nodiscard]] static constexpr std::size_t next_grapheme_boundary(
      std::string_view text, std::size_t current_offset) noexcept {
    if (current_offset >= text.size()) {
      return text.size();
    }
    const DisplayGrapheme g = decode_grapheme(text.substr(current_offset));
    return current_offset + ((g.byte_length == 0U) ? 1U : g.byte_length);
  }

  [[nodiscard]] static constexpr std::size_t previous_grapheme_boundary(
      std::string_view text, std::size_t current_offset) noexcept {
    if (text.empty() || current_offset == 0U) {
      return 0U;
    }
    const std::size_t target = (current_offset > text.size()) ? text.size() : current_offset;
    std::size_t prev = 0U;
    std::size_t pos = 0U;
    while (pos < target) {
      prev = pos;
      const DisplayGrapheme g = decode_grapheme(text.substr(pos));
      const std::size_t step = (g.byte_length == 0U) ? 1U : g.byte_length;
      if (pos + step >= target) {
        break;
      }
      pos += step;
    }
    return prev;
  }

  // Measures a single line of UTF-8 text (stopping at `\n`, `\r`, or `max_width_px`).
  [[nodiscard]] static constexpr TextMeasurement measure_single_line(
      const BitmapFont& font, std::string_view utf8_text, std::uint16_t max_width_px = 0xFFFFU,
      std::uint8_t pixel_scale = 1U) noexcept {
    const std::uint8_t scale = (pixel_scale == 0U) ? 1U : pixel_scale;
    TextMeasurement out{};
    out.height_px = static_cast<std::uint16_t>(font.line_height() * scale);
    if (utf8_text.empty()) {
      return out;
    }

    std::uint32_t pen_x = 0U;
    std::size_t cursor = 0U;
    char32_t prev_cp = 0U;

    while (cursor < utf8_text.size()) {
      const char raw_ch = utf8_text[cursor];
      if (raw_ch == '\n' || raw_ch == '\r') {
        break;
      }
      const DisplayGrapheme g = decode_grapheme(utf8_text.substr(cursor));
      if (g.is_soft_hyphen) {
        cursor += g.byte_length;
        continue;
      }
      const std::int32_t kern =
          (prev_cp != 0U) ? (static_cast<std::int32_t>(font.kerning_between(prev_cp, g.display_codepoint)) *
                             static_cast<std::int32_t>(scale))
                          : 0;
      const std::uint32_t adv =
          static_cast<std::uint32_t>(font.advance_for(g.display_codepoint)) * scale;
      const std::int32_t next_pen_signed =
          static_cast<std::int32_t>(pen_x) + kern + static_cast<std::int32_t>(adv);
      const auto next_pen =
          static_cast<std::uint32_t>((next_pen_signed > 0) ? next_pen_signed : 0);

      if (next_pen > max_width_px) {
        out.truncated = true;
        break;
      }
      pen_x = next_pen;
      prev_cp = g.display_codepoint;
      cursor += g.byte_length;
      ++out.grapheme_count;
    }

    out.width_px = (pen_x > 0xFFFFU) ? static_cast<std::uint16_t>(0xFFFFU)
                                     : static_cast<std::uint16_t>(pen_x);
    out.line_count = 1U;
    out.consumed_bytes = cursor;
    return out;
  }

  // Steps a single word-wrapped line starting at `line_start` in `utf8_text` with full kerning,
  // soft-hyphen, and grapheme fallback support without requiring an output line array.
  [[nodiscard]] static constexpr WrappedLineStep step_next_wrapped_line(
      const BitmapFont& font, std::string_view utf8_text, std::size_t line_start,
      std::uint16_t max_width_px, std::uint8_t pixel_scale = 1U) noexcept {
    WrappedLineStep result{};
    if (line_start >= utf8_text.size() || max_width_px == 0U) {
      result.span.byte_offset = line_start;
      result.next_byte_offset = utf8_text.size();
      return result;
    }

    const std::uint8_t scale = (pixel_scale == 0U) ? 1U : pixel_scale;
    const std::int32_t soft_hyphen_adv =
        static_cast<std::int32_t>(font.advance_for(U'-')) * static_cast<std::int32_t>(scale);

    std::size_t cursor = line_start;
    std::uint32_t pen_x = 0U;
    char32_t prev_cp = 0U;
    std::size_t running_graphemes = 0U;

    std::size_t last_break_end = 0U;
    std::size_t last_break_next_start = 0U;
    std::uint32_t last_break_width = 0U;
    std::size_t last_break_graphemes = 0U;
    bool last_break_was_soft_hyphen = false;
    bool hit_hard_newline = false;
    std::size_t hard_newline_next = 0U;

    while (cursor < utf8_text.size()) {
      if (utf8_text[cursor] == '\r' || utf8_text[cursor] == '\n') {
        hit_hard_newline = true;
        hard_newline_next = cursor + 1U;
        if (utf8_text[cursor] == '\r' && hard_newline_next < utf8_text.size() &&
            utf8_text[hard_newline_next] == '\n') {
          ++hard_newline_next;
        }
        break;
      }

      const DisplayGrapheme g = decode_grapheme(utf8_text.substr(cursor));
      const std::size_t step_bytes = (g.byte_length == 0U) ? 1U : g.byte_length;
      if (g.is_soft_hyphen) {
        const std::int32_t sh_kern =
            (prev_cp != 0U)
                ? (static_cast<std::int32_t>(font.kerning_between(prev_cp, U'-')) *
                   static_cast<std::int32_t>(scale))
                : 0;
        const std::int32_t sh_end_signed =
            static_cast<std::int32_t>(pen_x) + sh_kern + soft_hyphen_adv;
        const auto sh_end =
            static_cast<std::uint32_t>((sh_end_signed > 0) ? sh_end_signed : 0);
        if (sh_end <= max_width_px) {
          last_break_end = cursor + step_bytes;
          last_break_next_start = cursor + step_bytes;
          last_break_width = sh_end;
          last_break_graphemes = running_graphemes;
          last_break_was_soft_hyphen = true;
        }
        cursor += step_bytes;
        continue;
      }

      const std::int32_t kern =
          (prev_cp != 0U)
              ? (static_cast<std::int32_t>(font.kerning_between(prev_cp, g.display_codepoint)) *
                 static_cast<std::int32_t>(scale))
              : 0;
      const std::int32_t adv =
          static_cast<std::int32_t>(font.advance_for(g.display_codepoint)) *
          static_cast<std::int32_t>(scale);
      const std::int32_t next_pen_signed = static_cast<std::int32_t>(pen_x) + kern + adv;
      const auto next_pen =
          static_cast<std::uint32_t>((next_pen_signed > 0) ? next_pen_signed : 0);

      if (next_pen > max_width_px && cursor > line_start) {
        break;
      }

      const std::uint32_t pre_glyph_pen_x = pen_x;
      pen_x = next_pen;
      prev_cp = g.display_codepoint;
      const std::size_t after_glyph = cursor + step_bytes;
      ++running_graphemes;

      if (g.display_codepoint == U' ' || g.display_codepoint == U'\t') {
        std::size_t skip_ws = after_glyph;
        while (skip_ws < utf8_text.size() &&
               (utf8_text[skip_ws] == ' ' || utf8_text[skip_ws] == '\t')) {
          ++skip_ws;
        }
        last_break_end = cursor;
        last_break_next_start = skip_ws;
        last_break_width = pre_glyph_pen_x;
        last_break_graphemes = running_graphemes - 1U;
        last_break_was_soft_hyphen = false;
      } else if (g.display_codepoint == U'-' || g.display_codepoint == U'/' ||
                 g.display_codepoint == U'\u2014' || g.display_codepoint == U'\u2013') {
        last_break_end = after_glyph;
        last_break_next_start = after_glyph;
        last_break_width = pen_x;
        last_break_graphemes = running_graphemes;
        last_break_was_soft_hyphen = false;
      }

      cursor = after_glyph;
      if (pen_x > max_width_px) {
        break;
      }
    }

    result.span.byte_offset = line_start;
    if (hit_hard_newline) {
      result.span.byte_length = cursor - line_start;
      result.span.width_px = static_cast<std::uint16_t>((pen_x > 0xFFFFU) ? 0xFFFFU : pen_x);
      result.span.terminated_by_newline = true;
      result.next_byte_offset = hard_newline_next;
      result.grapheme_count = running_graphemes;
    } else if (cursor >= utf8_text.size()) {
      result.span.byte_length = cursor - line_start;
      result.span.width_px = static_cast<std::uint16_t>((pen_x > 0xFFFFU) ? 0xFFFFU : pen_x);
      result.next_byte_offset = cursor;
      result.grapheme_count = running_graphemes;
    } else if (last_break_next_start > line_start) {
      result.span.byte_length = last_break_end - line_start;
      result.span.width_px =
          static_cast<std::uint16_t>((last_break_width > 0xFFFFU) ? 0xFFFFU : last_break_width);
      result.span.soft_hyphen_break = last_break_was_soft_hyphen;
      result.next_byte_offset = last_break_next_start;
      result.grapheme_count = last_break_graphemes;
    } else {
      result.span.byte_length = cursor - line_start;
      result.span.width_px = static_cast<std::uint16_t>((pen_x > 0xFFFFU) ? 0xFFFFU : pen_x);
      result.next_byte_offset = (cursor > line_start) ? cursor : (line_start + 1U);
      result.grapheme_count = running_graphemes;
    }
    return result;
  }

  // Zero-heap word-wrapper breaking ASCII & Cyrillic text across caller-supplied `out_lines`.
  // Honors `\n` / `\r\n`, spaces, hyphens (`-`), em-dashes (`—`), slashes (`/`), and soft-hyphens
  // (`U+00AD`), falling back to grapheme boundaries for tokens wider than `max_width_px`.
  [[nodiscard]] static constexpr TextMeasurement wrap_lines(
      const BitmapFont& font, std::string_view utf8_text, std::uint16_t max_width_px,
      std::span<TextLineSpan> out_lines, bool use_reading_line_height = false,
      std::uint8_t pixel_scale = 1U) noexcept {
    const std::uint8_t scale = (pixel_scale == 0U) ? 1U : pixel_scale;
    const std::uint16_t row_step = static_cast<std::uint16_t>(
        (use_reading_line_height ? font.reading_line_height() : font.line_height()) * scale);

    TextMeasurement summary{};
    if (utf8_text.empty() || max_width_px == 0U) {
      return summary;
    }

    std::size_t line_start = 0U;
    while (line_start < utf8_text.size()) {
      if (summary.line_count >= out_lines.size()) {
        summary.truncated = true;
        break;
      }
      const WrappedLineStep step =
          step_next_wrapped_line(font, utf8_text, line_start, max_width_px, scale);
      out_lines[summary.line_count++] = step.span;
      if (step.span.width_px > summary.width_px) {
        summary.width_px = step.span.width_px;
      }
      summary.grapheme_count += step.grapheme_count;
      line_start = step.next_byte_offset;
      summary.consumed_bytes = line_start;
    }

    summary.height_px = static_cast<std::uint16_t>(summary.line_count * row_step);
    return summary;
  }

  // Ellipsizes single-line text into caller-supplied `scratch_buffer` (or returns a sub-view of
  // `utf8_text` untouched when it already fits within `max_width_px`).
  // `TextEllipsisMode::Middle` preserves file extensions (e.g. `archive_2026…backup.kdbx`).
  [[nodiscard]] static constexpr std::string_view ellipsize(
      const BitmapFont& font, std::string_view utf8_text, std::uint16_t max_width_px,
      TextEllipsisMode mode, std::span<char> scratch_buffer) noexcept {
    const TextMeasurement full = measure_single_line(font, utf8_text, max_width_px);
    const std::string_view first_line = utf8_text.substr(0U, full.consumed_bytes);
    if (!full.truncated) {
      return first_line;
    }
    if (mode == TextEllipsisMode::None || scratch_buffer.size() < kEllipsisUtf8.size()) {
      return first_line;
    }

    const std::uint16_t dots_w = font.advance_for(kEllipsisCodepoint);
    if (max_width_px <= dots_w) {
      for (std::size_t i = 0U; i < kEllipsisUtf8.size(); ++i) {
        scratch_buffer[i] = kEllipsisUtf8[i];
      }
      return std::string_view{scratch_buffer.data(), kEllipsisUtf8.size()};
    }
    const std::uint16_t budget_px = static_cast<std::uint16_t>(max_width_px - dots_w);

    if (mode == TextEllipsisMode::End) {
      const TextMeasurement prefix = measure_single_line(font, utf8_text, budget_px);
      const std::size_t max_prefix = scratch_buffer.size() - kEllipsisUtf8.size();
      const std::size_t safe_len =
          foundation::utf8::safe_prefix_length(utf8_text.substr(0U, prefix.consumed_bytes),
                                               max_prefix);
      for (std::size_t i = 0U; i < safe_len; ++i) {
        scratch_buffer[i] = utf8_text[i];
      }
      for (std::size_t i = 0U; i < kEllipsisUtf8.size(); ++i) {
        scratch_buffer[safe_len + i] = kEllipsisUtf8[i];
      }
      return std::string_view{scratch_buffer.data(), safe_len + kEllipsisUtf8.size()};
    }

    // `TextEllipsisMode::Middle`: preserve trailing extension or tail segment (~45% budget).
    std::size_t line_end = 0U;
    while (line_end < utf8_text.size() && utf8_text[line_end] != '\n' &&
           utf8_text[line_end] != '\r') {
      ++line_end;
    }
    const std::string_view single = utf8_text.substr(0U, line_end);
    const std::uint16_t tail_budget_px = static_cast<std::uint16_t>((budget_px * 9U) / 20U);

    std::size_t tail_start = single.size();
    std::uint16_t tail_w = 0U;
    while (tail_start > 0U) {
      const std::size_t prev = previous_grapheme_boundary(single, tail_start);
      const TextMeasurement candidate_tail = measure_single_line(font, single.substr(prev));
      if (candidate_tail.width_px > tail_budget_px) {
        break;
      }
      tail_w = candidate_tail.width_px;
      tail_start = prev;
    }

    const std::uint16_t head_budget_px = static_cast<std::uint16_t>(budget_px - tail_w);
    const TextMeasurement head =
        measure_single_line(font, single.substr(0U, tail_start), head_budget_px);
    const std::string_view tail_sv = single.substr(tail_start);

    std::size_t head_bytes = head.consumed_bytes;
    if (head_bytes + kEllipsisUtf8.size() + tail_sv.size() > scratch_buffer.size()) {
      const std::size_t avail =
          (scratch_buffer.size() > (kEllipsisUtf8.size() + tail_sv.size()))
              ? (scratch_buffer.size() - kEllipsisUtf8.size() - tail_sv.size())
              : 0U;
      head_bytes = foundation::utf8::safe_prefix_length(single.substr(0U, head_bytes), avail);
    }
    if (head_bytes + kEllipsisUtf8.size() + tail_sv.size() > scratch_buffer.size()) {
      return ellipsize(font, single, max_width_px, TextEllipsisMode::End, scratch_buffer);
    }

    std::size_t out_pos = 0U;
    for (std::size_t i = 0U; i < head_bytes; ++i) {
      scratch_buffer[out_pos++] = single[i];
    }
    for (std::size_t i = 0U; i < kEllipsisUtf8.size(); ++i) {
      scratch_buffer[out_pos++] = kEllipsisUtf8[i];
    }
    for (std::size_t i = 0U; i < tail_sv.size(); ++i) {
      scratch_buffer[out_pos++] = tail_sv[i];
    }
    return std::string_view{scratch_buffer.data(), out_pos};
  }

  // Computes the local pixel X coordinate of the 2px text caret at `target_byte_offset`,
  // applying pair kerning consistently with `measure_single_line` and `Painter::draw_text`.
  [[nodiscard]] static constexpr std::int16_t caret_x_for_byte_offset(
      const BitmapFont& font, std::string_view line_utf8, std::size_t target_byte_offset,
      std::uint8_t pixel_scale = 1U) noexcept {
    const std::uint8_t scale = (pixel_scale == 0U) ? 1U : pixel_scale;
    const std::size_t limit =
        (target_byte_offset <= line_utf8.size()) ? target_byte_offset : line_utf8.size();
    std::int32_t pen_x = 0;
    std::size_t cursor = 0U;
    char32_t prev_cp = 0U;
    while (cursor < limit) {
      if (line_utf8[cursor] == '\n' || line_utf8[cursor] == '\r') {
        break;
      }
      const DisplayGrapheme g = decode_grapheme(line_utf8.substr(cursor));
      if (!g.is_soft_hyphen) {
        const std::int32_t kern =
            (prev_cp != 0U)
                ? (static_cast<std::int32_t>(font.kerning_between(prev_cp, g.display_codepoint)) *
                   static_cast<std::int32_t>(scale))
                : 0;
        const std::int32_t adv =
            static_cast<std::int32_t>(font.advance_for(g.display_codepoint)) *
            static_cast<std::int32_t>(scale);
        pen_x += kern + adv;
        if (pen_x < 0) {
          pen_x = 0;
        }
        prev_cp = g.display_codepoint;
      }
      cursor += (g.byte_length == 0U) ? 1U : g.byte_length;
    }
    return (pen_x > 32767) ? static_cast<std::int16_t>(32767) : static_cast<std::int16_t>(pen_x);
  }

  // Maps a local horizontal pixel coordinate `local_x_px` to the nearest UTF-8 grapheme boundary,
  // applying pair kerning consistently with `caret_x_for_byte_offset` and `measure_single_line`.
  [[nodiscard]] static constexpr CaretHitTestResult hit_test_line(
      const BitmapFont& font, std::string_view line_utf8, std::int16_t local_x_px,
      std::uint16_t line_index = 0U, std::uint8_t pixel_scale = 1U) noexcept {
    const std::uint8_t scale = (pixel_scale == 0U) ? 1U : pixel_scale;
    CaretHitTestResult res{};
    res.line_index = line_index;
    if (local_x_px <= 0 || line_utf8.empty()) {
      return res;
    }

    std::int32_t pen_x = 0;
    std::size_t cursor = 0U;
    std::size_t g_idx = 0U;
    char32_t prev_cp = 0U;

    while (cursor < line_utf8.size()) {
      if (line_utf8[cursor] == '\n' || line_utf8[cursor] == '\r') {
        break;
      }
      const DisplayGrapheme g = decode_grapheme(line_utf8.substr(cursor));
      const std::size_t step = (g.byte_length == 0U) ? 1U : g.byte_length;
      if (g.is_soft_hyphen) {
        cursor += step;
        continue;
      }
      const std::int32_t leading_x = pen_x;
      const std::int32_t kern =
          (prev_cp != 0U)
              ? (static_cast<std::int32_t>(font.kerning_between(prev_cp, g.display_codepoint)) *
                 static_cast<std::int32_t>(scale))
              : 0;
      const std::int32_t adv =
          static_cast<std::int32_t>(font.advance_for(g.display_codepoint)) *
          static_cast<std::int32_t>(scale);
      std::int32_t trailing_x = leading_x + kern + adv;
      if (trailing_x < 0) {
        trailing_x = 0;
      }
      const std::int32_t midpoint = leading_x + ((trailing_x - leading_x) / 2);
      if (local_x_px < midpoint) {
        res.byte_offset = cursor;
        res.grapheme_index = g_idx;
        res.caret_x_px = static_cast<std::int16_t>(leading_x);
        res.snapped_to_trailing_edge = false;
        return res;
      }
      pen_x = trailing_x;
      prev_cp = g.display_codepoint;
      cursor += step;
      ++g_idx;
      if (local_x_px <= pen_x) {
        res.byte_offset = cursor;
        res.grapheme_index = g_idx;
        res.caret_x_px = static_cast<std::int16_t>(pen_x);
        res.snapped_to_trailing_edge = true;
        return res;
      }
    }

    res.byte_offset = cursor;
    res.grapheme_index = g_idx;
    res.caret_x_px =
        (pen_x > 32767) ? static_cast<std::int16_t>(32767) : static_cast<std::int16_t>(pen_x);
    res.snapped_to_trailing_edge = true;
    return res;
  }
};

namespace detail {

inline constexpr std::array<GlyphKerningPair, 1U> kTestKerningPairs{{
    GlyphKerningPair{U'A', U'V', -2},
}};

[[nodiscard]] constexpr BitmapFont make_kerned_test_font() noexcept {
  return BitmapFont{
      SystemFontRole::Regular12,
      FontMetrics{12U, 4U, 16U, 19U, 9U, 7U, 7U, false},
      std::span<const GlyphRange>{kBuiltinFallbackTables.ranges.data(),
                                  kBuiltinFallbackTables.ranges.size()},
      std::span<const GlyphDescriptor>{kBuiltinFallbackTables.descriptors.data(),
                                       kBuiltinFallbackTables.descriptors.size()},
      std::span<const std::uint8_t>{kBuiltinFallbackTables.masks.data(),
                                    kBuiltinFallbackTables.masks.size()},
      1U,
      GlyphBitOrder::LsbLeftDeckUi,
      std::span<const GlyphKerningPair>{kTestKerningPairs.data(), kTestKerningPairs.size()},
  };
}

[[nodiscard]] constexpr bool verify_kerning_consistency() noexcept {
  const BitmapFont font = make_kerned_test_font();
  const TextMeasurement m = TextShaper::measure_single_line(font, "AV");
  std::array<TextLineSpan, 2U> lines{};
  const TextMeasurement w =
      TextShaper::wrap_lines(font, "AV", 100U, std::span<TextLineSpan>{lines.data(), lines.size()});
  const std::int16_t cx = TextShaper::caret_x_for_byte_offset(font, "AV", 2U);
  const CaretHitTestResult hit = TextShaper::hit_test_line(font, "AV", 11);
  return m.width_px == 12U && w.width_px == 12U && cx == 12 && hit.byte_offset == 2U &&
         hit.caret_x_px == 12;
}

}  // namespace detail

static_assert(TextShaper::measure_single_line(BitmapFont::builtin_fallback_mono(), "Mesh").width_px ==
              28U);
static_assert(TextShaper::measure_single_line(BitmapFont::builtin_fallback_mono(), "Связь").width_px ==
              35U);
static_assert(detail::verify_kerning_consistency());

}  // namespace gbx::api::graphics
