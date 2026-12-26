/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNavigation
 * File:   MapProjection.hpp
 *
 * Layer 2 GNSS positioning, GPX tracks, projections, and map-tile API header for map projection.
 * Primary types: VisibleTileGrid, WebMercatorProjection, MapViewport.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>

#include "gbx/Api/Graphics/Point.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Size.hpp"
#include "gbx/Api/Navigation/GeoBoundingBox.hpp"
#include "gbx/Api/Navigation/GeoCoordinate.hpp"
#include "gbx/Api/Navigation/TileCoordinate.hpp"
#include "gbx/Foundation/Optional.hpp"

namespace gbx::api::navigation {

inline constexpr std::int32_t kWebMercatorMaxLatitudeE7 = 850'511'287;  // +/- 85.0511287 deg

namespace detail {

inline constexpr std::int64_t kLn2Q30 = 744'261'118LL;           // round(ln(2) * 2^30)
inline constexpr std::int64_t kPiQ30 = 3'373'259'426LL;          // round(pi * 2^30)
inline constexpr std::int64_t kFourPiQ30 = 13'493'037'705LL;     // round(4 * pi * 2^30)
inline constexpr std::uint64_t kSqrt2Q30 = 1'518'500'250ULL;     // round(sqrt(2) * 2^30)

// Pure `constexpr` natural logarithm `ln(value_q30 / 2^30)` returned in signed Q30.
[[nodiscard]] constexpr std::int64_t ln_q30(std::uint64_t value_q30) noexcept {
  if (value_q30 == 0ULL) {
    return -(64LL * kLn2Q30);
  }
  std::int64_t exp2 = 0LL;
  std::uint64_t m = value_q30;
  while (m >= (2ULL << 30U)) {
    m >>= 1U;
    ++exp2;
  }
  while (m < (1ULL << 30U)) {
    m <<= 1U;
    --exp2;
  }
  if (m >= kSqrt2Q30) {
    m >>= 1U;
    ++exp2;
  }

  // `m / 2^30` is in `[sqrt(2)/2, sqrt(2))`, so `|t| = |(m - 1)/(m + 1)| <= 0.171573`.
  const std::int64_t num = static_cast<std::int64_t>(m) - kQ30One;
  const std::int64_t den = static_cast<std::int64_t>(m) + kQ30One;
  const std::int64_t t_q30 = (num * kQ30One) / den;
  const std::int64_t t2 = mul_q30(t_q30, t_q30);
  const std::int64_t t3 = mul_q30(t2, t_q30);
  const std::int64_t t5 = mul_q30(t3, t2);
  const std::int64_t t7 = mul_q30(t5, t2);

  const std::int64_t ln_m_q30 = 2LL * (t_q30 + (t3 / 3LL) + (t5 / 5LL) + (t7 / 7LL));
  return (exp2 * kLn2Q30) + ln_m_q30;
}

// Pure `constexpr` exponential `exp(x_q30 / 2^30)` returned in Q24 (`1.0 = 2^24`) for `0 <= x <= pi`.
[[nodiscard]] constexpr std::int64_t exp_nonneg_to_q24(std::int64_t x_q30) noexcept {
  if (x_q30 <= 0LL) {
    return 1LL << 24U;
  }
  std::int64_t k = (x_q30 + (kLn2Q30 / 2LL)) / kLn2Q30;
  if (k > 6LL) {
    k = 6LL;
  }
  const std::int64_t r = x_q30 - (k * kLn2Q30);  // |r| <= ln(2)/2 ~ 0.3466
  const std::int64_t r2 = mul_q30(r, r);
  const std::int64_t r3 = mul_q30(r2, r);
  const std::int64_t r4 = mul_q30(r3, r);
  const std::int64_t r5 = mul_q30(r4, r);
  const std::int64_t r6 = mul_q30(r5, r);
  const std::int64_t r7 = mul_q30(r6, r);

  const std::int64_t exp_r_q30 = kQ30One + r + (r2 / 2LL) + (r3 / 6LL) + (r4 / 24LL) +
                                 (r5 / 120LL) + (r6 / 720LL) + (r7 / 5040LL);
  const auto shift_right = static_cast<unsigned>(6LL - k);
  return (exp_r_q30 + (1LL << (shift_right - 1U))) >> shift_right;
}

}  // namespace detail

// Range of visible 256x256 slippy-map tiles intersecting the active 320x240 screen viewport.
struct VisibleTileGrid {
  std::uint8_t zoom{0U};
  std::int32_t first_unwrapped_tile_x{0};
  std::int32_t last_unwrapped_tile_x{0};
  std::int32_t first_tile_y{0};
  std::int32_t last_tile_y{0};
  graphics::Point first_tile_screen_origin{};  // Screen pixel `(x, y)` of `(first_tile_x, first_tile_y)`
};

// Pure deterministic integer Web Mercator (EPSG:3857) projection functions (`GeoCoordinate <->
// GlobalMapPixel / TileCoordinate + SubTilePixelOffset`) without floating-point `libm`.
class WebMercatorProjection {
 public:
  WebMercatorProjection() = delete;

