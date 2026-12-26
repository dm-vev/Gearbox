/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiGraphics
 * File:   ColorRgb565.hpp
 *
 * RGB565 colour packing, unpacking, blending, and interpolation helpers.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <compare>
#include <cstdint>

namespace gbx::api::graphics {

// 16-bit RGB565 pixel type (`RRRRRGGGGGGBBBBB`) tailored for the LilyGO T-Deck Plus
// 320x240 IPS ST7789 panel and Codex's DESIGN_SYSTEM.md sRGB/RGB565 color specification.
class ColorRgb565 {
 public:
  constexpr ColorRgb565() noexcept = default;
  constexpr explicit ColorRgb565(std::uint16_t raw_word) noexcept : raw_(raw_word) {}

  [[nodiscard]] static constexpr ColorRgb565 from_raw(std::uint16_t raw_word) noexcept {
    return ColorRgb565{raw_word};
  }

  [[nodiscard]] static constexpr ColorRgb565 from_rgb565_components(std::uint8_t red_5,
                                                                    std::uint8_t green_6,
                                                                    std::uint8_t blue_5) noexcept {
    const std::uint16_t packed =
        static_cast<std::uint16_t>(((static_cast<std::uint16_t>(red_5) & 0x1FU) << 11U) |
                                   ((static_cast<std::uint16_t>(green_6) & 0x3FU) << 5U) |
                                   (static_cast<std::uint16_t>(blue_5) & 0x1FU));
    return ColorRgb565{packed};
  }

  // Canonical packing per DESIGN_SYSTEM.md §3: `((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)`.
  [[nodiscard]] static constexpr ColorRgb565 from_rgb888(std::uint8_t red_8,
                                                         std::uint8_t green_8,
                                                         std::uint8_t blue_8) noexcept {
    return from_rgb565_components(static_cast<std::uint8_t>(red_8 >> 3U),
                                  static_cast<std::uint8_t>(green_8 >> 2U),
                                  static_cast<std::uint8_t>(blue_8 >> 3U));
  }

  [[nodiscard]] static constexpr ColorRgb565 from_hex(std::uint32_t rgb24_hex) noexcept {
    return from_rgb888(static_cast<std::uint8_t>((rgb24_hex >> 16U) & 0xFFU),
                       static_cast<std::uint8_t>((rgb24_hex >> 8U) & 0xFFU),
                       static_cast<std::uint8_t>(rgb24_hex & 0xFFU));
  }

  [[nodiscard]] static constexpr ColorRgb565 from_big_endian_spi(
      std::uint16_t big_endian_word) noexcept {
    const auto swapped = static_cast<std::uint16_t>((big_endian_word >> 8U) |
                                                    (big_endian_word << 8U));
    return ColorRgb565{swapped};
  }

  [[nodiscard]] constexpr std::uint16_t raw() const noexcept { return raw_; }

  [[nodiscard]] constexpr std::uint8_t r5() const noexcept {
    return static_cast<std::uint8_t>((raw_ >> 11U) & 0x1FU);
  }

  [[nodiscard]] constexpr std::uint8_t g6() const noexcept {
    return static_cast<std::uint8_t>((raw_ >> 5U) & 0x3FU);
  }

  [[nodiscard]] constexpr std::uint8_t b5() const noexcept {
    return static_cast<std::uint8_t>(raw_ & 0x1FU);
  }

  // Bit-replicated expansion back to 8-bit sRGB channels (`0x00..0xFF`).
  [[nodiscard]] constexpr std::uint8_t r8() const noexcept {
    const std::uint8_t c5 = r5();
    return static_cast<std::uint8_t>((c5 << 3U) | (c5 >> 2U));
  }

  [[nodiscard]] constexpr std::uint8_t g8() const noexcept {
    const std::uint8_t c6 = g6();
    return static_cast<std::uint8_t>((c6 << 2U) | (c6 >> 4U));
  }

  [[nodiscard]] constexpr std::uint8_t b8() const noexcept {
    const std::uint8_t c5 = b5();
    return static_cast<std::uint8_t>((c5 << 3U) | (c5 >> 2U));
  }

