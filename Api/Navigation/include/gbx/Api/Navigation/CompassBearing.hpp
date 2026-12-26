/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNavigation
 * File:   CompassBearing.hpp
 *
 * Layer 2 GNSS positioning, GPX tracks, projections, and map-tile API header for compass bearing.
 * Primary types: CompassWind16, NavigationLocale, CompassBearing, GroundSpeed.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <compare>
#include <cstdint>
#include <string_view>

#include "gbx/Foundation/StaticString.hpp"

namespace gbx::api::navigation {

// 16-wind cardinal / intercardinal compass sectors (22.5 degrees = 225 decidegrees per sector).
enum class CompassWind16 : std::uint8_t {
  N = 0,
  NNE = 1,
  NE = 2,
  ENE = 3,
  E = 4,
  ESE = 5,
  SE = 6,
  SSE = 7,
  S = 8,
  SSW = 9,
  SW = 10,
  WSW = 11,
  W = 12,
  WNW = 13,
  NW = 14,
  NNW = 15,
};

// Bilingual EN / RU compass rose labels matching `PRODUCT_VISION.md` §4 system language toggle.
enum class NavigationLocale : std::uint8_t {
  English = 0,
  Russian = 1,
};

inline constexpr std::array<std::string_view, 16> kEnglishCompassWinds = {
    "N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE",
    "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW",
};

inline constexpr std::array<std::string_view, 16> kRussianCompassWinds = {
    "С", "ССВ", "СВ", "ВСВ", "В", "ВЮВ", "ЮВ", "ЮЮВ",
    "Ю", "ЮЮЗ", "ЮЗ", "ЗЮЗ", "З", "ЗСЗ", "СЗ", "ССЗ",
};

[[nodiscard]] constexpr std::string_view compass_wind_label(
    CompassWind16 wind, NavigationLocale locale = NavigationLocale::English) noexcept {
  const auto idx = static_cast<std::uint8_t>(wind) & 0x0FU;
  return (locale == NavigationLocale::Russian) ? kRussianCompassWinds[idx]
                                               : kEnglishCompassWinds[idx];
}

// Normalized compass bearing in decidegrees (`0..3599` -> `0.0°..359.9°` clockwise from North).
class CompassBearing {
 public:
  static constexpr std::uint16_t kFullCircleDecidegrees = 3600U;
  static constexpr std::uint16_t kHalfCircleDecidegrees = 1800U;

  constexpr CompassBearing() noexcept = default;

  constexpr explicit CompassBearing(std::int32_t raw_decidegrees) noexcept
      : decidegrees_(normalize_decidegrees(raw_decidegrees)) {}

  [[nodiscard]] static constexpr CompassBearing from_decidegrees(std::int32_t value) noexcept {
    return CompassBearing{value};
  }

  [[nodiscard]] static constexpr CompassBearing from_whole_degrees(std::int32_t degrees) noexcept {
    return CompassBearing{degrees * 10};
  }

  [[nodiscard]] constexpr std::uint16_t decidegrees() const noexcept { return decidegrees_; }
  [[nodiscard]] constexpr std::uint16_t whole_degrees() const noexcept {
    return static_cast<std::uint16_t>(decidegrees_ / 10U);
  }
  [[nodiscard]] constexpr std::uint8_t tenths_remainder() const noexcept {
    return static_cast<std::uint8_t>(decidegrees_ % 10U);
  }

  // Maps `[0..3599]` into one of the 16 compass rose sectors centered at multiples of 22.5° (`225`).
  [[nodiscard]] constexpr CompassWind16 wind_16() const noexcept {
    // Sector width = 22.5 deg = 450 half-decidegrees; half-sector offset = 11.25 deg = 225.
    const std::uint32_t half_decideg = (static_cast<std::uint32_t>(decidegrees_) * 2U) + 225U;
    const std::uint32_t sector = (half_decideg / 450U) & 0x0FU;
    return static_cast<CompassWind16>(sector);
  }

  [[nodiscard]] constexpr std::string_view wind_label(
      NavigationLocale locale = NavigationLocale::English) const noexcept {
    return compass_wind_label(wind_16(), locale);
  }

  [[nodiscard]] constexpr CompassBearing reciprocal() const noexcept {
    return CompassBearing{static_cast<std::int32_t>(decidegrees_) + kHalfCircleDecidegrees};
  }

  // Signed shortest turn angle from `*this` current heading toward `target_course` in `[-1800, +1800]`
  // decidegrees (`< 0` = turn left/port, `> 0` = turn right/starboard).
  [[nodiscard]] constexpr std::int16_t relative_course_delta_decidegrees(
      CompassBearing target_course) const noexcept {
    std::int32_t diff = static_cast<std::int32_t>(target_course.decidegrees_) -
                        static_cast<std::int32_t>(decidegrees_);
    if (diff > kHalfCircleDecidegrees) {
      diff -= kFullCircleDecidegrees;
    } else if (diff <= -static_cast<std::int32_t>(kHalfCircleDecidegrees)) {
      diff += kFullCircleDecidegrees;
    }
    return static_cast<std::int16_t>(diff);
  }

