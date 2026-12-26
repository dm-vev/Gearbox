/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiGraphics
 * File:   Palette.hpp
 *
 * Indexed RGB565 colour palette table with lookup and alpha blending helpers.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Api/Graphics/ColorRgb565.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::graphics {

enum class IndexedPixelDepth : std::uint8_t {
  Bits1 = 1U,  // 2-color monochrome bitmap fonts, 1-bit crisp icons
  Bits2 = 2U,  // 4-color retro handheld palettes (DMG / 2-bit dither)
  Bits4 = 4U,  // 16-color UI multi-tone icons, syntax badges, CHIP-8 / retro sprites
  Bits8 = 8U,  // 256-color dithered Telegram bridge thumbnails & NES scanlines
};

// Non-owning XIP-safe read-only view over an RGB565 color lookup table.
class PaletteView {
 public:
  constexpr PaletteView() noexcept = default;
  constexpr explicit PaletteView(std::span<const ColorRgb565> color_entries) noexcept
      : entries_(color_entries) {}

  [[nodiscard]] constexpr bool empty() const noexcept { return entries_.empty(); }
  [[nodiscard]] constexpr std::size_t entry_count() const noexcept { return entries_.size(); }
  [[nodiscard]] constexpr std::span<const ColorRgb565> entries() const noexcept { return entries_; }

  [[nodiscard]] constexpr ColorRgb565 lookup(
      std::uint8_t color_index, ColorRgb565 fallback = colors::kBlack) const noexcept {
    if (color_index < entries_.size()) {
      return entries_[color_index];
    }
    return fallback;
  }

 private:
  std::span<const ColorRgb565> entries_{};
};

template <std::size_t EntryCount>
class FixedPalette {
  static_assert(EntryCount >= 2U && EntryCount <= 256U);

 public:
  std::array<ColorRgb565, EntryCount> colors{};

  [[nodiscard]] constexpr PaletteView view() const noexcept {
    return PaletteView{std::span<const ColorRgb565>{colors.data(), colors.size()}};
  }

  [[nodiscard]] constexpr operator PaletteView() const noexcept { return view(); }

  [[nodiscard]] constexpr ColorRgb565 operator[](std::size_t idx) const noexcept {
    return (idx < EntryCount) ? colors[idx] : colors::kBlack;
  }
};

using Palette1Bit = FixedPalette<2U>;
using Palette2Bit = FixedPalette<4U>;
using Palette4Bit = FixedPalette<16U>;
using Palette8Bit = FixedPalette<256U>;

namespace palettes {

[[nodiscard]] constexpr Palette1Bit monochrome(ColorRgb565 background,
                                               ColorRgb565 foreground) noexcept {
  return Palette1Bit{{background, foreground}};
}

[[nodiscard]] constexpr Palette2Bit obsidian_amber_ramp() noexcept {
  return Palette2Bit{{
      colors::kNightBackground,
      colors::kNightTabWell,
      colors::kDayPendingAmber,
      colors::kNightPendingAmber,
  }};
}

[[nodiscard]] constexpr Palette2Bit handheld_matrix_green() noexcept {
  return Palette2Bit{{
      ColorRgb565::from_hex(0x0F380FU),
      ColorRgb565::from_hex(0x306230U),
      ColorRgb565::from_hex(0x8BAC0FU),
      ColorRgb565::from_hex(0x9BBC0FU),
  }};
}

[[nodiscard]] constexpr Palette4Bit grayscale_16() noexcept {
  Palette4Bit result{};
  for (std::size_t i = 0U; i < 16U; ++i) {
    const auto intensity = static_cast<std::uint8_t>(i * 17U);
    result.colors[i] = ColorRgb565::from_rgb888(intensity, intensity, intensity);
  }
  return result;
}

// Deterministic RGB332 -> RGB565 LUT used for compact 8-bit dithered bridge thumbnails on 320x240.
[[nodiscard]] constexpr Palette8Bit rgb332_thumbnail_lut() noexcept {
  Palette8Bit result{};
  for (std::uint32_t idx = 0U; idx < 256U; ++idx) {
    const std::uint8_t r3 = static_cast<std::uint8_t>((idx >> 5U) & 0x07U);
    const std::uint8_t g3 = static_cast<std::uint8_t>((idx >> 2U) & 0x07U);
    const std::uint8_t b2 = static_cast<std::uint8_t>(idx & 0x03U);
    const std::uint8_t r8 = static_cast<std::uint8_t>((r3 * 255U + 3U) / 7U);
    const std::uint8_t g8 = static_cast<std::uint8_t>((g3 * 255U + 3U) / 7U);
    const std::uint8_t b8 = static_cast<std::uint8_t>(b2 * 85U);
    result.colors[idx] = ColorRgb565::from_rgb888(r8, g8, b8);
  }
  return result;
}

}  // namespace palettes

// Extracts a single packed pixel index at `pixel_x` from an MSB-first or LSB-first packed row.
[[nodiscard]] constexpr std::uint8_t extract_packed_index(
    IndexedPixelDepth depth, std::span<const std::uint8_t> packed_row, std::size_t pixel_x,
    bool lsb_first_bits = false) noexcept {
  switch (depth) {
    case IndexedPixelDepth::Bits1: {
      const std::size_t byte_idx = pixel_x >> 3U;
      if (byte_idx >= packed_row.size()) {
        return 0U;
      }
      const std::uint8_t bit_pos = static_cast<std::uint8_t>(pixel_x & 7U);
      const std::uint8_t shift = lsb_first_bits ? bit_pos : static_cast<std::uint8_t>(7U - bit_pos);
      return static_cast<std::uint8_t>((packed_row[byte_idx] >> shift) & 0x01U);
    }
    case IndexedPixelDepth::Bits2: {
      const std::size_t byte_idx = pixel_x >> 2U;
      if (byte_idx >= packed_row.size()) {
        return 0U;
      }
      const std::uint8_t crumb_pos = static_cast<std::uint8_t>((pixel_x & 3U) * 2U);
      const std::uint8_t shift =
          lsb_first_bits ? crumb_pos : static_cast<std::uint8_t>(6U - crumb_pos);
      return static_cast<std::uint8_t>((packed_row[byte_idx] >> shift) & 0x03U);
    }
    case IndexedPixelDepth::Bits4: {
      const std::size_t byte_idx = pixel_x >> 1U;
      if (byte_idx >= packed_row.size()) {
        return 0U;
      }
      const bool low_nibble = lsb_first_bits ? ((pixel_x & 1U) == 0U) : ((pixel_x & 1U) != 0U);
      return low_nibble ? static_cast<std::uint8_t>(packed_row[byte_idx] & 0x0FU)
                        : static_cast<std::uint8_t>((packed_row[byte_idx] >> 4U) & 0x0FU);
    }
    case IndexedPixelDepth::Bits8: {
      return (pixel_x < packed_row.size()) ? packed_row[pixel_x] : 0U;
    }
  }
  return 0U;
}

// Expands `[start_pixel_x, start_pixel_x + out_rgb565.size())` of a packed indexed scanline
// directly into an RGB565 destination span with zero heap allocation.
[[nodiscard]] constexpr foundation::Status expand_indexed_scanline(
    IndexedPixelDepth depth, std::span<const std::uint8_t> packed_row, std::size_t start_pixel_x,
    std::span<ColorRgb565> out_rgb565, PaletteView palette,
    bool lsb_first_bits = false) noexcept {
  const auto bits_per_pixel = static_cast<std::size_t>(depth);
  const std::size_t required_bits = (start_pixel_x + out_rgb565.size()) * bits_per_pixel;
  const std::size_t required_bytes = (required_bits + 7U) / 8U;
  if (packed_row.size() < required_bytes) {
    return foundation::StatusCode::BufferTooSmall;
  }
  for (std::size_t i = 0U; i < out_rgb565.size(); ++i) {
    const std::uint8_t idx =
        extract_packed_index(depth, packed_row, start_pixel_x + i, lsb_first_bits);
    out_rgb565[i] = palette.lookup(idx);
  }
  return foundation::Status::ok();
}

// Applies optional CRT/retro scanline darkening on odd rows (`attenuation_u8 == 0` is a no-op).
constexpr void apply_scanline_attenuation(std::span<ColorRgb565> scanline,
                                          std::uint8_t attenuation_u8) noexcept {
  if (attenuation_u8 == 0U) {
    return;
  }
  for (ColorRgb565& px : scanline) {
    px = px.darken(attenuation_u8);
  }
}

}  // namespace gbx::api::graphics
