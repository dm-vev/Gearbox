/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiGraphics
 * File:   BitmapFont.hpp
 *
 * Fixed-width and proportional bitmap font descriptor and glyph metrics.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace gbx::api::graphics {

// Four canonical Deck UI font roles from DESIGN_SYSTEM.md §4.
enum class SystemFontRole : std::uint8_t {
  Regular12 = 0U,     // Line step 16 px, reading 19 px, secondary labels & body text
  Bold12 = 1U,        // Line step 16 px, window titles, softkey commands, sender names
  Mono11 = 2U,        // 7x16 cell, 44 columns on 320 px (Shell, SSH, code, hex)
  BoldDigits32 = 3U,  // 40 px block digits & colon (Home panorama clock, TOTP 6-digit codes)
};

// Bit ordering inside each glyph row of a `BitmapFont` bitmap blob.
enum class GlyphBitOrder : std::uint8_t {
  LsbLeftDeckUi = 0U,  // DESIGN_SYSTEM.md §4 native format: bit 0 is leftmost pixel of each row
  MsbLeftStandard = 1U,
};

// Font-wide vertical & horizontal typography metrics (physical pixels, integer coordinates).
struct FontMetrics {
  std::uint8_t ascent_px{12U};
  std::uint8_t descent_px{4U};
  std::uint8_t line_height_px{16U};
  std::uint8_t reading_line_height_px{19U};
  std::uint8_t cap_height_px{9U};
  std::uint8_t x_height_px{7U};
  std::uint8_t average_advance_px{7U};
  bool is_monospace{false};
};

// Compact 12-byte XIP-friendly glyph descriptor matching DESIGN_SYSTEM.md §4:
// pen advance, signed X/Y bearing from top-left of line box, pixel width/height, and byte offset
// into the immutable 1-bit row-padded bitmap mask table (`ceil(width_px / 8) * height_px` bytes).
struct GlyphDescriptor {
  std::uint8_t advance_px{0U};
  std::int8_t offset_x{0};
  std::int8_t offset_y{0};
  std::uint8_t width_px{0U};
  std::uint8_t height_px{0U};
  std::uint8_t reserved_flags{0U};
  std::uint32_t bitmap_byte_offset{0U};

  [[nodiscard]] constexpr std::size_t row_stride_bytes() const noexcept {
    return (static_cast<std::size_t>(width_px) + 7U) / 8U;
  }

  [[nodiscard]] constexpr std::size_t total_mask_bytes() const noexcept {
    return row_stride_bytes() * static_cast<std::size_t>(height_px);
  }
};

// Contiguous Unicode block `[first_codepoint, last_codepoint]` mapped in O(1) inside a sorted
// `std::span<const GlyphRange>` table (e.g. ASCII `0020..007E`, Full Cyrillic `0400..04FF`,
// Box-Drawing `2500..257F`, Status Icons `E000..E01F`).
struct GlyphRange {
  char32_t first_codepoint{0U};
  char32_t last_codepoint{0U};
  std::uint32_t first_glyph_index{0U};

  [[nodiscard]] constexpr bool contains(char32_t cp) const noexcept {
    return cp >= first_codepoint && cp <= last_codepoint;
  }
};

struct GlyphKerningPair {
  char32_t left_codepoint{0U};
  char32_t right_codepoint{0U};
  std::int8_t delta_px{0};
};

// Resolved glyph slice ready for direct 1-bit blitting by `Painter`.
struct ResolvedGlyph {
  GlyphDescriptor descriptor{};
  std::span<const std::uint8_t> mask_bytes{};
  GlyphBitOrder bit_order{GlyphBitOrder::LsbLeftDeckUi};
  bool is_replacement{false};

  [[nodiscard]] constexpr bool sample_pixel(std::uint8_t gx, std::uint8_t gy) const noexcept {
    if (gx >= descriptor.width_px || gy >= descriptor.height_px) {
      return false;
    }
    const std::size_t stride = descriptor.row_stride_bytes();
    const std::size_t byte_idx =
        (static_cast<std::size_t>(gy) * stride) + (static_cast<std::size_t>(gx) >> 3U);
    if (byte_idx >= mask_bytes.size()) {
      return false;
    }
    const auto bit_in_byte = static_cast<std::uint8_t>(gx & 7U);
    const std::uint8_t shift = (bit_order == GlyphBitOrder::LsbLeftDeckUi)
                                   ? bit_in_byte
                                   : static_cast<std::uint8_t>(7U - bit_in_byte);
    return ((mask_bytes[byte_idx] >> shift) & 0x01U) != 0U;
  }
};

namespace detail {

// Compact XIP-resident 7x16 fallback monospace glyph masks covering printable ASCII, full Russian
// & extended Cyrillic (`U+0400..U+04FF`), typographic punctuation (`№`, `«»`, `—`, `…`, `↑`, `✓`),
// replacement box (`□` `U+25A1`), and Unicode box-drawing (`U+2500..U+257F`).
// Stored as 16 bytes per glyph (1 byte per row, LSB-left bit 0..5 active, advance 7 px).
struct BuiltinFallbackFontTables {
  static constexpr std::size_t kRowsPerGlyph = 16U;
  // Glyph slots:
  //   0: Space ' '
  //   1: Replacement box '□' (U+25A1)
  //   2..95: Printable ASCII 0x21..0x7E (94 glyphs)
  //   96..161: Cyrillic А..Я (32), а..я (32), Ё, ё (66 glyphs)
  //   162..177: Punctuation & Box-drawing (№, «, », —, …, ↑, ✓, ─, │, ┌, ┐, └, ┘, ├, ┤, ┼)
  static constexpr std::size_t kGlyphCount = 178U;

  std::array<GlyphDescriptor, kGlyphCount> descriptors{};
  std::array<std::uint8_t, kGlyphCount * kRowsPerGlyph> masks{};
  std::array<GlyphRange, 23U> ranges{};

  constexpr void set_glyph_rows(std::size_t slot,
                                std::array<std::uint8_t, 8U> core_rows,
                                std::uint8_t top_row = 3U) noexcept {
    descriptors[slot] = GlyphDescriptor{
        7U, 0, 0, 7U, 16U, 0U, static_cast<std::uint32_t>(slot * kRowsPerGlyph)};
    for (std::size_t r = 0U; r < 8U; ++r) {
      const std::size_t dst_r = static_cast<std::size_t>(top_row) + r;
      if (dst_r < kRowsPerGlyph) {
        masks[slot * kRowsPerGlyph + dst_r] = core_rows[r];
      }
    }
  }

  constexpr void set_full_cell_glyph(std::size_t slot,
                                     std::array<std::uint8_t, kRowsPerGlyph> all_rows) noexcept {
    descriptors[slot] = GlyphDescriptor{
        7U, 0, 0, 7U, 16U, 0U, static_cast<std::uint32_t>(slot * kRowsPerGlyph)};
    for (std::size_t r = 0U; r < kRowsPerGlyph; ++r) {
      masks[slot * kRowsPerGlyph + r] = all_rows[r];
    }
  }
};

[[nodiscard]] constexpr BuiltinFallbackFontTables build_fallback_tables() noexcept {
  BuiltinFallbackFontTables tbl{};
  // Slot 0: space
  tbl.descriptors[0] = GlyphDescriptor{7U, 0, 0, 7U, 16U, 0U, 0U};
  // Slot 1: replacement box '□' (U+25A1)
  tbl.set_glyph_rows(1U, {0x3EU, 0x22U, 0x22U, 0x22U, 0x22U, 0x22U, 0x3EU, 0x00U});

  // Populate crisp geometric 6x8 stems for ASCII 0x21..0x7E (slots 2..95).
  for (std::uint32_t ch = 0x21U; ch <= 0x7EU; ++ch) {
    const std::size_t slot = 2U + (ch - 0x21U);
    if (ch >= '0' && ch <= '9') {
      constexpr std::array<std::array<std::uint8_t, 8U>, 10U> kDigits{{
          {0x1CU, 0x22U, 0x32U, 0x2AU, 0x26U, 0x22U, 0x1CU, 0x00U},  // 0
          {0x08U, 0x0CU, 0x08U, 0x08U, 0x08U, 0x08U, 0x1CU, 0x00U},  // 1
          {0x1CU, 0x22U, 0x20U, 0x18U, 0x04U, 0x02U, 0x3EU, 0x00U},  // 2
          {0x1CU, 0x22U, 0x20U, 0x18U, 0x20U, 0x22U, 0x1CU, 0x00U},  // 3
          {0x10U, 0x18U, 0x14U, 0x12U, 0x3EU, 0x10U, 0x10U, 0x00U},  // 4
          {0x3EU, 0x02U, 0x1EU, 0x20U, 0x20U, 0x22U, 0x1CU, 0x00U},  // 5
          {0x1CU, 0x02U, 0x1EU, 0x22U, 0x22U, 0x22U, 0x1CU, 0x00U},  // 6
          {0x3EU, 0x20U, 0x10U, 0x08U, 0x04U, 0x04U, 0x04U, 0x00U},  // 7
          {0x1CU, 0x22U, 0x22U, 0x1CU, 0x22U, 0x22U, 0x1CU, 0x00U},  // 8
          {0x1CU, 0x22U, 0x22U, 0x3CU, 0x20U, 0x22U, 0x1CU, 0x00U},  // 9
      }};
      tbl.set_glyph_rows(slot, kDigits[ch - '0']);
    } else if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z')) {
      constexpr std::array<std::array<std::uint8_t, 8U>, 26U> kLatinUpper{{
          {0x1CU, 0x22U, 0x22U, 0x3EU, 0x22U, 0x22U, 0x22U, 0x00U},  // A
          {0x1EU, 0x22U, 0x22U, 0x1EU, 0x22U, 0x22U, 0x1EU, 0x00U},  // B
          {0x1CU, 0x22U, 0x02U, 0x02U, 0x02U, 0x22U, 0x1CU, 0x00U},  // C
          {0x1EU, 0x22U, 0x22U, 0x22U, 0x22U, 0x22U, 0x1EU, 0x00U},  // D
          {0x3EU, 0x02U, 0x02U, 0x1EU, 0x02U, 0x02U, 0x3EU, 0x00U},  // E
          {0x3EU, 0x02U, 0x02U, 0x1EU, 0x02U, 0x02U, 0x02U, 0x00U},  // F
          {0x1CU, 0x22U, 0x02U, 0x32U, 0x22U, 0x22U, 0x1CU, 0x00U},  // G
          {0x22U, 0x22U, 0x22U, 0x3EU, 0x22U, 0x22U, 0x22U, 0x00U},  // H
          {0x1CU, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x1CU, 0x00U},  // I
          {0x38U, 0x10U, 0x10U, 0x10U, 0x10U, 0x12U, 0x0CU, 0x00U},  // J
          {0x22U, 0x12U, 0x0AU, 0x06U, 0x0AU, 0x12U, 0x22U, 0x00U},  // K
          {0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x3EU, 0x00U},  // L
          {0x22U, 0x36U, 0x2AU, 0x2AU, 0x22U, 0x22U, 0x22U, 0x00U},  // M
          {0x22U, 0x26U, 0x2AU, 0x32U, 0x22U, 0x22U, 0x22U, 0x00U},  // N
          {0x1CU, 0x22U, 0x22U, 0x22U, 0x22U, 0x22U, 0x1CU, 0x00U},  // O
          {0x1EU, 0x22U, 0x22U, 0x1EU, 0x02U, 0x02U, 0x02U, 0x00U},  // P
          {0x1CU, 0x22U, 0x22U, 0x22U, 0x2AU, 0x12U, 0x2CU, 0x00U},  // Q
          {0x1EU, 0x22U, 0x22U, 0x1EU, 0x0AU, 0x12U, 0x22U, 0x00U},  // R
          {0x1CU, 0x22U, 0x02U, 0x1CU, 0x20U, 0x22U, 0x1CU, 0x00U},  // S
          {0x3EU, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x00U},  // T
          {0x22U, 0x22U, 0x22U, 0x22U, 0x22U, 0x22U, 0x1CU, 0x00U},  // U
          {0x22U, 0x22U, 0x22U, 0x22U, 0x14U, 0x14U, 0x08U, 0x00U},  // V
          {0x22U, 0x22U, 0x22U, 0x2AU, 0x2AU, 0x36U, 0x22U, 0x00U},  // W
          {0x22U, 0x22U, 0x14U, 0x08U, 0x14U, 0x22U, 0x22U, 0x00U},  // X
          {0x22U, 0x22U, 0x14U, 0x08U, 0x08U, 0x08U, 0x08U, 0x00U},  // Y
          {0x3EU, 0x20U, 0x10U, 0x08U, 0x04U, 0x02U, 0x3EU, 0x00U},  // Z
      }};
      const bool is_lower = (ch >= 'a');
      const std::size_t idx = is_lower ? (ch - 'a') : (ch - 'A');
      tbl.set_glyph_rows(slot, kLatinUpper[idx], is_lower ? 4U : 3U);
    } else if (ch == '.') {
      tbl.set_glyph_rows(slot, {0U, 0U, 0U, 0U, 0U, 0x0CU, 0x0CU, 0U});
    } else if (ch == ',') {
      tbl.set_glyph_rows(slot, {0U, 0U, 0U, 0U, 0U, 0x0CU, 0x08U, 0x04U});
    } else if (ch == ':') {
      tbl.set_glyph_rows(slot, {0U, 0x0CU, 0x0CU, 0U, 0x0CU, 0x0CU, 0U, 0U});
    } else if (ch == '-') {
      tbl.set_glyph_rows(slot, {0U, 0U, 0U, 0x3CU, 0U, 0U, 0U, 0U});
    } else if (ch == '_') {
      tbl.set_glyph_rows(slot, {0U, 0U, 0U, 0U, 0U, 0U, 0x3EU, 0U});
    } else if (ch == '/') {
      tbl.set_glyph_rows(slot, {0x20U, 0x20U, 0x10U, 0x08U, 0x04U, 0x02U, 0x02U, 0U});
    } else if (ch == '!') {
      tbl.set_glyph_rows(slot, {0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0U, 0x08U, 0U});
    } else if (ch == '?') {
      tbl.set_glyph_rows(slot, {0x1CU, 0x22U, 0x10U, 0x08U, 0x08U, 0U, 0x08U, 0U});
    } else if (ch == '+') {
      tbl.set_glyph_rows(slot, {0U, 0x08U, 0x08U, 0x3EU, 0x08U, 0x08U, 0U, 0U});
    } else {
      tbl.set_glyph_rows(slot, {0x1CU, 0x14U, 0x1CU, 0x08U, 0x1CU, 0x14U, 0x1CU, 0U});
    }
  }

  // Cyrillic А..Я (U+0410..U+042F -> slots 96..127) & а..я (U+0430..U+044F -> slots 128..159).
  constexpr std::array<std::array<std::uint8_t, 8U>, 32U> kCyrillicLetters{{
      {0x1CU, 0x22U, 0x22U, 0x3EU, 0x22U, 0x22U, 0x22U, 0U},  // А
      {0x3EU, 0x02U, 0x02U, 0x1EU, 0x22U, 0x22U, 0x1EU, 0U},  // Б
      {0x1EU, 0x22U, 0x22U, 0x1EU, 0x22U, 0x22U, 0x1EU, 0U},  // В
      {0x3EU, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0U},  // Г
      {0x1CU, 0x14U, 0x14U, 0x14U, 0x14U, 0x3EU, 0x22U, 0U},  // Д
      {0x3EU, 0x02U, 0x02U, 0x1EU, 0x02U, 0x02U, 0x3EU, 0U},  // Е
      {0x2AU, 0x2AU, 0x1CU, 0x08U, 0x1CU, 0x2AU, 0x2AU, 0U},  // Ж
      {0x1CU, 0x22U, 0x20U, 0x18U, 0x20U, 0x22U, 0x1CU, 0U},  // З
      {0x22U, 0x22U, 0x32U, 0x2AU, 0x26U, 0x22U, 0x22U, 0U},  // И
      {0x1CU, 0x00U, 0x22U, 0x32U, 0x2AU, 0x26U, 0x22U, 0U},  // Й
      {0x22U, 0x12U, 0x0AU, 0x06U, 0x0AU, 0x12U, 0x22U, 0U},  // К
      {0x1CU, 0x24U, 0x24U, 0x24U, 0x24U, 0x24U, 0x22U, 0U},  // Л
      {0x22U, 0x36U, 0x2AU, 0x2AU, 0x22U, 0x22U, 0x22U, 0U},  // М
      {0x22U, 0x22U, 0x22U, 0x3EU, 0x22U, 0x22U, 0x22U, 0U},  // Н
      {0x1CU, 0x22U, 0x22U, 0x22U, 0x22U, 0x22U, 0x1CU, 0U},  // О
      {0x3EU, 0x22U, 0x22U, 0x22U, 0x22U, 0x22U, 0x22U, 0U},  // П
      {0x1EU, 0x22U, 0x22U, 0x1EU, 0x02U, 0x02U, 0x02U, 0U},  // Р
      {0x1CU, 0x22U, 0x02U, 0x02U, 0x02U, 0x22U, 0x1CU, 0U},  // С
      {0x3EU, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0U},  // Т
      {0x22U, 0x22U, 0x22U, 0x3CU, 0x20U, 0x22U, 0x1CU, 0U},  // У
      {0x08U, 0x1CU, 0x2AU, 0x2AU, 0x1CU, 0x08U, 0x08U, 0U},  // Ф
      {0x22U, 0x22U, 0x14U, 0x08U, 0x14U, 0x22U, 0x22U, 0U},  // Х
      {0x22U, 0x22U, 0x22U, 0x22U, 0x22U, 0x3EU, 0x20U, 0U},  // Ц
      {0x22U, 0x22U, 0x22U, 0x3CU, 0x20U, 0x20U, 0x20U, 0U},  // Ч
      {0x2AU, 0x2AU, 0x2AU, 0x2AU, 0x2AU, 0x2AU, 0x3EU, 0U},  // Ш
      {0x2AU, 0x2AU, 0x2AU, 0x2AU, 0x2AU, 0x3EU, 0x20U, 0U},  // Щ
      {0x06U, 0x04U, 0x04U, 0x1CU, 0x24U, 0x24U, 0x1CU, 0U},  // Ъ
      {0x22U, 0x22U, 0x22U, 0x2EU, 0x32U, 0x32U, 0x2EU, 0U},  // Ы
      {0x02U, 0x02U, 0x02U, 0x1EU, 0x22U, 0x22U, 0x1EU, 0U},  // Ь
      {0x1CU, 0x22U, 0x20U, 0x38U, 0x20U, 0x22U, 0x1CU, 0U},  // Э
      {0x26U, 0x2AU, 0x2AU, 0x2EU, 0x2AU, 0x2AU, 0x26U, 0U},  // Ю
      {0x3CU, 0x22U, 0x22U, 0x3CU, 0x0AU, 0x12U, 0x22U, 0U},  // Я
  }};
  for (std::size_t i = 0U; i < 32U; ++i) {
    tbl.set_glyph_rows(96U + i, kCyrillicLetters[i], 3U);
    tbl.set_glyph_rows(128U + i, kCyrillicLetters[i], 4U);
  }
  // Slots 160, 161: Ё (U+0401), ё (U+0451)
  tbl.set_glyph_rows(160U, {0x14U, 0x00U, 0x3EU, 0x02U, 0x1EU, 0x02U, 0x3EU, 0U}, 2U);
  tbl.set_glyph_rows(161U, {0x14U, 0x00U, 0x3EU, 0x02U, 0x1EU, 0x02U, 0x3EU, 0U}, 3U);

  // Slots 162..177: typographic symbols & full-cell 7x16 connected box drawing
  tbl.set_glyph_rows(162U, {0x26U, 0x36U, 0x2AU, 0x3AU, 0x26U, 0x22U, 0x00U, 0U});  // № U+2116
  tbl.set_glyph_rows(163U, {0x00U, 0x28U, 0x14U, 0x0AU, 0x14U, 0x28U, 0x00U, 0U});  // « U+00AB
  tbl.set_glyph_rows(164U, {0x00U, 0x0AU, 0x14U, 0x28U, 0x14U, 0x0AU, 0x00U, 0U});  // » U+00BB
  tbl.set_glyph_rows(165U, {0x00U, 0x00U, 0x00U, 0x7FU, 0x00U, 0x00U, 0x00U, 0U});  // — U+2014
  tbl.set_glyph_rows(166U, {0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x2AU, 0U});  // … U+2026
  tbl.set_glyph_rows(167U, {0x08U, 0x1CU, 0x2AU, 0x08U, 0x08U, 0x08U, 0x08U, 0U});  // ↑ U+2191
  tbl.set_glyph_rows(168U, {0x00U, 0x20U, 0x10U, 0x0AU, 0x04U, 0x00U, 0x00U, 0U});  // ✓ U+2713
  tbl.set_full_cell_glyph(
      169U, {0U, 0U, 0U, 0U, 0U, 0U, 0U, 0x7FU, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U});   // ─ U+2500
  tbl.set_full_cell_glyph(170U, {0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U,
                                 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U});  // │ U+2502
  tbl.set_full_cell_glyph(171U, {0U,    0U,    0U,    0U,    0U,    0U,    0U,    0x78U,
                                 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U});  // ┌ U+250C
  tbl.set_full_cell_glyph(172U, {0U,    0U,    0U,    0U,    0U,    0U,    0U,    0x0FU,
                                 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U});  // ┐ U+2510
  tbl.set_full_cell_glyph(173U, {0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x78U,
                                 0U,    0U,    0U,    0U,    0U,    0U,    0U,    0U});      // └ U+2514
  tbl.set_full_cell_glyph(174U, {0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x0FU,
                                 0U,    0U,    0U,    0U,    0U,    0U,    0U,    0U});      // ┘ U+2518
  tbl.set_full_cell_glyph(175U, {0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x78U,
                                 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U});  // ├ U+251C
  tbl.set_full_cell_glyph(176U, {0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x0FU,
                                 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U});  // ┤ U+2524
  tbl.set_full_cell_glyph(177U, {0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x7FU,
                                 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U});  // ┼ U+253C

  // Sorted ascending ranges for O(log R) lookup:
  tbl.ranges = {{
      {U'\u0020', U'\u0020', 0U},
      {U'\u0021', U'\u007E', 2U},
      {U'\u00AB', U'\u00AB', 163U},
      {U'\u00BB', U'\u00BB', 164U},
      {U'\u0401', U'\u0401', 160U},
      {U'\u0410', U'\u042F', 96U},
      {U'\u0430', U'\u044F', 128U},
      {U'\u0451', U'\u0451', 161U},
      {U'\u2014', U'\u2014', 165U},
      {U'\u2026', U'\u2026', 166U},
      {U'\u2116', U'\u2116', 162U},
      {U'\u2191', U'\u2191', 167U},
      {U'\u2500', U'\u2500', 169U},
      {U'\u2502', U'\u2502', 170U},
      {U'\u250C', U'\u250C', 171U},
      {U'\u2510', U'\u2510', 172U},
      {U'\u2514', U'\u2514', 173U},
      {U'\u2518', U'\u2518', 174U},
      {U'\u251C', U'\u251C', 175U},
      {U'\u2524', U'\u2524', 176U},
      {U'\u253C', U'\u253C', 177U},
      {U'\u25A1', U'\u25A1', 1U},
      {U'\u2713', U'\u2713', 168U},
  }};
  return tbl;
}

inline constexpr BuiltinFallbackFontTables kBuiltinFallbackTables = build_fallback_tables();

}  // namespace detail

