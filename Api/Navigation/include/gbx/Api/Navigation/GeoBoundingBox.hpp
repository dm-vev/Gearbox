/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNavigation
 * File:   GeoBoundingBox.hpp
 *
 * Layer 2 GNSS positioning, GPX tracks, projections, and map-tile API header for geo bounding box.
 * Primary types: GeoBoundingBox.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>

#include "gbx/Api/Navigation/GeoCoordinate.hpp"

namespace gbx::api::navigation {

// Geographic WGS84 bounding box (`south <= north`, antimeridian-aware `west`/`east` in `e7` deg).
class GeoBoundingBox {
 public:
  constexpr GeoBoundingBox() noexcept = default;

  [[nodiscard]] static constexpr GeoBoundingBox empty() noexcept { return GeoBoundingBox{}; }

  [[nodiscard]] static constexpr GeoBoundingBox from_single_point(
      const GeoCoordinate& point) noexcept {
    if (!point.is_valid()) {
      return GeoBoundingBox{};
    }
    GeoBoundingBox box{};
    box.south_lat_e7_ = point.latitude_e7;
    box.north_lat_e7_ = point.latitude_e7;
    box.west_lon_e7_ = point.longitude_e7;
    box.east_lon_e7_ = point.longitude_e7;
    box.initialized_ = true;
    return box;
  }

  [[nodiscard]] static constexpr GeoBoundingBox from_corners(
      const GeoCoordinate& south_west, const GeoCoordinate& north_east) noexcept {
    if (!south_west.is_valid() || !north_east.is_valid() ||
        south_west.latitude_e7 > north_east.latitude_e7) {
      return GeoBoundingBox{};
    }
    GeoBoundingBox box{};
    box.south_lat_e7_ = south_west.latitude_e7;
    box.north_lat_e7_ = north_east.latitude_e7;
    box.west_lon_e7_ = south_west.longitude_e7;
    box.east_lon_e7_ = north_east.longitude_e7;
    box.initialized_ = true;
    return box;
  }

  [[nodiscard]] constexpr bool is_initialized() const noexcept { return initialized_; }
  [[nodiscard]] constexpr bool is_empty() const noexcept { return !initialized_; }

  [[nodiscard]] constexpr std::int32_t south_latitude_e7() const noexcept { return south_lat_e7_; }
  [[nodiscard]] constexpr std::int32_t north_latitude_e7() const noexcept { return north_lat_e7_; }
  [[nodiscard]] constexpr std::int32_t west_longitude_e7() const noexcept { return west_lon_e7_; }
  [[nodiscard]] constexpr std::int32_t east_longitude_e7() const noexcept { return east_lon_e7_; }

  [[nodiscard]] constexpr GeoCoordinate south_west() const noexcept {
    return GeoCoordinate::from_e7(south_lat_e7_, west_lon_e7_);
  }

  [[nodiscard]] constexpr GeoCoordinate north_east() const noexcept {
    return GeoCoordinate::from_e7(north_lat_e7_, east_lon_e7_);
  }

  [[nodiscard]] constexpr bool crosses_antimeridian() const noexcept {
    return initialized_ && (west_lon_e7_ > east_lon_e7_);
  }

  [[nodiscard]] constexpr bool contains(const GeoCoordinate& point) const noexcept {
    if (!initialized_ || !point.is_valid()) {
      return false;
    }
    if (point.latitude_e7 < south_lat_e7_ || point.latitude_e7 > north_lat_e7_) {
      return false;
    }
    if (!crosses_antimeridian()) {
      return point.longitude_e7 >= west_lon_e7_ && point.longitude_e7 <= east_lon_e7_;
    }
    return point.longitude_e7 >= west_lon_e7_ || point.longitude_e7 <= east_lon_e7_;
  }

