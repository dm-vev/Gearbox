/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNavigation
 * File:   SatelliteSkyView.hpp
 *
 * Layer 2 GNSS positioning, GPX tracks, projections, and map-tile API header for satellite sky view.
 * Primary types: GnssConstellation, SatelliteObservation, SatelliteSkyView.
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
#include <string_view>

#include "gbx/Api/Graphics/Point.hpp"
#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/Navigation/GeoCoordinate.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::navigation {

enum class GnssConstellation : std::uint8_t {
  Gps = 0,
  Glonass = 1,
  Galileo = 2,
  BeiDou = 3,
};

[[nodiscard]] constexpr std::string_view constellation_short_tag(
    GnssConstellation constellation) noexcept {
  switch (constellation) {
    case GnssConstellation::Gps: return "GPS";
    case GnssConstellation::Glonass: return "GLO";
    case GnssConstellation::Galileo: return "GAL";
    case GnssConstellation::BeiDou: return "BDS";
  }
  return "UNK";
}

// Per-satellite diagnostic telemetry parsed from u-blox NAV-SAT / NMEA GSV sentences.
struct SatelliteObservation {
  std::uint16_t prn_number{0U};
  GnssConstellation constellation{GnssConstellation::Gps};
  std::int8_t elevation_degrees{-1};  // 0..90 deg above horizon (-1 = unknown)
  std::uint16_t azimuth_degrees{0U};  // 0..359 deg clockwise from True North
  std::uint8_t cn0_db_hz{0U};         // Carrier-to-Noise density SNR in dB-Hz (0..63)
  bool used_in_fix{false};
  bool ephemeris_valid{false};

  [[nodiscard]] constexpr bool has_sky_angles() const noexcept {
    return elevation_degrees >= 0 && elevation_degrees <= 90 && azimuth_degrees < 360U;
  }

  // Projects `(elevation 0..90°, azimuth 0..359°)` onto a polar skyplot widget centered at
  // `plot_center` with outer horizon radius `horizon_radius_px` (zenith 90° -> center, 0° -> rim).
  [[nodiscard]] foundation::Optional<graphics::Point> project_to_skyplot_pixel(
      graphics::Point plot_center, std::uint16_t horizon_radius_px) const noexcept {
    if (!has_sky_angles() || horizon_radius_px == 0U) {
      return foundation::kNullOpt;
    }
    const std::int64_t radial_px =
        (static_cast<std::int64_t>(90 - elevation_degrees) * horizon_radius_px + 45LL) / 90LL;
    const std::int64_t az_e7 =
        static_cast<std::int64_t>(azimuth_degrees) * GeoCoordinate::kDegreesScaleE7;
    const std::int64_t sin_az_q30 = detail::sin_e7_q30(az_e7);
    const std::int64_t cos_az_q30 = detail::cos_e7_q30(az_e7);

    // Screen +X is East (`+sin(az)`), screen -Y is North (`-cos(az)`).
    const auto dx = static_cast<std::int32_t>((radial_px * sin_az_q30) >> 30U);
    const auto dy = -static_cast<std::int32_t>((radial_px * cos_az_q30) >> 30U);
    return plot_center.translated(dx, dy);
  }

  [[nodiscard]] constexpr bool operator==(const SatelliteObservation&) const noexcept = default;
};

// Complete zero-heap multi-constellation sky snapshot for the GPS diagnostic skyplot UI screen.
// Satisfies `ipc::detail::ExplicitMessageCodablePayload` for zero-padding EventBus broadcasts.
class SatelliteSkyView {
 public:
  static constexpr std::size_t kMaxVisibleSatellites = 32U;

  constexpr SatelliteSkyView() noexcept = default;

  constexpr void clear() noexcept { count_ = 0U; }

  constexpr void set_timestamp(const system::UtcTimestamp& utc) noexcept {
    sampled_at_utc_ = utc;
  }

  [[nodiscard]] constexpr bool push_satellite(const SatelliteObservation& obs) noexcept {
    if (count_ >= kMaxVisibleSatellites) {
      return false;
    }
    satellites_[count_++] = obs;
    return true;
  }

  [[nodiscard]] std::span<const SatelliteObservation> satellites() const noexcept {
    const std::size_t n =
        (count_ <= kMaxVisibleSatellites) ? count_ : kMaxVisibleSatellites;
    return std::span<const SatelliteObservation>{satellites_.data(), n};
  }

  [[nodiscard]] constexpr std::size_t total_in_view() const noexcept { return count_; }

  [[nodiscard]] constexpr std::size_t total_used_in_fix() const noexcept {
    std::size_t used = 0U;
    for (std::size_t i = 0U; i < count_; ++i) {
      if (satellites_[i].used_in_fix) {
        ++used;
      }
    }
    return used;
  }

  [[nodiscard]] constexpr std::size_t count_for_constellation(
      GnssConstellation constellation) const noexcept {
    std::size_t matched = 0U;
    for (std::size_t i = 0U; i < count_; ++i) {
      if (satellites_[i].constellation == constellation) {
        ++matched;
      }
    }
    return matched;
  }

  [[nodiscard]] constexpr std::uint8_t peak_cn0_db_hz() const noexcept {
    std::uint8_t best = 0U;
    for (std::size_t i = 0U; i < count_; ++i) {
      if (satellites_[i].cn0_db_hz > best) {
        best = satellites_[i].cn0_db_hz;
      }
    }
    return best;
  }