// Immutable zero-heap XIP-friendly UTF-8 bitmap font view supporting ASCII, full Cyrillic
// (`U+0400..U+04FF`), box-drawing, and Deck UI status glyphs.
class BitmapFont {
 public:
  static constexpr char32_t kMissingGlyphBoxCodepoint = U'\u25A1';  // '□' per DESIGN_SYSTEM.md §4

  constexpr BitmapFont() noexcept : BitmapFont(builtin_fallback_mono()) {}

  constexpr BitmapFont(SystemFontRole font_role, FontMetrics font_metrics,
                       std::span<const GlyphRange> sorted_ranges,
                       std::span<const GlyphDescriptor> glyph_descriptors,
                       std::span<const std::uint8_t> bitmap_blob,
                       std::uint32_t replacement_glyph_index = 1U,
                       GlyphBitOrder bit_order = GlyphBitOrder::LsbLeftDeckUi,
                       std::span<const GlyphKerningPair> kerning_pairs = {}) noexcept
      : role_(font_role),
        metrics_(font_metrics),
        ranges_(sorted_ranges),
        descriptors_(glyph_descriptors),
        mask_blob_(bitmap_blob),
        kerning_(kerning_pairs),
        replacement_index_(replacement_glyph_index),
        bit_order_(bit_order) {}