  constexpr void expand_to_include(const GeoCoordinate& point) noexcept {
    if (!point.is_valid()) {
      return;
    }
    if (!initialized_) {
      *this = from_single_point(point);
      return;
    }
    if (point.latitude_e7 < south_lat_e7_) {
      south_lat_e7_ = point.latitude_e7;
    }
    if (point.latitude_e7 > north_lat_e7_) {
      north_lat_e7_ = point.latitude_e7;
    }
    if (contains(GeoCoordinate::from_e7(south_lat_e7_, point.longitude_e7))) {
      return;
    }
    const std::uint64_t dist_extend_west =
        modular_lon_span(point.longitude_e7, west_lon_e7_);
    const std::uint64_t dist_extend_east =
        modular_lon_span(east_lon_e7_, point.longitude_e7);
    if (dist_extend_west < dist_extend_east) {
      west_lon_e7_ = point.longitude_e7;
    } else {
      east_lon_e7_ = point.longitude_e7;
    }
  }

  [[nodiscard]] constexpr bool intersects(const GeoBoundingBox& other) const noexcept {
    if (!initialized_ || !other.initialized_) {
      return false;
    }
    if (north_lat_e7_ < other.south_lat_e7_ || south_lat_e7_ > other.north_lat_e7_) {
      return false;
    }
    if (!crosses_antimeridian() && !other.crosses_antimeridian()) {
      return west_lon_e7_ <= other.east_lon_e7_ && east_lon_e7_ >= other.west_lon_e7_;
    }
    if (crosses_antimeridian() && other.crosses_antimeridian()) {
      return true;
    }
    const GeoBoundingBox& wrapped = crosses_antimeridian() ? *this : other;
    const GeoBoundingBox& regular = crosses_antimeridian() ? other : *this;
    return regular.east_lon_e7_ >= wrapped.west_lon_e7_ ||
           regular.west_lon_e7_ <= wrapped.east_lon_e7_;
  }

  [[nodiscard]] constexpr GeoCoordinate center() const noexcept {
    if (!initialized_) {
      return GeoCoordinate{};
    }
    const auto mid_lat = static_cast<std::int32_t>(
        (static_cast<std::int64_t>(south_lat_e7_) + static_cast<std::int64_t>(north_lat_e7_)) /
        2LL);
    if (!crosses_antimeridian()) {
      const auto mid_lon = static_cast<std::int32_t>(
          (static_cast<std::int64_t>(west_lon_e7_) + static_cast<std::int64_t>(east_lon_e7_)) /
          2LL);
      return GeoCoordinate::from_e7(mid_lat, mid_lon);
    }
    std::int64_t mid_lon = (static_cast<std::int64_t>(west_lon_e7_) +
                            static_cast<std::int64_t>(east_lon_e7_) + 3'600'000'000LL) /
                           2LL;
    if (mid_lon > GeoCoordinate::kMaxLongitudeE7) {
      mid_lon -= 3'600'000'000LL;
    }
    return GeoCoordinate::from_e7(mid_lat, static_cast<std::int32_t>(mid_lon));
  }

  [[nodiscard]] constexpr std::uint64_t latitude_span_e7() const noexcept {
    if (!initialized_) {
      return 0ULL;
    }
    return static_cast<std::uint64_t>(static_cast<std::int64_t>(north_lat_e7_) -
                                      static_cast<std::int64_t>(south_lat_e7_));
  }

  [[nodiscard]] constexpr std::uint64_t longitude_span_e7() const noexcept {
    if (!initialized_) {
      return 0ULL;
    }
    return modular_lon_span(west_lon_e7_, east_lon_e7_);
  }

  [[nodiscard]] constexpr bool operator==(const GeoBoundingBox&) const noexcept = default;

 private:
  [[nodiscard]] static constexpr std::uint64_t modular_lon_span(
      std::int32_t from_lon_e7, std::int32_t to_lon_e7) noexcept {
    std::int64_t diff = static_cast<std::int64_t>(to_lon_e7) - static_cast<std::int64_t>(from_lon_e7);
    if (diff < 0LL) {
      diff += 3'600'000'000LL;
    }
    return static_cast<std::uint64_t>(diff);
  }

  std::int32_t south_lat_e7_{0};
  std::int32_t west_lon_e7_{0};
  std::int32_t north_lat_e7_{0};
  std::int32_t east_lon_e7_{0};
  bool initialized_{false};
};

static_assert(GeoBoundingBox::from_corners(GeoCoordinate::from_e7(550'000'000, 370'000'000),
                                           GeoCoordinate::from_e7(560'000'000, 380'000'000))
                  .contains(GeoCoordinate::from_e7(557'558'000, 376'173'000)));

}  // namespace gbx::api::navigation
