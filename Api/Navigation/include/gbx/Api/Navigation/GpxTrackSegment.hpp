/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNavigation
 * File:   GpxTrackSegment.hpp
 *
 * Layer 2 GNSS positioning, GPX tracks, projections, and map-tile API header for gpx track segment.
 * Primary types: GpxTrackPoint, TrackAccumulatedStats, GpxTrackSegment.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Api/Navigation/GeoBoundingBox.hpp"
#include "gbx/Api/Navigation/GeoCoordinate.hpp"
#include "gbx/Api/Navigation/GnssFix.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::navigation {

// Recorded outdoor hike / expedition track vertex inside a `<trkseg>`.
struct GpxTrackPoint {
  GeoCoordinate coordinate{};
  system::UtcTimestamp utc_timestamp{};
  std::uint32_t speed_mm_s{0U};
  std::uint16_t hdop_hundredths{0U};

  [[nodiscard]] static constexpr GpxTrackPoint from_gnss_fix(const GnssFix& fix) noexcept {
    return GpxTrackPoint{
        fix.coordinate,
        fix.utc_timestamp,
        fix.ground_speed_mm_s,
        fix.hdop_hundredths,
    };
  }
};

struct TrackAccumulatedStats {
  std::uint32_t point_count{0U};
  std::uint64_t total_distance_meters{0ULL};
  std::uint64_t total_ascent_millimeters{0ULL};
  std::uint64_t total_descent_millimeters{0ULL};
  std::int32_t min_altitude_mm{0};
  std::int32_t max_altitude_mm{0};
  bool has_altitude_extrema{false};
  std::uint32_t max_speed_mm_s{0U};
  foundation::Duration elapsed_duration{};
  GeoBoundingBox bounding_box{};

  [[nodiscard]] constexpr std::uint32_t total_ascent_meters() const noexcept {
    return static_cast<std::uint32_t>((total_ascent_millimeters + 500ULL) / 1'000ULL);
  }

  [[nodiscard]] constexpr std::uint32_t total_descent_meters() const noexcept {
    return static_cast<std::uint32_t>((total_descent_millimeters + 500ULL) / 1'000ULL);
  }
};

// Streaming zero-heap distance, elevation-gain (with vertical hysteresis deadband to suppress
// GNSS altitude noise while stationary), speed, and bounding-box accumulator for a track segment.
class GpxTrackSegment {
 public:
  static constexpr std::size_t kInlineChunkPoints = 64U;
  static constexpr std::int32_t kDefaultElevationHysteresisMm = 3'000;  // 3.0 m vertical deadband

  constexpr explicit GpxTrackSegment(
      std::int32_t elevation_hysteresis_mm = kDefaultElevationHysteresisMm) noexcept
      : elevation_hysteresis_mm_(
            (elevation_hysteresis_mm > 0) ? elevation_hysteresis_mm : kDefaultElevationHysteresisMm) {
  }

  constexpr void reset() noexcept {
    stats_ = TrackAccumulatedStats{};
    recent_count_ = 0U;
    has_previous_point_ = false;
    has_elevation_anchor_ = false;
    elevation_anchor_mm_ = 0;
  }

  // Feeds a new track vertex into the cumulative statistics and appends it to the staging window
  // (if space remains before `clear_staged_chunk()` is flushed to SD by `GpxWriter`).
  constexpr void record_point(const GpxTrackPoint& point) noexcept {
    if (!point.coordinate.is_valid()) {
      return;
    }

    if (!has_previous_point_) {
      first_timestamp_ = point.utc_timestamp;
      previous_point_ = point;
      has_previous_point_ = true;
    } else {
      stats_.total_distance_meters +=
          previous_point_.coordinate.distance_meters_to(point.coordinate);
      if (point.utc_timestamp >= first_timestamp_) {
        stats_.elapsed_duration = point.utc_timestamp - first_timestamp_;
      }
      previous_point_ = point;
    }

    ++stats_.point_count;
    stats_.bounding_box.expand_to_include(point.coordinate);
    if (point.speed_mm_s > stats_.max_speed_mm_s) {
      stats_.max_speed_mm_s = point.speed_mm_s;
    }

    if (point.coordinate.has_altitude) {
      const std::int32_t alt = point.coordinate.altitude_mm;
      if (!stats_.has_altitude_extrema) {
        stats_.min_altitude_mm = alt;
        stats_.max_altitude_mm = alt;
        stats_.has_altitude_extrema = true;
      } else {
        if (alt < stats_.min_altitude_mm) stats_.min_altitude_mm = alt;
        if (alt > stats_.max_altitude_mm) stats_.max_altitude_mm = alt;
      }

      if (!has_elevation_anchor_) {
        elevation_anchor_mm_ = alt;
        has_elevation_anchor_ = true;
      } else {
        const std::int64_t delta =
            static_cast<std::int64_t>(alt) - static_cast<std::int64_t>(elevation_anchor_mm_);
        if (delta >= elevation_hysteresis_mm_) {
          stats_.total_ascent_millimeters += static_cast<std::uint64_t>(delta);
          elevation_anchor_mm_ = alt;
        } else if (-delta >= elevation_hysteresis_mm_) {
          stats_.total_descent_millimeters += static_cast<std::uint64_t>(-delta);
          elevation_anchor_mm_ = alt;
        }
      }
    }

    if (recent_count_ < kInlineChunkPoints) {
      staged_points_[recent_count_++] = point;
    }
  }

  constexpr void clear_staged_chunk() noexcept { recent_count_ = 0U; }

  [[nodiscard]] constexpr bool staged_chunk_full() const noexcept {
    return recent_count_ >= kInlineChunkPoints;
  }

  [[nodiscard]] std::span<const GpxTrackPoint> staged_points() const noexcept {
    const std::size_t n =
        (recent_count_ <= kInlineChunkPoints) ? recent_count_ : kInlineChunkPoints;
    return std::span<const GpxTrackPoint>{staged_points_.data(), n};
  }

  [[nodiscard]] constexpr const TrackAccumulatedStats& stats() const noexcept { return stats_; }

 private:
  std::int32_t elevation_hysteresis_mm_{kDefaultElevationHysteresisMm};
  TrackAccumulatedStats stats_{};
  system::UtcTimestamp first_timestamp_{};
  GpxTrackPoint previous_point_{};
  bool has_previous_point_{false};
  std::int32_t elevation_anchor_mm_{0};
  bool has_elevation_anchor_{false};
  std::array<GpxTrackPoint, kInlineChunkPoints> staged_points_{};
  std::size_t recent_count_{0U};
};

}  // namespace gbx::api::navigation