  // Built-in XIP fallback monospace font (7x16 cell, ASCII + Russian Cyrillic + box drawing).
  [[nodiscard]] static constexpr BitmapFont builtin_fallback_mono(
      SystemFontRole role_tag = SystemFontRole::Mono11) noexcept {
    return BitmapFont{
        role_tag,
        FontMetrics{12U, 4U, 16U, 19U, 9U, 7U, 7U, true},
        std::span<const GlyphRange>{detail::kBuiltinFallbackTables.ranges.data(),
                                    detail::kBuiltinFallbackTables.ranges.size()},
        std::span<const GlyphDescriptor>{detail::kBuiltinFallbackTables.descriptors.data(),
                                         detail::kBuiltinFallbackTables.descriptors.size()},
        std::span<const std::uint8_t>{detail::kBuiltinFallbackTables.masks.data(),
                                      detail::kBuiltinFallbackTables.masks.size()},
        1U,
        GlyphBitOrder::LsbLeftDeckUi,
    };
  }

  [[nodiscard]] constexpr SystemFontRole role() const noexcept { return role_; }
  [[nodiscard]] constexpr const FontMetrics& metrics() const noexcept { return metrics_; }
  [[nodiscard]] constexpr std::uint8_t ascent() const noexcept { return metrics_.ascent_px; }
  [[nodiscard]] constexpr std::uint8_t descent() const noexcept { return metrics_.descent_px; }
  [[nodiscard]] constexpr std::uint8_t line_height() const noexcept {
    return metrics_.line_height_px;
  }
  [[nodiscard]] constexpr std::uint8_t reading_line_height() const noexcept {
    return metrics_.reading_line_height_px;
  }
  [[nodiscard]] constexpr std::uint8_t cap_height() const noexcept {
    return metrics_.cap_height_px;
  }
  [[nodiscard]] constexpr bool is_monospace() const noexcept { return metrics_.is_monospace; }