  // Formats e.g. `"318.5° NW"` or `"318.5° СЗ"` for HUD overlays on the 320x240 display.
  [[nodiscard]] foundation::StaticString<24> format_hud_label(
      NavigationLocale locale = NavigationLocale::English) const noexcept {
    foundation::StaticString<24> out{};
    (void)out.append_unsigned(whole_degrees());
    (void)out.append_char('.');
    (void)out.append_char(static_cast<char>('0' + tenths_remainder()));
    (void)out.append_codepoint(U'\u00B0');
    (void)out.append_char(' ');
    (void)out.append(wind_label(locale));
    return out;
  }

  [[nodiscard]] constexpr auto operator<=>(const CompassBearing&) const noexcept = default;

 private:
  [[nodiscard]] static constexpr std::uint16_t normalize_decidegrees(std::int32_t raw) noexcept {
    std::int32_t mod = raw % static_cast<std::int32_t>(kFullCircleDecidegrees);
    if (mod < 0) {
      mod += static_cast<std::int32_t>(kFullCircleDecidegrees);
    }
    return static_cast<std::uint16_t>(mod);
  }

  std::uint16_t decidegrees_{0U};
};

// Fixed-point ground speed value stored in `mm/s` with exact integer conversions to `m/s`,
// `km/h`, `knots` (`1 knot = 1852 m / 3600 s`), and hiking pace (`seconds/km`).
class GroundSpeed {
 public:
  constexpr GroundSpeed() noexcept = default;
  constexpr explicit GroundSpeed(std::uint32_t mm_per_sec) noexcept : mm_per_second_(mm_per_sec) {}

  [[nodiscard]] static constexpr GroundSpeed from_mm_per_second(std::uint32_t mm_s) noexcept {
    return GroundSpeed{mm_s};
  }

  [[nodiscard]] static constexpr GroundSpeed from_km_per_hour_tenths(
      std::uint32_t tenths_kmh) noexcept {
    // `1.0 km/h = 1000 / 3.6 mm/s -> tenths_kmh * 1000 / 36 mm/s`.
    const std::uint64_t mm_s = (static_cast<std::uint64_t>(tenths_kmh) * 1'000ULL + 18ULL) / 36ULL;
    return GroundSpeed{static_cast<std::uint32_t>(mm_s)};
  }

  [[nodiscard]] static constexpr GroundSpeed from_knots_tenths(
      std::uint32_t tenths_knots) noexcept {
    // `0.1 knot = 185.2 m / 3600 s = 185'200 / 3600 mm/s = 463 / 9 mm/s`.
    const std::uint64_t mm_s = (static_cast<std::uint64_t>(tenths_knots) * 463ULL + 4ULL) / 9ULL;
    return GroundSpeed{static_cast<std::uint32_t>(mm_s)};
  }

  [[nodiscard]] constexpr std::uint32_t mm_per_second() const noexcept { return mm_per_second_; }

  [[nodiscard]] constexpr std::uint32_t meters_per_second_tenths() const noexcept {
    return (mm_per_second_ + 50U) / 100U;
  }

  [[nodiscard]] constexpr std::uint32_t kilometers_per_hour_tenths() const noexcept {
    return static_cast<std::uint32_t>(
        (static_cast<std::uint64_t>(mm_per_second_) * 36ULL + 500ULL) / 1'000ULL);
  }

  [[nodiscard]] constexpr std::uint32_t knots_tenths() const noexcept {
    return static_cast<std::uint32_t>(
        (static_cast<std::uint64_t>(mm_per_second_) * 9ULL + 231ULL) / 463ULL);
  }

  // Running / hiking pace in whole seconds per kilometer (`0` when stationary `< 0.1 m/s`).
  [[nodiscard]] constexpr std::uint32_t pace_seconds_per_kilometer() const noexcept {
    if (mm_per_second_ < 100U) {
      return 0U;
    }
    return static_cast<std::uint32_t>(1'000'000ULL / mm_per_second_);
  }

  [[nodiscard]] constexpr auto operator<=>(const GroundSpeed&) const noexcept = default;

 private:
  std::uint32_t mm_per_second_{0U};
};

static_assert(CompassBearing::from_decidegrees(3500).wind_16() == CompassWind16::N);
static_assert(CompassBearing::from_decidegrees(450).wind_16() == CompassWind16::NE);
static_assert(CompassBearing::from_decidegrees(3500)
                  .relative_course_delta_decidegrees(CompassBearing::from_decidegrees(100)) == 200);
static_assert(GroundSpeed::from_mm_per_second(10'000U).kilometers_per_hour_tenths() == 360U);

}  // namespace gbx::api::navigation