  [[nodiscard]] static constexpr std::int32_t clamp_mercator_latitude_e7(
      std::int32_t lat_e7) noexcept {
    if (lat_e7 > kWebMercatorMaxLatitudeE7) {
      return kWebMercatorMaxLatitudeE7;
    }
    if (lat_e7 < -kWebMercatorMaxLatitudeE7) {
      return -kWebMercatorMaxLatitudeE7;
    }
    return lat_e7;
  }

  [[nodiscard]] static constexpr std::int32_t normalize_longitude_e7(
      std::int64_t raw_lon_e7) noexcept {
    constexpr std::int64_t kFullSpanE7 = 3'600'000'000LL;
    constexpr std::int64_t kHalfSpanE7 = 1'800'000'000LL;
    std::int64_t shifted = (raw_lon_e7 + kHalfSpanE7) % kFullSpanE7;
    if (shifted < 0LL) {
      shifted += kFullSpanE7;
    }
    return static_cast<std::int32_t>(shifted - kHalfSpanE7);
  }

  // Projects `GeoCoordinate` into global pixel space `[0, 256 * 2^zoom)` at `zoom` (`0..18`).
  [[nodiscard]] static constexpr GlobalMapPixel geo_to_global_pixel(
      const GeoCoordinate& coord, std::uint8_t zoom) noexcept {
    const std::uint8_t clamped_z = (zoom <= kMaxMapZoomLevel) ? zoom : kMaxMapZoomLevel;
    const auto world_px = static_cast<std::uint64_t>(GlobalMapPixel::world_size_pixels(clamped_z));

    const std::int32_t lon_e7 = normalize_longitude_e7(coord.longitude_e7);
    const auto lon_offset = static_cast<std::uint64_t>(
        static_cast<std::int64_t>(lon_e7) + 1'800'000'000LL);
    std::uint64_t px_x = (lon_offset * world_px) / 3'600'000'000ULL;
    if (px_x >= world_px) {
      px_x = world_px - 1ULL;
    }

    const std::int32_t lat_e7 = clamp_mercator_latitude_e7(coord.latitude_e7);
    const std::int64_t sin_lat_q30 = detail::sin_e7_q30(lat_e7);
    const auto num_q60 =
        static_cast<std::uint64_t>(detail::kQ30One + sin_lat_q30) << 30U;
    const auto den_q30 =
        static_cast<std::uint64_t>(detail::kQ30One - sin_lat_q30);
    const std::uint64_t ratio_q30 = (num_q60 + (den_q30 / 2ULL)) / den_q30;
    const std::int64_t ln_ratio_q30 = detail::ln_q30(ratio_q30);

    // `y_norm_q30 = 0.5 * 2^30 - (ln((1 + sin)/(1 - sin)) / (4 * pi)) * 2^30`.
    const std::int64_t mercator_offset_q30 =
        (ln_ratio_q30 * detail::kQ30One) / detail::kFourPiQ30;
    std::int64_t y_norm_q30 = (detail::kQ30One / 2LL) - mercator_offset_q30;
    if (y_norm_q30 < 0LL) {
      y_norm_q30 = 0LL;
    } else if (y_norm_q30 >= detail::kQ30One) {
      y_norm_q30 = detail::kQ30One - 1LL;
    }

    std::uint64_t px_y = (static_cast<std::uint64_t>(y_norm_q30) * world_px) >> 30U;
    if (px_y >= world_px) {
      px_y = world_px - 1ULL;
    }
    return GlobalMapPixel{
        clamped_z,
        static_cast<std::uint32_t>(px_x),
        static_cast<std::uint32_t>(px_y),
    };
  }

  // Inverse Web Mercator projection from `GlobalMapPixel` back to `GeoCoordinate`.
  [[nodiscard]] static constexpr GeoCoordinate global_pixel_to_geo(
      GlobalMapPixel global_px) noexcept {
    const std::uint8_t clamped_z =
        (global_px.zoom <= kMaxMapZoomLevel) ? global_px.zoom : kMaxMapZoomLevel;
    const auto world_px = static_cast<std::int64_t>(GlobalMapPixel::world_size_pixels(clamped_z));

    const std::int64_t clamped_x =
        (global_px.pixel_x < static_cast<std::uint32_t>(world_px))
            ? static_cast<std::int64_t>(global_px.pixel_x)
            : (world_px - 1LL);
    const std::int64_t clamped_y =
        (global_px.pixel_y < static_cast<std::uint32_t>(world_px))
            ? static_cast<std::int64_t>(global_px.pixel_y)
            : (world_px - 1LL);

    const std::int64_t lon_e7 =
        ((clamped_x * 3'600'000'000LL + (world_px / 2LL)) / world_px) - 1'800'000'000LL;

    // `w_q30 = pi * (1 - 2 * y / world_px)`.
    const std::int64_t signed_num = world_px - (2LL * clamped_y);
    const bool north_hemisphere = (signed_num >= 0LL);
    const std::int64_t abs_num = north_hemisphere ? signed_num : -signed_num;
    const std::int64_t abs_w_q30 = (abs_num * detail::kPiQ30) / world_px;

    const std::int64_t exp_w_q24 = detail::exp_nonneg_to_q24(abs_w_q30);
    const std::int64_t atan_e7 = detail::cordic_atan2_e7(exp_w_q24, 1LL << 24U);
    std::int64_t abs_lat_e7 = (2LL * atan_e7) - 900'000'000LL;
    if (abs_lat_e7 < 0LL) {
      abs_lat_e7 = 0LL;
    } else if (abs_lat_e7 > kWebMercatorMaxLatitudeE7) {
      abs_lat_e7 = kWebMercatorMaxLatitudeE7;
    }
    const auto final_lat_e7 =
        static_cast<std::int32_t>(north_hemisphere ? abs_lat_e7 : -abs_lat_e7);
    return GeoCoordinate::from_e7(final_lat_e7, normalize_longitude_e7(lon_e7));
  }

  // Ground resolution in millimeters per screen pixel at `(latitude_e7, zoom)`:
  // `res = (2 * pi * R_earth * cos(lat)) / (256 * 2^zoom)`.
  [[nodiscard]] static constexpr std::uint64_t ground_resolution_mm_per_pixel(
      std::int32_t latitude_e7, std::uint8_t zoom) noexcept {
    constexpr std::uint64_t kEarthEquatorialCircumferenceMm = 40'075'016'686ULL;
    const std::uint8_t z = (zoom <= kMaxMapZoomLevel) ? zoom : kMaxMapZoomLevel;
    const std::int64_t cos_q30 = detail::cos_e7_q30(clamp_mercator_latitude_e7(latitude_e7));
    if (cos_q30 <= 0LL) {
      return 0ULL;
    }
    const std::uint64_t lat_circumference_mm =
        (kEarthEquatorialCircumferenceMm * static_cast<std::uint64_t>(cos_q30)) >> 30U;
    return lat_circumference_mm >> (8U + z);
  }
};

// Interactive viewport mapping Web Mercator coordinates onto the T-Deck Plus `320x240` screen
// (or a custom sub-rectangle inside the UI chrome).
class MapViewport {
 public:
  constexpr MapViewport() noexcept = default;

  constexpr MapViewport(const GeoCoordinate& center_coord, std::uint8_t initial_zoom,
                        graphics::Rectangle viewport_screen_rect =
                            graphics::Rectangle::full_tdeck_screen()) noexcept
      : screen_rect_(viewport_screen_rect),
        zoom_((initial_zoom <= kMaxMapZoomLevel) ? initial_zoom : kMaxMapZoomLevel) {
    set_center(center_coord);
  }

  constexpr void set_center(const GeoCoordinate& center_coord) noexcept {
    center_ = GeoCoordinate::from_e7(
        WebMercatorProjection::clamp_mercator_latitude_e7(center_coord.latitude_e7),
        WebMercatorProjection::normalize_longitude_e7(center_coord.longitude_e7),
        center_coord.altitude_mm, center_coord.has_altitude);
    center_global_px_ = WebMercatorProjection::geo_to_global_pixel(center_, zoom_);
  }

  constexpr void set_screen_rectangle(graphics::Rectangle rect) noexcept { screen_rect_ = rect; }

  constexpr void set_zoom(std::uint8_t new_zoom) noexcept {
    zoom_ = (new_zoom <= kMaxMapZoomLevel) ? new_zoom : kMaxMapZoomLevel;
    center_global_px_ = WebMercatorProjection::geo_to_global_pixel(center_, zoom_);
  }

  [[nodiscard]] constexpr bool zoom_in() noexcept {
    if (zoom_ >= kMaxMapZoomLevel) {
      return false;
    }
    set_zoom(static_cast<std::uint8_t>(zoom_ + 1U));
    return true;
  }

  [[nodiscard]] constexpr bool zoom_out() noexcept {
    if (zoom_ <= kMinMapZoomLevel) {
      return false;
    }
    set_zoom(static_cast<std::uint8_t>(zoom_ - 1U));
    return true;
  }

  // Zooms while keeping the geographic location under `anchor_screen_point` stationary on screen.
  constexpr void set_zoom_anchored(std::uint8_t new_zoom,
                                   graphics::Point anchor_screen_point) noexcept {
    const GeoCoordinate anchor_geo = screen_to_geo(anchor_screen_point);
    set_zoom(new_zoom);
    const graphics::Point screen_center = screen_rect_.center();
    const std::int32_t offset_from_center_x =
        static_cast<std::int32_t>(anchor_screen_point.x) - static_cast<std::int32_t>(screen_center.x);
    const std::int32_t offset_from_center_y =
        static_cast<std::int32_t>(anchor_screen_point.y) - static_cast<std::int32_t>(screen_center.y);
    const GlobalMapPixel anchor_new_px =
        WebMercatorProjection::geo_to_global_pixel(anchor_geo, zoom_);
    pan_global_center_to(
        static_cast<std::int64_t>(anchor_new_px.pixel_x) - offset_from_center_x,
        static_cast<std::int64_t>(anchor_new_px.pixel_y) - offset_from_center_y);
  }

  // Pans the viewport by `(delta_screen_x, delta_screen_y)` pixels (trackball / touch drag).
  constexpr void pan_by_pixels(std::int32_t delta_screen_x,
                               std::int32_t delta_screen_y) noexcept {
    pan_global_center_to(
        static_cast<std::int64_t>(center_global_px_.pixel_x) + delta_screen_x,
        static_cast<std::int64_t>(center_global_px_.pixel_y) + delta_screen_y);
  }

  [[nodiscard]] constexpr const GeoCoordinate& center() const noexcept { return center_; }
  [[nodiscard]] constexpr std::uint8_t zoom() const noexcept { return zoom_; }
  [[nodiscard]] constexpr const graphics::Rectangle& screen_rectangle() const noexcept {
    return screen_rect_;
  }
  [[nodiscard]] constexpr GlobalMapPixel center_global_pixel() const noexcept {
    return center_global_px_;
  }

  // Projects `coord` onto 320x240 screen coordinates (shortest horizontal wrap around world).
  // Returns `kNullOpt` only if the point is more than `32767` pixels off-screen.
  [[nodiscard]] foundation::Optional<graphics::Point> geo_to_screen(
      const GeoCoordinate& coord) const noexcept {
    if (!coord.is_valid() || screen_rect_.is_empty()) {
      return foundation::kNullOpt;
    }
    const GlobalMapPixel target_px = WebMercatorProjection::geo_to_global_pixel(coord, zoom_);
    const auto world_px = static_cast<std::int64_t>(GlobalMapPixel::world_size_pixels(zoom_));

    std::int64_t dx = static_cast<std::int64_t>(target_px.pixel_x) -
                      static_cast<std::int64_t>(center_global_px_.pixel_x);
    if (dx > (world_px / 2LL)) {
      dx -= world_px;
    } else if (dx < -(world_px / 2LL)) {
      dx += world_px;
    }
    const std::int64_t dy = static_cast<std::int64_t>(target_px.pixel_y) -
                            static_cast<std::int64_t>(center_global_px_.pixel_y);

    const graphics::Point c = screen_rect_.center();
    const std::int64_t sx = static_cast<std::int64_t>(c.x) + dx;
    const std::int64_t sy = static_cast<std::int64_t>(c.y) + dy;
    if (sx < -32000LL || sx > 32000LL || sy < -32000LL || sy > 32000LL) {
      return foundation::kNullOpt;
    }
    return graphics::Point{static_cast<std::int16_t>(sx), static_cast<std::int16_t>(sy)};
  }

  // Unprojects a `320x240` screen pixel `(x, y)` back into a WGS84 `GeoCoordinate`.
  [[nodiscard]] constexpr GeoCoordinate screen_to_geo(
      graphics::Point screen_point) const noexcept {
    const graphics::Point c = screen_rect_.center();
    const std::int64_t dx =
        static_cast<std::int64_t>(screen_point.x) - static_cast<std::int64_t>(c.x);
    const std::int64_t dy =
        static_cast<std::int64_t>(screen_point.y) - static_cast<std::int64_t>(c.y);

    const auto world_px = static_cast<std::int64_t>(GlobalMapPixel::world_size_pixels(zoom_));
    std::int64_t gx = (static_cast<std::int64_t>(center_global_px_.pixel_x) + dx) % world_px;
    if (gx < 0LL) {
      gx += world_px;
    }
    std::int64_t gy = static_cast<std::int64_t>(center_global_px_.pixel_y) + dy;
    if (gy < 0LL) {
      gy = 0LL;
    } else if (gy >= world_px) {
      gy = world_px - 1LL;
    }
    return WebMercatorProjection::global_pixel_to_geo(GlobalMapPixel{
        zoom_,
        static_cast<std::uint32_t>(gx),
        static_cast<std::uint32_t>(gy),
    });
  }

  // Computes the grid of `256x256` tiles covering `screen_rect_` and their pixel blit origin.
  [[nodiscard]] constexpr VisibleTileGrid visible_tile_grid() const noexcept {
    const graphics::Point c = screen_rect_.center();
    const std::int64_t half_left = static_cast<std::int64_t>(c.x) - screen_rect_.left();
    const std::int64_t half_top = static_cast<std::int64_t>(c.y) - screen_rect_.top();
    const std::int64_t half_right = (screen_rect_.right() - 1) - static_cast<std::int64_t>(c.x);
    const std::int64_t half_bottom = (screen_rect_.bottom() - 1) - static_cast<std::int64_t>(c.y);

    const std::int64_t min_gx = static_cast<std::int64_t>(center_global_px_.pixel_x) - half_left;
    const std::int64_t max_gx = static_cast<std::int64_t>(center_global_px_.pixel_x) + half_right;
    const auto world_px = static_cast<std::int64_t>(GlobalMapPixel::world_size_pixels(zoom_));

    std::int64_t min_gy = static_cast<std::int64_t>(center_global_px_.pixel_y) - half_top;
    std::int64_t max_gy = static_cast<std::int64_t>(center_global_px_.pixel_y) + half_bottom;
    if (min_gy < 0LL) min_gy = 0LL;
    if (max_gy < 0LL) max_gy = 0LL;
    if (min_gy >= world_px) min_gy = world_px - 1LL;
    if (max_gy >= world_px) max_gy = world_px - 1LL;

    const auto floor_div_256 = [](std::int64_t v) constexpr noexcept -> std::int32_t {
      return static_cast<std::int32_t>((v >= 0LL) ? (v >> 8U) : -(((-v) + 255LL) >> 8U));
    };

    const std::int32_t tx0 = floor_div_256(min_gx);
    const std::int32_t tx1 = floor_div_256(max_gx);
    const std::int32_t ty0 = static_cast<std::int32_t>(min_gy >> 8U);
    const std::int32_t ty1 = static_cast<std::int32_t>(max_gy >> 8U);

    const std::int64_t tile0_gx = static_cast<std::int64_t>(tx0) * 256LL;
    const std::int64_t tile0_gy = static_cast<std::int64_t>(ty0) * 256LL;
    const auto screen_ox = graphics::Point::saturate_i16(
        static_cast<std::int32_t>(screen_rect_.left() + (tile0_gx - min_gx)));
    const auto screen_oy = graphics::Point::saturate_i16(
        static_cast<std::int32_t>(screen_rect_.top() + (tile0_gy - min_gy)));

    return VisibleTileGrid{
        zoom_,
        tx0,
        tx1,
        ty0,
        ty1,
        graphics::Point{screen_ox, screen_oy},
    };
  }

  // Computes the visible WGS84 bounding box. When the viewport's horizontal pixel span covers or
  // exceeds the entire Web Mercator world circumference (`screen_rect_.width >= 256 * 2^zoom_`,
  // e.g. `320 >= 256` at zoom 0 on T-Deck Plus), returns full `[-180°, +180°]` longitude coverage
  // instead of modulo-wrapping the edges into an inverted antimeridian sliver.
  [[nodiscard]] constexpr GeoBoundingBox visible_geo_bounds() const noexcept {
    if (screen_rect_.is_empty()) {
      return GeoBoundingBox::empty();
    }
    const auto world_px = static_cast<std::int64_t>(GlobalMapPixel::world_size_pixels(zoom_));
    const graphics::Point c = screen_rect_.center();
    const std::int64_t top_gy =
        static_cast<std::int64_t>(center_global_px_.pixel_y) +
        (static_cast<std::int64_t>(screen_rect_.top()) - static_cast<std::int64_t>(c.y));
    const std::int64_t bottom_gy =
        static_cast<std::int64_t>(center_global_px_.pixel_y) +
        (static_cast<std::int64_t>(screen_rect_.bottom() - 1) - static_cast<std::int64_t>(c.y));

    const GeoCoordinate nw =
        screen_to_geo(graphics::Point{screen_rect_.x, screen_rect_.y});
    const GeoCoordinate se = screen_to_geo(graphics::Point{
        graphics::Point::saturate_i16(screen_rect_.right() - 1),
        graphics::Point::saturate_i16(screen_rect_.bottom() - 1),
    });

    std::int32_t north_lat_e7 = (top_gy <= 0LL) ? kWebMercatorMaxLatitudeE7 : nw.latitude_e7;
    std::int32_t south_lat_e7 =
        (bottom_gy >= (world_px - 1LL)) ? -kWebMercatorMaxLatitudeE7 : se.latitude_e7;
    if (center_.latitude_e7 > north_lat_e7) {
      north_lat_e7 = center_.latitude_e7;
    }
    if (center_.latitude_e7 < south_lat_e7) {
      south_lat_e7 = center_.latitude_e7;
    }

    if (static_cast<std::int64_t>(screen_rect_.width) >= world_px) {
      return GeoBoundingBox::from_corners(
          GeoCoordinate::from_e7(south_lat_e7, GeoCoordinate::kMinLongitudeE7),
          GeoCoordinate::from_e7(north_lat_e7, GeoCoordinate::kMaxLongitudeE7));
    }

    GeoBoundingBox bounds = GeoBoundingBox::from_corners(
        GeoCoordinate::from_e7(south_lat_e7, nw.longitude_e7),
        GeoCoordinate::from_e7(north_lat_e7, se.longitude_e7));
    if (!bounds.contains(center_)) {
      bounds.expand_to_include(center_);
    }
    return bounds;
  }

  [[nodiscard]] constexpr std::uint64_t ground_resolution_mm_per_pixel() const noexcept {
    return WebMercatorProjection::ground_resolution_mm_per_pixel(center_.latitude_e7, zoom_);
  }

 private:
  constexpr void pan_global_center_to(std::int64_t new_gx, std::int64_t new_gy) noexcept {
    const auto world_px = static_cast<std::int64_t>(GlobalMapPixel::world_size_pixels(zoom_));
    std::int64_t wrapped_x = new_gx % world_px;
    if (wrapped_x < 0LL) {
      wrapped_x += world_px;
    }
    std::int64_t clamped_y = new_gy;
    if (clamped_y < 0LL) {
      clamped_y = 0LL;
    } else if (clamped_y >= world_px) {
      clamped_y = world_px - 1LL;
    }
    center_global_px_ = GlobalMapPixel{
        zoom_,
        static_cast<std::uint32_t>(wrapped_x),
        static_cast<std::uint32_t>(clamped_y),
    };
    center_ = WebMercatorProjection::global_pixel_to_geo(center_global_px_);
  }

  GeoCoordinate center_{};
  GlobalMapPixel center_global_px_{};
  graphics::Rectangle screen_rect_{graphics::Rectangle::full_tdeck_screen()};
  std::uint8_t zoom_{12U};
};

// Equator & Prime Meridian `(0, 0)` at zoom 0 projects directly to tile `(0, 0)` center `(128, 128)`.
static_assert(WebMercatorProjection::geo_to_global_pixel(GeoCoordinate::from_e7(0, 0), 0U) ==
              GlobalMapPixel{0U, 128U, 128U});
// Moscow `(55.755800, 37.617300)` at zoom 10 projects to standard OSM slippy tile `(619, 320)`.
static_assert(WebMercatorProjection::geo_to_global_pixel(
                  GeoCoordinate::from_e7(557'558'000, 376'173'000), 10U)
                  .tile() == TileCoordinate{10U, 619U, 320U});
// Zoom 0 on the 320x240 T-Deck Plus screen (`320 px >= 256 px` world width) covers full `[-180°, +180°]`
// longitude and includes `viewport.center()`, while zoom 2 straddling `+179°` crosses antimeridian cleanly.
static_assert([]() constexpr {
  const MapViewport vp_z0{GeoCoordinate::from_e7(0, 0), 0U};
  const GeoBoundingBox b0 = vp_z0.visible_geo_bounds();
  if (b0.west_longitude_e7() != GeoCoordinate::kMinLongitudeE7 ||
      b0.east_longitude_e7() != GeoCoordinate::kMaxLongitudeE7 ||
      b0.crosses_antimeridian() || !b0.contains(vp_z0.center()) ||
      !b0.contains(GeoCoordinate::from_e7(0, 376'173'000)) ||
      !b0.contains(GeoCoordinate::from_e7(0, -1'220'000'000))) {
    return false;
  }

  const MapViewport vp_south{GeoCoordinate::from_e7(-850'511'287, 376'173'000), 0U};
  if (!vp_south.visible_geo_bounds().contains(vp_south.center())) {
    return false;
  }

  const MapViewport vp_pacific{GeoCoordinate::from_e7(0, 1'790'000'000), 2U};
  const GeoBoundingBox bp = vp_pacific.visible_geo_bounds();
  return bp.crosses_antimeridian() && bp.contains(vp_pacific.center()) &&
         !bp.contains(GeoCoordinate::from_e7(0, 0));
}());

}  // namespace gbx::api::navigation