  [[nodiscard]] constexpr bool has_glyph(char32_t codepoint) const noexcept {
    return find_glyph_index(codepoint) != kInvalidGlyphIndex;
  }

  // Resolves a Unicode codepoint to its glyph descriptor and 1-bit scanline mask. Unknown
  // codepoints deterministically map to the single replacement glyph (`□`, DESIGN_SYSTEM.md §4).
  [[nodiscard]] constexpr ResolvedGlyph lookup_glyph(char32_t codepoint) const noexcept {
    std::uint32_t idx = find_glyph_index(codepoint);
    bool replaced = false;
    if (idx == kInvalidGlyphIndex) {
      idx = (replacement_index_ < descriptors_.size()) ? replacement_index_ : 0U;
      replaced = true;
    }
    if (idx >= descriptors_.size()) {
      return ResolvedGlyph{};
    }
    const GlyphDescriptor desc = descriptors_[idx];
    const std::size_t off = desc.bitmap_byte_offset;
    const std::size_t len = desc.total_mask_bytes();
    const std::span<const std::uint8_t> slice =
        (off + len <= mask_blob_.size()) ? mask_blob_.subspan(off, len)
                                         : std::span<const std::uint8_t>{};
    return ResolvedGlyph{desc, slice, bit_order_, replaced};
  }