  [[nodiscard]] constexpr std::uint8_t mean_used_cn0_db_hz() const noexcept {
    std::uint32_t sum = 0U;
    std::uint32_t used = 0U;
    for (std::size_t i = 0U; i < count_; ++i) {
      if (satellites_[i].used_in_fix && satellites_[i].cn0_db_hz > 0U) {
        sum += satellites_[i].cn0_db_hz;
        ++used;
      }
    }
    return (used > 0U) ? static_cast<std::uint8_t>((sum + (used / 2U)) / used) : 0U;
  }

  [[nodiscard]] constexpr const system::UtcTimestamp& sampled_at_utc() const noexcept {
    return sampled_at_utc_;
  }

  // Canonical little-endian IPC / EventBus wire serializer (`ExplicitMessageCodablePayload`).
  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    const std::uint8_t n =
        (count_ <= kMaxVisibleSatellites) ? count_ : static_cast<std::uint8_t>(kMaxVisibleSatellites);
    foundation::Status st = writer.write_i64(sampled_at_utc_.unix_seconds);
    if (!st.is_ok()) return st;
    st = writer.write_u32(sampled_at_utc_.nanoseconds);
    if (!st.is_ok()) return st;
    st = writer.write_u8(static_cast<std::uint8_t>(sampled_at_utc_.sync_source));
    if (!st.is_ok()) return st;
    st = writer.write_u32(sampled_at_utc_.drift_ms);
    if (!st.is_ok()) return st;
    st = writer.write_u8(n);
    if (!st.is_ok()) return st;

    for (std::uint8_t i = 0U; i < n; ++i) {
      const SatelliteObservation& sat = satellites_[i];
      st = writer.write_u16(sat.prn_number);
      if (!st.is_ok()) return st;
      st = writer.write_u8(static_cast<std::uint8_t>(sat.constellation));
      if (!st.is_ok()) return st;
      st = writer.write_i8(sat.elevation_degrees);
      if (!st.is_ok()) return st;
      st = writer.write_u16(sat.azimuth_degrees);
      if (!st.is_ok()) return st;
      st = writer.write_u8(sat.cn0_db_hz);
      if (!st.is_ok()) return st;
      const auto flags = static_cast<std::uint8_t>((sat.used_in_fix ? 0x01U : 0x00U) |
                                                   (sat.ephemeris_valid ? 0x02U : 0x00U));
      st = writer.write_u8(flags);
      if (!st.is_ok()) return st;
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] static foundation::Expected<SatelliteSkyView> decode(
      ipc::MessageReader& reader) noexcept {
    const auto sec = reader.read_i64();
    const auto nsec = reader.read_u32();
    const auto src = reader.read_u8();
    const auto drift = reader.read_u32();
    const auto cnt = reader.read_u8();
    if (!sec.has_value()) return foundation::unexpected(sec.error());
    if (!nsec.has_value()) return foundation::unexpected(nsec.error());
    if (!src.has_value()) return foundation::unexpected(src.error());
    if (!drift.has_value()) return foundation::unexpected(drift.error());
    if (!cnt.has_value()) return foundation::unexpected(cnt.error());
    if (cnt.value() > kMaxVisibleSatellites) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }

    SatelliteSkyView view{};
    view.set_timestamp(system::UtcTimestamp{
        sec.value(),
        nsec.value(),
        static_cast<system::TimeSyncSource>(src.value()),
        drift.value(),
    });
    for (std::uint8_t i = 0U; i < cnt.value(); ++i) {
      const auto prn = reader.read_u16();
      const auto con = reader.read_u8();
      const auto el = reader.read_i8();
      const auto az = reader.read_u16();
      const auto cn0 = reader.read_u8();
      const auto flags = reader.read_u8();
      if (!prn.has_value() || !con.has_value() || !el.has_value() || !az.has_value() ||
          !cn0.has_value() || !flags.has_value() || con.value() > 3U) {
        return foundation::unexpected(
            foundation::Status{foundation::StatusCode::MalformedPayload});
      }
      SatelliteObservation obs{};
      obs.prn_number = prn.value();
      obs.constellation = static_cast<GnssConstellation>(con.value());
      obs.elevation_degrees = el.value();
      obs.azimuth_degrees = az.value();
      obs.cn0_db_hz = cn0.value();
      obs.used_in_fix = (flags.value() & 0x01U) != 0U;
      obs.ephemeris_valid = (flags.value() & 0x02U) != 0U;
      (void)view.push_satellite(obs);
    }
    return view;
  }

  [[nodiscard]] constexpr bool operator==(const SatelliteSkyView& other) const noexcept {
    if (count_ != other.count_ || !(sampled_at_utc_ == other.sampled_at_utc_)) {
      return false;
    }
    for (std::size_t i = 0U; i < count_; ++i) {
      if (!(satellites_[i] == other.satellites_[i])) {
        return false;
      }
    }
    return true;
  }

 private:
  std::array<SatelliteObservation, kMaxVisibleSatellites> satellites_{};
  std::uint8_t count_{0U};
  system::UtcTimestamp sampled_at_utc_{};
};

}  // namespace gbx::api::navigation