  [[nodiscard]] constexpr std::uint32_t to_rgb888_hex() const noexcept {
    return (static_cast<std::uint32_t>(r8()) << 16U) |
           (static_cast<std::uint32_t>(g8()) << 8U) |
           static_cast<std::uint32_t>(b8());
  }

  // Converts host little-endian RGB565 into MSB-first ST7789 SPI DMA wire order.
  [[nodiscard]] constexpr std::uint16_t to_big_endian_spi() const noexcept {
    return static_cast<std::uint16_t>((raw_ >> 8U) | (raw_ << 8U));
  }

  // Straight-alpha blend (`alpha_u8 == 0` -> `background`, `alpha_u8 == 255` -> `foreground`).
  [[nodiscard]] static constexpr ColorRgb565 alpha_blend(ColorRgb565 foreground,
                                                         ColorRgb565 background,
                                                         std::uint8_t alpha_u8) noexcept {
    if (alpha_u8 == 0U) {
      return background;
    }
    if (alpha_u8 == 255U) {
      return foreground;
    }
    const std::uint32_t inv_alpha = 255U - static_cast<std::uint32_t>(alpha_u8);
    const std::uint32_t r_mix =
        (static_cast<std::uint32_t>(foreground.r5()) * alpha_u8 +
         static_cast<std::uint32_t>(background.r5()) * inv_alpha + 127U) /
        255U;
    const std::uint32_t g_mix =
        (static_cast<std::uint32_t>(foreground.g6()) * alpha_u8 +
         static_cast<std::uint32_t>(background.g6()) * inv_alpha + 127U) /
        255U;
    const std::uint32_t b_mix =
        (static_cast<std::uint32_t>(foreground.b5()) * alpha_u8 +
         static_cast<std::uint32_t>(background.b5()) * inv_alpha + 127U) /
        255U;
    return from_rgb565_components(static_cast<std::uint8_t>(r_mix),
                                  static_cast<std::uint8_t>(g_mix),
                                  static_cast<std::uint8_t>(b_mix));
  }

  [[nodiscard]] static constexpr ColorRgb565 lerp(ColorRgb565 start_color,
                                                  ColorRgb565 end_color,
                                                  std::uint8_t factor_u8) noexcept {
    return alpha_blend(end_color, start_color, factor_u8);
  }

  // Darkens toward pure black (`amount_u8 == 0` unchanged, `255` -> black).
  [[nodiscard]] constexpr ColorRgb565 darken(std::uint8_t amount_u8) const noexcept {
    return alpha_blend(ColorRgb565{0x0000U}, *this, amount_u8);
  }

  // Lightens toward pure white (`amount_u8 == 0` unchanged, `255` -> white).
  [[nodiscard]] constexpr ColorRgb565 lighten(std::uint8_t amount_u8) const noexcept {
    return alpha_blend(ColorRgb565{0xFFFFU}, *this, amount_u8);
  }

  [[nodiscard]] constexpr ColorRgb565 inverted() const noexcept {
    return ColorRgb565{static_cast<std::uint16_t>(~raw_)};
  }

  // Perceptual BT.709 relative luminance scaled to `[0, 1000]` permille without floating-point.
  [[nodiscard]] constexpr std::uint16_t luminance_permille() const noexcept {
    const std::uint32_t weighted =
        (213U * static_cast<std::uint32_t>(r8())) +
        (715U * static_cast<std::uint32_t>(g8())) +
        (72U * static_cast<std::uint32_t>(b8()));
    return static_cast<std::uint16_t>((weighted + 127U) / 255U);
  }

  [[nodiscard]] constexpr std::uint16_t contrast_delta_permille(ColorRgb565 other) const noexcept {
    const std::uint16_t lhs_lum = luminance_permille();
    const std::uint16_t rhs_lum = other.luminance_permille();
    return (lhs_lum >= rhs_lum) ? static_cast<std::uint16_t>(lhs_lum - rhs_lum)
                                : static_cast<std::uint16_t>(rhs_lum - lhs_lum);
  }