  [[nodiscard]] constexpr std::uint8_t advance_for(char32_t codepoint) const noexcept {
    return lookup_glyph(codepoint).descriptor.advance_px;
  }

  // Optional kerning adjustment (0 by default for crisp integer Deck UI fonts).
  [[nodiscard]] constexpr std::int8_t kerning_between(char32_t left_cp,
                                                      char32_t right_cp) const noexcept {
    for (const GlyphKerningPair& pair : kerning_) {
      if (pair.left_codepoint == left_cp && pair.right_codepoint == right_cp) {
        return pair.delta_px;
      }
    }
    return 0;
  }

 private:
  static constexpr std::uint32_t kInvalidGlyphIndex = 0xFFFFFFFFU;

  [[nodiscard]] constexpr std::uint32_t find_glyph_index(char32_t codepoint) const noexcept {
    std::size_t lo = 0U;
    std::size_t hi = ranges_.size();
    while (lo < hi) {
      const std::size_t mid = lo + ((hi - lo) / 2U);
      const GlyphRange& rng = ranges_[mid];
      if (codepoint < rng.first_codepoint) {
        hi = mid;
      } else if (codepoint > rng.last_codepoint) {
        lo = mid + 1U;
      } else {
        const auto offset = static_cast<std::uint32_t>(codepoint - rng.first_codepoint);
        const std::uint32_t resolved = rng.first_glyph_index + offset;
        return (resolved < descriptors_.size()) ? resolved : kInvalidGlyphIndex;
      }
    }
    return kInvalidGlyphIndex;
  }

