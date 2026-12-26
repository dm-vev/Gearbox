/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNavigation
 * File:   GnssFix.hpp
 *
 * Layer 2 GNSS positioning, GPX tracks, projections, and map-tile API header for gnss fix.
 * Primary types: FixQuality, GnssFix.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>
#include <string_view>

#include "gbx/Api/Navigation/CompassBearing.hpp"
#include "gbx/Api/Navigation/GeoCoordinate.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::navigation {

enum class FixQuality : std::uint8_t {
  NoFix = 0,
  Fix2D = 1,
  Fix3D = 2,
  DifferentialSbas = 3,
};

[[nodiscard]] constexpr std::string_view fix_quality_label(FixQuality quality) noexcept {
  switch (quality) {
    case FixQuality::NoFix: return "NoFix";
    case FixQuality::Fix2D: return "2D";
    case FixQuality::Fix3D: return "3D";
    case FixQuality::DifferentialSbas: return "3D+SBAS";
  }
  return "Unknown";
}

// Instantaneous navigation solution decoded from the T-Deck Plus internal u-blox GNSS receiver.
struct GnssFix {
  FixQuality quality{FixQuality::NoFix};
  GeoCoordinate coordinate{};
  std::uint32_t ground_speed_mm_s{0U};
  std::uint16_t heading_decidegrees{0U};       // 0..3599 (0.1 deg)
  std::uint32_t horizontal_accuracy_mm{0U};    // Estimated 1-sigma horizontal error in mm
  std::uint32_t vertical_accuracy_mm{0U};      // Estimated 1-sigma vertical error in mm
  std::uint16_t hdop_hundredths{9999U};        // e.g. 115 = HDOP 1.15
  std::uint16_t vdop_hundredths{9999U};        // e.g. 160 = VDOP 1.60
  std::uint8_t satellites_used{0U};
  std::uint8_t satellites_in_view{0U};
  system::UtcTimestamp utc_timestamp{};
  foundation::MonotonicTime sample_monotonic_time{};

  [[nodiscard]] constexpr bool has_position_fix() const noexcept {
    return quality != FixQuality::NoFix && coordinate.is_valid();
  }

  [[nodiscard]] constexpr bool has_3d_altitude() const noexcept {
    return (quality == FixQuality::Fix3D || quality == FixQuality::DifferentialSbas) &&
           coordinate.has_altitude;
  }

  [[nodiscard]] constexpr CompassBearing bearing() const noexcept {
    return CompassBearing::from_decidegrees(static_cast<std::int32_t>(heading_decidegrees));
  }

  [[nodiscard]] constexpr GroundSpeed speed() const noexcept {
    return GroundSpeed::from_mm_per_second(ground_speed_mm_s);
  }

  // True when suitable for clean GPX track point logging (`>= 4` satellites, `HDOP <= 3.00`).
  [[nodiscard]] constexpr bool is_track_recording_grade() const noexcept {
    return has_position_fix() && satellites_used >= 4U && hdop_hundredths <= 300U;
  }

  [[nodiscard]] constexpr foundation::Duration age_at(
      foundation::MonotonicTime now) const noexcept {
    if (now.nanoseconds() <= sample_monotonic_time.nanoseconds()) {
      return foundation::Duration::zero();
    }
    return now - sample_monotonic_time;
  }
};

}  // namespace gbx::api::navigation