  // Checks readable contrast separation on the 2.8" IPS TFT (`default >= 450` permille delta).
  [[nodiscard]] constexpr bool has_readable_contrast_against(
      ColorRgb565 background, std::uint16_t minimum_delta_permille = 450U) const noexcept {
    return contrast_delta_permille(background) >= minimum_delta_permille;
  }

  [[nodiscard]] constexpr auto operator<=>(const ColorRgb565&) const noexcept = default;

 private:
  std::uint16_t raw_{0U};
};

namespace colors {

// Shared DESIGN_SYSTEM.md §3 reference words.
inline constexpr ColorRgb565 kBlack = ColorRgb565::from_raw(0x0000U);
inline constexpr ColorRgb565 kWhite = ColorRgb565::from_raw(0xFFFFU);
inline constexpr ColorRgb565 kShadow = ColorRgb565::from_raw(0x0843U);
inline constexpr ColorRgb565 kHighlightGlint = ColorRgb565::from_raw(0x867FU);
inline constexpr ColorRgb565 kUnreadBadgeRed = ColorRgb565::from_raw(0xE149U);

// Day (Paper / High-Contrast) palette tokens from DESIGN_SYSTEM.md §3.
inline constexpr ColorRgb565 kDayBackground = ColorRgb565::from_raw(0xF7BDU);
inline constexpr ColorRgb565 kDayTextPrimary = ColorRgb565::from_raw(0x10C5U);
inline constexpr ColorRgb565 kDayTextMuted = ColorRgb565::from_raw(0x428DU);
inline constexpr ColorRgb565 kDayDivider = ColorRgb565::from_raw(0xB619U);
inline constexpr ColorRgb565 kDayTabWell = ColorRgb565::from_raw(0xDF3DU);
inline constexpr ColorRgb565 kDayLinkValue = ColorRgb565::from_raw(0x0A51U);
inline constexpr ColorRgb565 kDayReadyRx = ColorRgb565::from_raw(0x0B27U);
inline constexpr ColorRgb565 kDayPendingAmber = ColorRgb565::from_raw(0x9180U);
inline constexpr ColorRgb565 kDayFocusTop = ColorRgb565::from_raw(0x2316U);
inline constexpr ColorRgb565 kDayFocusBottom = ColorRgb565::from_raw(0x11B0U);

// Night (Obsidian / Amber) palette tokens from DESIGN_SYSTEM.md §3.
inline constexpr ColorRgb565 kNightBackground = ColorRgb565::from_raw(0x10A4U);
inline constexpr ColorRgb565 kNightTextPrimary = ColorRgb565::from_raw(0xEF7DU);
inline constexpr ColorRgb565 kNightTextMuted = ColorRgb565::from_raw(0xAE1BU);
inline constexpr ColorRgb565 kNightDivider = ColorRgb565::from_raw(0x320BU);
inline constexpr ColorRgb565 kNightTabWell = ColorRgb565::from_raw(0x2168U);
inline constexpr ColorRgb565 kNightLinkValue = ColorRgb565::from_raw(0x867FU);
inline constexpr ColorRgb565 kNightReadyRx = ColorRgb565::from_raw(0x66F3U);
inline constexpr ColorRgb565 kNightPendingAmber = ColorRgb565::from_raw(0xFDECU);
inline constexpr ColorRgb565 kNightFocusTop = ColorRgb565::from_raw(0x3BB9U);
inline constexpr ColorRgb565 kNightFocusBottom = ColorRgb565::from_raw(0x11B0U);

}  // namespace colors

static_assert(sizeof(ColorRgb565) == 2U);
static_assert(ColorRgb565::from_hex(0xF7F7EFU) == colors::kDayBackground);
static_assert(ColorRgb565::from_hex(0x101522U) == colors::kNightBackground);
static_assert(colors::kNightTextPrimary.has_readable_contrast_against(colors::kNightBackground));
static_assert(colors::kDayTextPrimary.has_readable_contrast_against(colors::kDayBackground));

}  // namespace gbx::api::graphics
