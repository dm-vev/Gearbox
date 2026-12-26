/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNavigation
 * File:   GeoCoordinate.hpp
 *
 * Layer 2 GNSS positioning, GPX tracks, projections, and map-tile API header for geo coordinate.
 * Primary types: NavigationError, GeoCoordinate.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::navigation {

// Dedicated UserDefined error domain for `Api/Navigation` (`0x1180U`, `>= ErrorDomain::UserDefinedBase`),
// globally disjoint from all other `Api/*` custom error domains (`0x1040..0x10FF` and `Api/MeshRadio` `0x1170U`).
inline constexpr std::uint16_t kNavigationErrorDomain = 0x1180U;
inline constexpr std::uint16_t kNavigationErrorDomainId = kNavigationErrorDomain;

static_assert(kNavigationErrorDomain >=
              static_cast<std::uint16_t>(foundation::ErrorDomain::UserDefinedBase));
static_assert(kNavigationErrorDomain < 0x8000U);
static_assert(kNavigationErrorDomain != 0x1040U && kNavigationErrorDomain != 0x1050U &&
              kNavigationErrorDomain != 0x1060U && kNavigationErrorDomain != 0x1070U &&
              kNavigationErrorDomain != 0x1080U && kNavigationErrorDomain != 0x1090U &&
              kNavigationErrorDomain != 0x1170U);

enum class NavigationError : std::uint16_t {
  GnssHardwarePoweredOff = 1,
  NoValidFixAvailable = 2,
  PowerLeaseInactive = 3,
  InvalidCoordinateRange = 4,
  InvalidGeoUri = 5,
  InvalidGpxSyntax = 6,
  GpxNestingOverflow = 7,
  GpxWriterInvalidState = 8,
  ZoomLevelOutOfRange = 9,
  TileArchiveBadMagic = 10,
  TileArchiveCorrupted = 11,
  TileNotFound = 12,
};

[[nodiscard]] constexpr foundation::Status make_navigation_status(NavigationError code) noexcept {
  return foundation::Status{foundation::make_custom_status_code(
      kNavigationErrorDomain, static_cast<std::uint16_t>(code))};
}

namespace detail {

inline constexpr std::int64_t kQ30One = 1LL << 30;
inline constexpr std::int64_t kHalfPiQ30 = 1'686'629'713LL;  // round((pi / 2) * 2^30)
inline constexpr std::int64_t kDegToRadScaleQ30 = 18'740'330LL;

[[nodiscard]] constexpr std::int64_t mul_q30(std::int64_t a, std::int64_t b) noexcept {
  const bool neg = (a < 0) != (b < 0);
  const std::uint64_t ua =
      (a < 0) ? static_cast<std::uint64_t>(-(a + 1LL)) + 1ULL : static_cast<std::uint64_t>(a);
  const std::uint64_t ub =
      (b < 0) ? static_cast<std::uint64_t>(-(b + 1LL)) + 1ULL : static_cast<std::uint64_t>(b);
  const std::uint64_t prod = (ua * ub + (1ULL << 29U)) >> 30U;
  return neg ? -static_cast<std::int64_t>(prod) : static_cast<std::int64_t>(prod);
}

[[nodiscard]] constexpr std::uint64_t isqrt_u64(std::uint64_t value) noexcept {
  std::uint64_t remainder = value;
  std::uint64_t root = 0ULL;
  std::uint64_t bit = 1ULL << 62U;
  while (bit > remainder) {
    bit >>= 2U;
  }
  while (bit != 0ULL) {
    if (remainder >= root + bit) {
      remainder -= (root + bit);
      root = (root >> 1U) + bit;
    } else {
      root >>= 1U;
    }
    bit >>= 2U;
  }
  return root;
}

// Pure `constexpr` fixed-point `sin(angle_deg * 1e7)` in Q30 (`1.0 = 2^30`), zero libm dependency.
[[nodiscard]] constexpr std::int64_t sin_e7_q30(std::int64_t angle_e7) noexcept {
  constexpr std::int64_t kFullCircleE7 = 3'600'000'000LL;
  constexpr std::int64_t kHalfCircleE7 = 1'800'000'000LL;
  constexpr std::int64_t kQuarterCircleE7 = 900'000'000LL;

  std::int64_t norm = angle_e7 % kFullCircleE7;
  if (norm < 0) {
    norm += kFullCircleE7;
  }
  bool negative = false;
  if (norm >= kHalfCircleE7) {
    norm -= kHalfCircleE7;
    negative = true;
  }
  if (norm > kQuarterCircleE7) {
    norm = kHalfCircleE7 - norm;
  }
  if (norm == kQuarterCircleE7) {
    return negative ? -kQ30One : kQ30One;
  }

  // `x` in radians Q30 over `[0, pi/2)`.
  const std::int64_t x = (norm * kHalfPiQ30 + (kQuarterCircleE7 / 2LL)) / kQuarterCircleE7;
  const std::int64_t x2 = mul_q30(x, x);
  const std::int64_t x3 = mul_q30(x2, x);
  const std::int64_t x5 = mul_q30(x3, x2);
  const std::int64_t x7 = mul_q30(x5, x2);
  const std::int64_t x9 = mul_q30(x7, x2);
  const std::int64_t x11 = mul_q30(x9, x2);

  std::int64_t sum = x - (x3 / 6LL) + (x5 / 120LL) - (x7 / 5040LL) + (x9 / 362880LL) -
                     (x11 / 39916800LL);
  if (sum > kQ30One) {
    sum = kQ30One;
  } else if (sum < 0) {
    sum = 0;
  }
  return negative ? -sum : sum;
}

[[nodiscard]] constexpr std::int64_t cos_e7_q30(std::int64_t angle_e7) noexcept {
  return sin_e7_q30(900'000'000LL - angle_e7);
}

inline constexpr std::array<std::int64_t, 26> kCordicAtanTableE7 = {
    450'000'000LL, 265'650'512LL, 140'362'435LL, 71'250'163LL, 35'763'344LL, 17'899'106LL,
    8'951'737LL,   4'476'142LL,   2'238'105LL,   1'119'057LL, 559'529LL,    279'765LL,
    139'882LL,     69'941LL,      34'971LL,      17'485LL,    8'743LL,      4'371LL,
    2'186LL,       1'093LL,       546LL,         273LL,       137LL,        68LL,
    34LL,          17LL,
};

// 26-iteration `constexpr` integer CORDIC `atan2(y, x)` returning degrees * 1e7 in `[-180e7, +180e7]`.
[[nodiscard]] constexpr std::int64_t cordic_atan2_e7(std::int64_t y, std::int64_t x) noexcept {
  if (x == 0 && y == 0) {
    return 0LL;
  }
  if (y == 0) {
    return (x > 0) ? 0LL : 1'800'000'000LL;
  }
  if (x == 0) {
    return (y > 0) ? 900'000'000LL : -900'000'000LL;
  }

  const bool x_neg = (x < 0);
  const bool y_neg = (y < 0);
  std::uint64_t ux = x_neg ? static_cast<std::uint64_t>(-x) : static_cast<std::uint64_t>(x);
  std::uint64_t uy = y_neg ? static_cast<std::uint64_t>(-y) : static_cast<std::uint64_t>(y);

  // Normalize `(ux, uy)` into ~30-bit range so `cx + (cy >> i)` never overflows nor underflows.
  while ((ux | uy) > (1ULL << 32U)) {
    ux >>= 1U;
    uy >>= 1U;
  }
  while (((ux | uy) != 0ULL) && ((ux | uy) < (1ULL << 28U))) {
    ux <<= 1U;
    uy <<= 1U;
  }

  std::int64_t cx = static_cast<std::int64_t>(ux);
  std::int64_t cy = static_cast<std::int64_t>(uy);
  std::int64_t angle_acc = 0LL;

  for (std::size_t i = 0U; i < kCordicAtanTableE7.size(); ++i) {
    if (cy == 0) {
      break;
    }
    const std::int64_t dx = cy >> i;
    const std::int64_t dy = cx >> i;
    if (cy > 0) {
      cx += dx;
      cy -= dy;
      angle_acc += kCordicAtanTableE7[i];
    } else {
      cx -= dx;
      cy += dy;
      angle_acc -= kCordicAtanTableE7[i];
    }
  }

  if (angle_acc < 0LL) {
    angle_acc = 0LL;
  } else if (angle_acc > 900'000'000LL) {
    angle_acc = 900'000'000LL;
  }

  if (!x_neg && !y_neg) {
    return angle_acc;
  }
  if (x_neg && !y_neg) {
    return 1'800'000'000LL - angle_acc;
  }
  if (x_neg && y_neg) {
    return -(1'800'000'000LL - angle_acc);
  }
  return -angle_acc;
}

}  // namespace detail

// Fixed-point WGS84 geographic coordinate (`1e-7` degrees ~ 1.1 cm resolution, millimeter altitude)
// with pure deterministic integer Haversine distance, forward azimuth, and RFC 5870 `geo:` URI I/O.
struct GeoCoordinate {
  static constexpr std::int32_t kDegreesScaleE7 = 10'000'000;
  static constexpr std::int32_t kMinLatitudeE7 = -900'000'000;
  static constexpr std::int32_t kMaxLatitudeE7 = 900'000'000;
  static constexpr std::int32_t kMinLongitudeE7 = -1'800'000'000;
  static constexpr std::int32_t kMaxLongitudeE7 = 1'800'000'000;
  static constexpr std::uint64_t kEarthMeanRadiusMeters = 6'371'008ULL;

  std::int32_t latitude_e7{0};
  std::int32_t longitude_e7{0};
  std::int32_t altitude_mm{0};
  bool has_altitude{false};

  [[nodiscard]] static constexpr GeoCoordinate from_e7(
      std::int32_t lat_e7, std::int32_t lon_e7, std::int32_t alt_mm = 0,
      bool altitude_present = false) noexcept {
    return GeoCoordinate{lat_e7, lon_e7, alt_mm, altitude_present};
  }

  [[nodiscard]] constexpr bool is_valid() const noexcept {
    return latitude_e7 >= kMinLatitudeE7 && latitude_e7 <= kMaxLatitudeE7 &&
           longitude_e7 >= kMinLongitudeE7 && longitude_e7 <= kMaxLongitudeE7;
  }

  [[nodiscard]] constexpr bool is_non_zero() const noexcept {
    return is_valid() && (latitude_e7 != 0 || longitude_e7 != 0);
  }

  // Great-circle Haversine distance in meters using 64-bit Q30/Q60 fixed-point arithmetic.
  [[nodiscard]] constexpr std::uint64_t distance_meters_to(
      const GeoCoordinate& target) const noexcept {
    if (!is_valid() || !target.is_valid()) {
      return 0ULL;
    }
    const std::int64_t dlat_half_e7 =
        (static_cast<std::int64_t>(target.latitude_e7) - static_cast<std::int64_t>(latitude_e7)) /
        2LL;
    std::int64_t dlon_e7 =
        static_cast<std::int64_t>(target.longitude_e7) - static_cast<std::int64_t>(longitude_e7);
    if (dlon_e7 > 1'800'000'000LL) {
      dlon_e7 -= 3'600'000'000LL;
    } else if (dlon_e7 < -1'800'000'000LL) {
      dlon_e7 += 3'600'000'000LL;
    }
    const std::int64_t dlon_half_e7 = dlon_e7 / 2LL;

    const std::int64_t sin_dlat = detail::sin_e7_q30(dlat_half_e7);
    const std::int64_t sin_dlon = detail::sin_e7_q30(dlon_half_e7);
    const std::int64_t cos_lat1 = detail::cos_e7_q30(latitude_e7);
    const std::int64_t cos_lat2 = detail::cos_e7_q30(target.latitude_e7);
    const std::int64_t cos_prod = detail::mul_q30(cos_lat1, cos_lat2);

    const std::uint64_t term_lat_q60 = static_cast<std::uint64_t>(sin_dlat * sin_dlat);
    const std::uint64_t sin_dlon_sq_q30 =
        static_cast<std::uint64_t>(sin_dlon * sin_dlon) >> 30U;
    const std::uint64_t term_lon_q60 =
        (cos_prod > 0) ? (static_cast<std::uint64_t>(cos_prod) * sin_dlon_sq_q30) : 0ULL;

    constexpr std::uint64_t kQ60One = 1ULL << 60U;
    std::uint64_t a_q60 = term_lat_q60 + term_lon_q60;
    if (a_q60 > kQ60One) {
      a_q60 = kQ60One;
    }

    const auto sqrt_a_q30 = static_cast<std::int64_t>(detail::isqrt_u64(a_q60));
    const auto sqrt_one_minus_a_q30 =
        static_cast<std::int64_t>(detail::isqrt_u64(kQ60One - a_q60));
    const std::int64_t central_angle_e7 =
        2LL * detail::cordic_atan2_e7(sqrt_a_q30, sqrt_one_minus_a_q30);
    if (central_angle_e7 <= 0LL) {
      return 0ULL;
    }

    // `distance_m = R * central_angle_e7 * (pi / 180) / 1e7`.
    // `(pi / 180) * 2^32 = 74'961'320.53 -> 74'961'321ULL`.
    const std::uint64_t scaled =
        (static_cast<std::uint64_t>(central_angle_e7) * kEarthMeanRadiusMeters) / 10'000'000ULL;
    return (scaled * 74'961'321ULL + (1ULL << 31U)) >> 32U;
  }

  // Initial forward great-circle azimuth from `*this` to `target` in decidegrees (`0..3599`,
  // where `0` = True North, `900` = East 90.0 deg, `1800` = South, `2700` = West).
  [[nodiscard]] constexpr std::uint16_t initial_azimuth_decidegrees_to(
      const GeoCoordinate& target) const noexcept {
    if (!is_valid() || !target.is_valid() ||
        (latitude_e7 == target.latitude_e7 && longitude_e7 == target.longitude_e7)) {
      return 0U;
    }
    std::int64_t dlon_e7 =
        static_cast<std::int64_t>(target.longitude_e7) - static_cast<std::int64_t>(longitude_e7);
    if (dlon_e7 > 1'800'000'000LL) {
      dlon_e7 -= 3'600'000'000LL;
    } else if (dlon_e7 < -1'800'000'000LL) {
      dlon_e7 += 3'600'000'000LL;
    }

    const std::int64_t sin_lat1 = detail::sin_e7_q30(latitude_e7);
    const std::int64_t cos_lat1 = detail::cos_e7_q30(latitude_e7);
    const std::int64_t sin_lat2 = detail::sin_e7_q30(target.latitude_e7);
    const std::int64_t cos_lat2 = detail::cos_e7_q30(target.latitude_e7);
    const std::int64_t sin_dlon = detail::sin_e7_q30(dlon_e7);
    const std::int64_t cos_dlon = detail::cos_e7_q30(dlon_e7);

    const std::int64_t y_q30 = detail::mul_q30(sin_dlon, cos_lat2);
    const std::int64_t x_q30 = detail::mul_q30(cos_lat1, sin_lat2) -
                               detail::mul_q30(detail::mul_q30(sin_lat1, cos_lat2), cos_dlon);

    std::int64_t bearing_e7 = detail::cordic_atan2_e7(y_q30, x_q30);
    if (bearing_e7 < 0LL) {
      bearing_e7 += 3'600'000'000LL;
    }
    const std::uint64_t decideg =
        (static_cast<std::uint64_t>(bearing_e7) + 500'000ULL) / 1'000'000ULL;
    return static_cast<std::uint16_t>(decideg % 3600ULL);
  }

  // Parses RFC 5870 `geo:` URIs: `"geo:55.755800,37.617300"` or `"geo:55.755800,37.617300,156.2;u=5"`.
  [[nodiscard]] static foundation::Expected<GeoCoordinate> parse_geo_uri(
      std::string_view uri) noexcept {
    if (uri.size() < 7U) {
      return foundation::unexpected(make_navigation_status(NavigationError::InvalidGeoUri));
    }
    const bool prefix_ok =
        (uri.starts_with("geo:") || uri.starts_with("GEO:") || uri.starts_with("Geo:"));
    if (!prefix_ok) {
      return foundation::unexpected(make_navigation_status(NavigationError::InvalidGeoUri));
    }
    std::string_view body = uri.substr(4U);
    if (const std::size_t semi = body.find(';'); semi != std::string_view::npos) {
      body = body.substr(0U, semi);
    }

    const std::size_t first_comma = body.find(',');
    if (first_comma == std::string_view::npos) {
      return foundation::unexpected(make_navigation_status(NavigationError::InvalidGeoUri));
    }
    const std::string_view lat_sv = body.substr(0U, first_comma);
    const std::string_view rest = body.substr(first_comma + 1U);

    const std::size_t second_comma = rest.find(',');
    const std::string_view lon_sv =
        (second_comma == std::string_view::npos) ? rest : rest.substr(0U, second_comma);

    std::int64_t lat_val = 0LL;
    std::int64_t lon_val = 0LL;
    if (!parse_fixed_decimal(lat_sv, 7U, lat_val) || !parse_fixed_decimal(lon_sv, 7U, lon_val)) {
      return foundation::unexpected(make_navigation_status(NavigationError::InvalidGeoUri));
    }
    if (lat_val < kMinLatitudeE7 || lat_val > kMaxLatitudeE7 || lon_val < kMinLongitudeE7 ||
        lon_val > kMaxLongitudeE7) {
      return foundation::unexpected(
          make_navigation_status(NavigationError::InvalidCoordinateRange));
    }

    GeoCoordinate coord{};
    coord.latitude_e7 = static_cast<std::int32_t>(lat_val);
    coord.longitude_e7 = static_cast<std::int32_t>(lon_val);

    if (second_comma != std::string_view::npos) {
      const std::string_view alt_sv = rest.substr(second_comma + 1U);
      if (alt_sv.empty() || alt_sv.find(',') != std::string_view::npos) {
        return foundation::unexpected(make_navigation_status(NavigationError::InvalidGeoUri));
      }
      std::int64_t alt_mm_val = 0LL;
      if (!parse_fixed_decimal(alt_sv, 3U, alt_mm_val)) {
        return foundation::unexpected(make_navigation_status(NavigationError::InvalidGeoUri));
      }
      coord.altitude_mm = static_cast<std::int32_t>(alt_mm_val);
      coord.has_altitude = true;
    }
    return coord;
  }

  // Formats canonical RFC 5870 `geo:55.755800,37.617300` (with 6 decimal digits).
  [[nodiscard]] foundation::StaticString<64> format_geo_uri(
      bool include_altitude_if_present = false) const noexcept {
    foundation::StaticString<64> out{};
    (void)out.assign("geo:");
    append_e7_with_six_decimals(out, latitude_e7);
    (void)out.append_char(',');
    append_e7_with_six_decimals(out, longitude_e7);
    if (include_altitude_if_present && has_altitude) {
      (void)out.append_char(',');
      append_millimeters_as_meters(out, altitude_mm);
    }
    return out;
  }

  [[nodiscard]] constexpr bool operator==(const GeoCoordinate&) const noexcept = default;

  // Parses signed decimal string into scaled integer (`10^fractional_digits`) without `strtod`.
  [[nodiscard]] static constexpr bool parse_fixed_decimal(std::string_view text,
                                                          std::uint8_t fractional_digits,
                                                          std::int64_t& out_scaled) noexcept {
    if (text.empty()) {
      return false;
    }
    bool negative = false;
    std::size_t idx = 0U;
    if (text[0U] == '-') {
      negative = true;
      idx = 1U;
    } else if (text[0U] == '+') {
      idx = 1U;
    }
    if (idx >= text.size()) {
      return false;
    }

    std::uint64_t whole = 0ULL;
    bool saw_digit = false;
    while (idx < text.size() && text[idx] != '.') {
      const char ch = text[idx];
      if (ch < '0' || ch > '9') {
        return false;
      }
      saw_digit = true;
      whole = (whole * 10ULL) + static_cast<std::uint64_t>(ch - '0');
      if (whole > 10'000'000ULL) {
        return false;
      }
      ++idx;
    }

    std::uint64_t scale = 1ULL;
    for (std::uint8_t d = 0U; d < fractional_digits; ++d) {
      scale *= 10ULL;
    }

    std::uint64_t frac = 0ULL;
    std::uint8_t frac_seen = 0U;
    std::uint8_t round_digit = 0U;
    if (idx < text.size() && text[idx] == '.') {
      ++idx;
      while (idx < text.size()) {
        const char ch = text[idx];
        if (ch < '0' || ch > '9') {
          return false;
        }
        saw_digit = true;
        if (frac_seen < fractional_digits) {
          frac = (frac * 10ULL) + static_cast<std::uint64_t>(ch - '0');
          ++frac_seen;
        } else if (frac_seen == fractional_digits) {
          round_digit = static_cast<std::uint8_t>(ch - '0');
          ++frac_seen;
        }
        ++idx;
      }
    }
    if (!saw_digit) {
      return false;
    }
    while (frac_seen < fractional_digits) {
      frac *= 10ULL;
      ++frac_seen;
    }
    if (round_digit >= 5U) {
      ++frac;
    }

    const std::uint64_t combined = (whole * scale) + frac;
    out_scaled =
        negative ? -static_cast<std::int64_t>(combined) : static_cast<std::int64_t>(combined);
    return true;
  }

 private:
  template <std::size_t Cap>
  static void append_e7_with_six_decimals(foundation::StaticString<Cap>& dst,
                                          std::int32_t value_e7) noexcept {
    std::int64_t mag = value_e7;
    if (mag < 0) {
      (void)dst.append_char('-');
      mag = -mag;
    }
    // Round `1e-7` to `1e-6` (`6` decimal places).
    const std::uint64_t micro_deg = (static_cast<std::uint64_t>(mag) + 5ULL) / 10ULL;
    const std::uint64_t whole_deg = micro_deg / 1'000'000ULL;
    const std::uint64_t rem_micro = micro_deg % 1'000'000ULL;

    (void)dst.append_unsigned(whole_deg);
    (void)dst.append_char('.');
    std::uint64_t divisor = 100'000ULL;
    while (divisor > 0ULL) {
      const auto digit = static_cast<char>('0' + ((rem_micro / divisor) % 10ULL));
      (void)dst.append_char(digit);
      divisor /= 10ULL;
    }
  }

  template <std::size_t Cap>
  static void append_millimeters_as_meters(foundation::StaticString<Cap>& dst,
                                           std::int32_t alt_mm) noexcept {
    std::int64_t mag = alt_mm;
    if (mag < 0) {
      (void)dst.append_char('-');
      mag = -mag;
    }
    const std::uint64_t whole_m = static_cast<std::uint64_t>(mag) / 1'000ULL;
    const std::uint64_t tenths_m = (static_cast<std::uint64_t>(mag) % 1'000ULL + 50ULL) / 100ULL;
    if (tenths_m >= 10ULL) {
      (void)dst.append_unsigned(whole_m + 1ULL);
      (void)dst.append(".0");
      return;
    }
    (void)dst.append_unsigned(whole_m);
    (void)dst.append_char('.');
    (void)dst.append_char(static_cast<char>('0' + tenths_m));
  }
};

// Compile-time verification of fixed-point Haversine & forward azimuth:
// 1 degree along the equator (~111,195 m) due East (`90.0 deg = 900 decidegrees`).
static_assert(GeoCoordinate::from_e7(0, 0).distance_meters_to(
                  GeoCoordinate::from_e7(0, 10'000'000)) >= 111'180ULL &&
              GeoCoordinate::from_e7(0, 0).distance_meters_to(
                  GeoCoordinate::from_e7(0, 10'000'000)) <= 111'210ULL);
static_assert(GeoCoordinate::from_e7(0, 0).initial_azimuth_decidegrees_to(
                  GeoCoordinate::from_e7(0, 10'000'000)) == 900U);
// Moscow (55.755800, 37.617300) -> Saint Petersburg (59.934280, 30.335099): ~634 km, ~318 deg NW.
static_assert(GeoCoordinate::from_e7(557'558'000, 376'173'000)
                      .distance_meters_to(GeoCoordinate::from_e7(599'342'800, 303'350'990)) >=
                  633'000ULL &&
              GeoCoordinate::from_e7(557'558'000, 376'173'000)
                      .distance_meters_to(GeoCoordinate::from_e7(599'342'800, 303'350'990)) <=
                  636'000ULL);

}  // namespace gbx::api::navigation
