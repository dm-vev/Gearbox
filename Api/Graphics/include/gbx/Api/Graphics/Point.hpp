/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiGraphics
 * File:   Point.hpp
 *
 * Integer 2D coordinate value type for layout and rasterisation geometry.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <compare>
#include <cstdint>
#include <limits>

namespace gbx::api::graphics {

// Signed 16-bit 2D pixel coordinate (`(0, 0)` at top-left of the 320x240 display).
// Arithmetic saturates cleanly to `[INT16_MIN, INT16_MAX]` to prevent signed overflow under UBSan.
struct Point {
  std::int16_t x{0};
  std::int16_t y{0};

  [[nodiscard]] static constexpr Point origin() noexcept { return Point{0, 0}; }

  [[nodiscard]] static constexpr std::int16_t saturate_i16(std::int32_t value) noexcept {
    if (value < static_cast<std::int32_t>(std::numeric_limits<std::int16_t>::min())) {
      return std::numeric_limits<std::int16_t>::min();
    }
    if (value > static_cast<std::int32_t>(std::numeric_limits<std::int16_t>::max())) {
      return std::numeric_limits<std::int16_t>::max();
    }
    return static_cast<std::int16_t>(value);
  }

  [[nodiscard]] constexpr Point translated(std::int32_t delta_x,
                                           std::int32_t delta_y) const noexcept {
    return Point{
        saturate_i16(static_cast<std::int32_t>(x) + delta_x),
        saturate_i16(static_cast<std::int32_t>(y) + delta_y),
    };
  }

  [[nodiscard]] constexpr Point clamped(std::int16_t min_x, std::int16_t min_y,
                                        std::int16_t max_x, std::int16_t max_y) const noexcept {
    const std::int16_t cx = (x < min_x) ? min_x : ((x > max_x) ? max_x : x);
    const std::int16_t cy = (y < min_y) ? min_y : ((y > max_y) ? max_y : y);
    return Point{cx, cy};
  }

  [[nodiscard]] constexpr std::uint32_t manhattan_distance(Point other) const noexcept {
    const std::int32_t dx = static_cast<std::int32_t>(x) - static_cast<std::int32_t>(other.x);
    const std::int32_t dy = static_cast<std::int32_t>(y) - static_cast<std::int32_t>(other.y);
    const auto abs_dx = static_cast<std::uint32_t>((dx < 0) ? -dx : dx);
    const auto abs_dy = static_cast<std::uint32_t>((dy < 0) ? -dy : dy);
    return abs_dx + abs_dy;
  }

  [[nodiscard]] constexpr std::uint16_t chebyshev_distance(Point other) const noexcept {
    const std::int32_t dx = static_cast<std::int32_t>(x) - static_cast<std::int32_t>(other.x);
    const std::int32_t dy = static_cast<std::int32_t>(y) - static_cast<std::int32_t>(other.y);
    const auto abs_dx = static_cast<std::uint32_t>((dx < 0) ? -dx : dx);
    const auto abs_dy = static_cast<std::uint32_t>((dy < 0) ? -dy : dy);
    const std::uint32_t max_d = (abs_dx >= abs_dy) ? abs_dx : abs_dy;
    return (max_d > 0xFFFFU) ? static_cast<std::uint16_t>(0xFFFFU)
                             : static_cast<std::uint16_t>(max_d);
  }

  [[nodiscard]] constexpr std::uint64_t distance_squared(Point other) const noexcept {
    const std::int64_t dx = static_cast<std::int64_t>(x) - static_cast<std::int64_t>(other.x);
    const std::int64_t dy = static_cast<std::int64_t>(y) - static_cast<std::int64_t>(other.y);
    return static_cast<std::uint64_t>(dx * dx + dy * dy);
  }

  [[nodiscard]] constexpr Point operator+(Point offset) const noexcept {
    return translated(offset.x, offset.y);
  }

  [[nodiscard]] constexpr Point operator-(Point offset) const noexcept {
    return translated(-static_cast<std::int32_t>(offset.x), -static_cast<std::int32_t>(offset.y));
  }

  [[nodiscard]] constexpr auto operator<=>(const Point&) const noexcept = default;
};

static_assert(sizeof(Point) == 4U);
static_assert(Point{10, 20}.translated(-15, 5) == Point{-5, 25});

}  // namespace gbx::api::graphics