  SystemFontRole role_{SystemFontRole::Mono11};
  FontMetrics metrics_{};
  std::span<const GlyphRange> ranges_{};
  std::span<const GlyphDescriptor> descriptors_{};
  std::span<const std::uint8_t> mask_blob_{};
  std::span<const GlyphKerningPair> kerning_{};
  std::uint32_t replacement_index_{1U};
  GlyphBitOrder bit_order_{GlyphBitOrder::LsbLeftDeckUi};
};

static_assert(BitmapFont::builtin_fallback_mono().has_glyph(U'A'));
static_assert(BitmapFont::builtin_fallback_mono().has_glyph(U'Я'));
static_assert(BitmapFont::builtin_fallback_mono().has_glyph(U'ё'));
static_assert(BitmapFont::builtin_fallback_mono().has_glyph(U'№'));
static_assert(BitmapFont::builtin_fallback_mono().has_glyph(U'✓'));
static_assert(BitmapFont::builtin_fallback_mono().has_glyph(U'─'));
static_assert(BitmapFont::builtin_fallback_mono().has_glyph(U'│'));
static_assert(BitmapFont::builtin_fallback_mono().has_glyph(U'┌'));
static_assert(BitmapFont::builtin_fallback_mono().has_glyph(U'┐'));
static_assert(BitmapFont::builtin_fallback_mono().has_glyph(U'└'));
static_assert(BitmapFont::builtin_fallback_mono().has_glyph(U'┘'));
static_assert(BitmapFont::builtin_fallback_mono().has_glyph(U'├'));
static_assert(BitmapFont::builtin_fallback_mono().has_glyph(U'┤'));
static_assert(BitmapFont::builtin_fallback_mono().has_glyph(U'┼'));
static_assert(!BitmapFont::builtin_fallback_mono().lookup_glyph(U'✓').is_replacement);
static_assert(BitmapFont::builtin_fallback_mono().lookup_glyph(U'┼').sample_pixel(3U, 7U));
static_assert(BitmapFont::builtin_fallback_mono().advance_for(U'Ж') == 7U);

}  // namespace gbx::api::graphics
