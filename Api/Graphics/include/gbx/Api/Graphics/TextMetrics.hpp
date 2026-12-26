/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiGraphics
 * File:   TextMetrics.hpp
 *
 * Text advance width, ascent, descent, and line-height measurement helpers.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace gbx::api::graphics {

// Truncation policy when single-line UTF-8 text exceeds its available pixel budget.
// Per DESIGN_SYSTEM.md §4: lists use `End` (`…`), file names use `Middle` preserving extension.
enum class TextEllipsisMode : std::uint8_t {
  None = 0U,
  End = 1U,
  Middle = 2U,
};

enum class TextAlignment : std::uint8_t {
  Left = 0U,
  Center = 1U,
  Right = 2U,
};

enum class VerticalTextAlignment : std::uint8_t {
  Top = 0U,
  Middle = 1U,
  Bottom = 2U,
};

// Pixel and grapheme summary produced by `TextShaper` measurement passes.
struct TextMeasurement {
  std::uint16_t width_px{0U};
  std::uint16_t height_px{0U};
  std::uint16_t line_count{0U};
  std::size_t consumed_bytes{0U};
  std::size_t grapheme_count{0U};
  bool truncated{false};

  [[nodiscard]] constexpr auto operator<=>(const TextMeasurement&) const noexcept = default;
};

// Zero-heap line slice produced by `TextShaper::wrap_lines` referencing `[byte_offset, +byte_length)`
// inside the caller's UTF-8 buffer.
struct TextLineSpan {
  std::size_t byte_offset{0U};
  std::size_t byte_length{0U};
  std::uint16_t width_px{0U};
  bool terminated_by_newline{false};
  bool soft_hyphen_break{false};

  [[nodiscard]] constexpr std::string_view slice(std::string_view full_text) const noexcept {
    if (byte_offset >= full_text.size()) {
      return {};
    }
    const std::size_t max_len = full_text.size() - byte_offset;
    return full_text.substr(byte_offset, (byte_length <= max_len) ? byte_length : max_len);
  }

  [[nodiscard]] constexpr auto operator<=>(const TextLineSpan&) const noexcept = default;
};

// Bidirectional pixel-X <-> UTF-8 byte-offset caret mapping for `TextField` and `TextArea`.
struct CaretHitTestResult {
  std::size_t byte_offset{0U};
  std::size_t grapheme_index{0U};
  std::int16_t caret_x_px{0};
  std::uint16_t line_index{0U};
  bool snapped_to_trailing_edge{false};

  [[nodiscard]] constexpr auto operator<=>(const CaretHitTestResult&) const noexcept = default;
};

}  // namespace gbx::api::graphics
