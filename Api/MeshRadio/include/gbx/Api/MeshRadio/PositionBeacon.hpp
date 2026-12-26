/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMeshRadio
 * File:   PositionBeacon.hpp
 *
 * Layer 2 mesh radio protocol, routing, node directory, and packet API header for position beacon.
 * Primary types: PositionSourceKind, PositionBeacon, SmartBeaconingConfig.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Api/MeshRadio/MeshChannelConfig.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::mesh_radio {

enum class PositionSourceKind : std::uint8_t {
  Disabled = 0,
  ManualStaticPin = 1,
  InternalUbloxGnss = 2,
  CompanionBridgeTimeLocation = 3,
};

// Compact 28-byte LoRa mesh GPS / manual position broadcast frame.
struct PositionBeacon {
  static constexpr std::size_t kEncodedWireBytes = 28U;
  static constexpr std::int32_t kMaxLatitudeE7 = 900'000'000;
  static constexpr std::int32_t kMaxLongitudeE7 = 1'800'000'000;
  static constexpr std::uint16_t kMaxHeadingDecidegrees = 3599U;

  std::int32_t latitude_e7{0};
  std::int32_t longitude_e7{0};
  std::int32_t altitude_mm{0};
  std::uint32_t ground_speed_mm_s{0U};
  std::uint16_t heading_decidegrees{0U};
  std::uint16_t precision_radius_meters{0U};
  std::uint8_t satellites_used{0U};
  PositionSourceKind source{PositionSourceKind::InternalUbloxGnss};
  PositionPrecisionPolicy applied_precision{PositionPrecisionPolicy::ExactFullPrecision};
  system::UtcTimestamp fix_timestamp_utc{};

  [[nodiscard]] constexpr bool has_valid_coordinates() const noexcept {
    return latitude_e7 >= -kMaxLatitudeE7 && latitude_e7 <= kMaxLatitudeE7 &&
           longitude_e7 >= -kMaxLongitudeE7 && longitude_e7 <= kMaxLongitudeE7 &&
           (latitude_e7 != 0 || longitude_e7 != 0);
  }

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    if (!has_valid_coordinates()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (heading_decidegrees > kMaxHeadingDecidegrees) {
      return foundation::StatusCode::OutOfRange;
    }
    return foundation::Status::ok();
  }

  // Returns a privacy-filtered copy quantized and clamped to valid `[-90e7, +90e7]` and
  // `[-180e7, +180e7]` bounds according to `channel_config.position_precision()`.
  [[nodiscard]] constexpr PositionBeacon filtered_for_channel(
      const MeshChannelConfig& channel_config) const noexcept {
    PositionBeacon copy = *this;
    copy.applied_precision = channel_config.position_precision();
    if (copy.applied_precision == PositionPrecisionPolicy::Disabled) {
      copy.latitude_e7 = 0;
      copy.longitude_e7 = 0;
      copy.altitude_mm = 0;
      return copy;
    }
    copy.latitude_e7 = channel_config.quantize_latitude_e7(latitude_e7);
    copy.longitude_e7 = channel_config.quantize_longitude_e7(longitude_e7);
    return copy;
  }

  [[nodiscard]] constexpr foundation::Status encode_wire(
      std::span<std::uint8_t> out_buffer) const noexcept {
    if (out_buffer.size() < kEncodedWireBytes) {
      return foundation::StatusCode::BufferTooSmall;
    }
    const foundation::Status st = validate();
    if (!st.is_ok()) {
      return st;
    }
    foundation::write_little_endian_u32(out_buffer.data() + 0U,
                                        static_cast<std::uint32_t>(latitude_e7));
    foundation::write_little_endian_u32(out_buffer.data() + 4U,
                                        static_cast<std::uint32_t>(longitude_e7));
    foundation::write_little_endian_u32(out_buffer.data() + 8U,
                                        static_cast<std::uint32_t>(altitude_mm));
    foundation::write_little_endian_u32(out_buffer.data() + 12U, ground_speed_mm_s);
    foundation::write_little_endian_u16(out_buffer.data() + 16U, heading_decidegrees);
    foundation::write_little_endian_u16(out_buffer.data() + 18U, precision_radius_meters);
    out_buffer[20U] = satellites_used;
    out_buffer[21U] = static_cast<std::uint8_t>(source);
    out_buffer[22U] = static_cast<std::uint8_t>(applied_precision);
    out_buffer[23U] = 0U;
    const auto clamped_sec =
        (fix_timestamp_utc.unix_seconds > 0)
            ? static_cast<std::uint32_t>(fix_timestamp_utc.unix_seconds & 0xFFFFFFFFLL)
            : 0U;
    foundation::write_little_endian_u32(out_buffer.data() + 24U, clamped_sec);
    return foundation::Status::ok();
  }

  [[nodiscard]] static foundation::Expected<PositionBeacon> decode_wire(
      std::span<const std::uint8_t> in_buffer) noexcept {
    if (in_buffer.size() < kEncodedWireBytes) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    PositionBeacon decoded{};
    decoded.latitude_e7 =
        static_cast<std::int32_t>(foundation::read_little_endian_u32(in_buffer.data() + 0U));
    decoded.longitude_e7 =
        static_cast<std::int32_t>(foundation::read_little_endian_u32(in_buffer.data() + 4U));
    decoded.altitude_mm =
        static_cast<std::int32_t>(foundation::read_little_endian_u32(in_buffer.data() + 8U));
    decoded.ground_speed_mm_s = foundation::read_little_endian_u32(in_buffer.data() + 12U);
    decoded.heading_decidegrees = foundation::read_little_endian_u16(in_buffer.data() + 16U);
    decoded.precision_radius_meters = foundation::read_little_endian_u16(in_buffer.data() + 18U);
    decoded.satellites_used = in_buffer[20U];
    if (in_buffer[21U] >
        static_cast<std::uint8_t>(PositionSourceKind::CompanionBridgeTimeLocation)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    decoded.source = static_cast<PositionSourceKind>(in_buffer[21U]);
    decoded.applied_precision = static_cast<PositionPrecisionPolicy>(in_buffer[22U]);
    const std::uint32_t raw_sec = foundation::read_little_endian_u32(in_buffer.data() + 24U);
    decoded.fix_timestamp_utc = system::UtcTimestamp::from_unix_seconds(
        static_cast<std::int64_t>(raw_sec), system::TimeSyncSource::ExternalRadio);
    const foundation::Status valid_st = decoded.validate();
    if (!valid_st.is_ok()) {
      return foundation::unexpected(valid_st);
    }
    return decoded;
  }
};

// Smart-Beaconing adaptive rate controller suppressing redundant RF transmissions when stationary
// while pegging trail turns and significant displacement during outdoor hikes.
struct SmartBeaconingConfig {
  bool enabled{true};
  foundation::Duration stationary_heartbeat_interval{foundation::Duration::from_seconds(900)};
  foundation::Duration minimum_moving_interval{foundation::Duration::from_seconds(30)};
  std::uint32_t displacement_threshold_meters{50U};
  std::uint16_t corner_turn_threshold_decidegrees{280U};  // 28.0 deg heading change
  std::uint32_t minimum_cornering_speed_mm_s{1'200U};     // >= 1.2 m/s walking speed

  [[nodiscard]] static constexpr std::uint16_t shortest_angular_delta_decidegrees(
      std::uint16_t heading_a, std::uint16_t heading_b) noexcept {
    const std::uint16_t a = static_cast<std::uint16_t>(heading_a % 3600U);
    const std::uint16_t b = static_cast<std::uint16_t>(heading_b % 3600U);
    const std::uint16_t diff = (a >= b) ? static_cast<std::uint16_t>(a - b)
                                        : static_cast<std::uint16_t>(b - a);
    return (diff > 1800U) ? static_cast<std::uint16_t>(3600U - diff) : diff;
  }

  // Evaluates whether a new position beacon should be transmitted over LoRa right now.
  [[nodiscard]] constexpr bool should_transmit_now(
      foundation::Duration elapsed_since_last_tx,
      std::uint64_t moved_distance_meters,
      std::uint16_t previous_heading_decidegrees,
      std::uint16_t current_heading_decidegrees,
      std::uint32_t current_speed_mm_s) const noexcept {
    if (!enabled) {
      return elapsed_since_last_tx >= stationary_heartbeat_interval;
    }
    if (elapsed_since_last_tx >= stationary_heartbeat_interval) {
      return true;
    }
    if (elapsed_since_last_tx < minimum_moving_interval) {
      return false;
    }
    if (moved_distance_meters >= displacement_threshold_meters) {
      return true;
    }
    if (current_speed_mm_s >= minimum_cornering_speed_mm_s) {
      const std::uint16_t turn = shortest_angular_delta_decidegrees(previous_heading_decidegrees,
                                                                    current_heading_decidegrees);
      if (turn >= corner_turn_threshold_decidegrees) {
        return true;
      }
    }
    return false;
  }
};

static_assert(SmartBeaconingConfig::shortest_angular_delta_decidegrees(3550U, 100U) == 150U);
static_assert([]() constexpr {
  MeshChannelConfig coarse{};
  coarse.set_position_precision(PositionPrecisionPolicy::CityCoarse23Km);
  PositionBeacon polar{};
  polar.latitude_e7 = 900'000'000;
  polar.longitude_e7 = 1'800'000'000;
  const PositionBeacon filtered = polar.filtered_for_channel(coarse);

  MeshChannelConfig district{};
  district.set_position_precision(PositionPrecisionPolicy::District6Km);
  PositionBeacon south_antimeridian{};
  south_antimeridian.latitude_e7 = -900'000'000;
  south_antimeridian.longitude_e7 = -1'800'000'000;
  const PositionBeacon filtered2 = south_antimeridian.filtered_for_channel(district);
  return filtered.validate().is_ok() && filtered2.validate().is_ok();
}());

}  // namespace gbx::api::mesh_radio
