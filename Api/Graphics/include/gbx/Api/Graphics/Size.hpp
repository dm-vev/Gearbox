/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiGraphics
 * File:   Size.hpp
 *
 * Integer 2D width/height value type with clamp and emptiness helpers.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>

namespace gbx::api::graphics {

// Unsigned 16-bit 2D pixel extent (`width x height`).
struct Size {
  std::uint16_t width{0U};
  std::uint16_t height{0U};

  [[nodiscard]] static constexpr Size zero() noexcept { return Size{0U, 0U}; }

  [[nodiscard]] constexpr bool is_empty() const noexcept { return width == 0U || height == 0U; }

  [[nodiscard]] constexpr std::uint32_t area() const noexcept {
    return static_cast<std::uint32_t>(width) * static_cast<std::uint32_t>(height);
  }

  [[nodiscard]] constexpr std::size_t byte_size_rgb565() const noexcept {
    return static_cast<std::size_t>(area()) * sizeof(std::uint16_t);
  }

  [[nodiscard]] constexpr bool fits_within(Size container) const noexcept {
    return width <= container.width && height <= container.height;
  }

  [[nodiscard]] constexpr Size clamped_min(Size minimum) const noexcept {
    return Size{
        (width < minimum.width) ? minimum.width : width,
        (height < minimum.height) ? minimum.height : height,
    };
  }

  [[nodiscard]] constexpr Size clamped_max(Size maximum) const noexcept {
    return Size{
        (width > maximum.width) ? maximum.width : width,
        (height > maximum.height) ? maximum.height : height,
    };
  }

  [[nodiscard]] constexpr Size clamped(Size minimum, Size maximum) const noexcept {
    return clamped_min(minimum).clamped_max(maximum);
  }

  [[nodiscard]] constexpr Size expanded(std::int32_t delta_width,
                                        std::int32_t delta_height) const noexcept {
    const std::int32_t w = static_cast<std::int32_t>(width) + delta_width;
    const std::int32_t h = static_cast<std::int32_t>(height) + delta_height;
    return Size{
        (w <= 0) ? static_cast<std::uint16_t>(0U)
                 : ((w > 0xFFFF) ? static_cast<std::uint16_t>(0xFFFFU)
                                 : static_cast<std::uint16_t>(w)),
        (h <= 0) ? static_cast<std::uint16_t>(0U)
                 : ((h > 0xFFFF) ? static_cast<std::uint16_t>(0xFFFFU)
                                 : static_cast<std::uint16_t>(h)),
    };
  }

  [[nodiscard]] constexpr auto operator<=>(const Size&) const noexcept = default;
};

// Native landscape display dimensions of the LilyGO T-Deck Plus 2.8" IPS TFT (ST7789).
inline constexpr Size kTDeckDisplaySize{320U, 240U};
inline constexpr std::size_t kTDeckSingleFrameBytes = kTDeckDisplaySize.byte_size_rgb565();
inline constexpr std::size_t kTDeckDoubleFrameBytes = kTDeckSingleFrameBytes * 2U;

static_assert(sizeof(Size) == 4U);
static_assert(kTDeckSingleFrameBytes == 153600U);
static_assert(kTDeckDoubleFrameBytes == 307200U);

}  // namespace gbx::api::graphics
