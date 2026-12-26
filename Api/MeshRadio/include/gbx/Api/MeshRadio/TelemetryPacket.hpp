/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMeshRadio
 * File:   TelemetryPacket.hpp
 *
 * Layer 2 mesh radio protocol, routing, node directory, and packet API header for telemetry packet.
 * Primary types: DevicePowerTelemetry, EnvironmentMetricField, EnvironmentSensorTelemetry, TelemetryPacket.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Variant.hpp"

namespace gbx::api::mesh_radio {

// Device battery, voltage, RF airtime, and MCU thermal telemetry frame.
struct DevicePowerTelemetry {
  std::uint8_t battery_charge_percent{0U};     // 0..100, 101 = external USB power
  std::uint16_t battery_voltage_mv{0U};        // e.g. 4085 mV
  std::uint16_t channel_utilization_permille{0U};
  std::uint16_t tx_airtime_permille{0U};
  std::uint32_t uptime_seconds{0U};
  std::int16_t mcu_temperature_deci_celsius{0};  // e.g. 345 = +34.5 C

  [[nodiscard]] constexpr bool is_externally_powered() const noexcept {
    return battery_charge_percent > 100U;
  }

  [[nodiscard]] constexpr bool operator==(const DevicePowerTelemetry&) const noexcept = default;
};

enum class EnvironmentMetricField : std::uint32_t {
  None = 0U,
  Temperature = (1U << 0),
  RelativeHumidity = (1U << 1),
  BarometricPressure = (1U << 2),
  AirQualityIndex = (1U << 3),
  IlluminanceLux = (1U << 4),
};

using EnvironmentMetricMask = foundation::Flags<EnvironmentMetricField>;

// Weather / remote environmental sensor node telemetry frame.
struct EnvironmentSensorTelemetry {
  EnvironmentMetricMask present_fields{};
  std::int16_t temperature_centi_celsius{0};     // 2175 = +21.75 C, -1540 = -15.40 C
  std::uint16_t relative_humidity_permille{0U};  // 0..1000 -> 0.0%..100.0%
  std::uint32_t barometric_pressure_pascals{0U}; // 101325 Pa = 1013.25 hPa
  std::uint16_t air_quality_iaq{0U};             // 0..500 IAQ index
  std::uint32_t illuminance_lux{0U};

  [[nodiscard]] constexpr bool operator==(
      const EnvironmentSensorTelemetry&) const noexcept = default;
};

using TelemetryPayloadVariant =
    foundation::Variant<DevicePowerTelemetry, EnvironmentSensorTelemetry>;

// Tagged over-the-air telemetry packet with compact binary wire serialization.
class TelemetryPacket {
 public:
  static constexpr std::size_t kEncodedWireBytes = 24U;
  static constexpr std::uint8_t kKindDevicePower = 1U;
  static constexpr std::uint8_t kKindEnvironmentSensor = 2U;

  TelemetryPacket() noexcept = default;

  [[nodiscard]] static TelemetryPacket from_device_power(
      const DevicePowerTelemetry& metrics, const system::UtcTimestamp& sampled_utc = {}) noexcept {
    TelemetryPacket pkt{};
    pkt.payload_ = TelemetryPayloadVariant{metrics};
    pkt.sampled_at_utc_ = sampled_utc;
    return pkt;
  }

  [[nodiscard]] static TelemetryPacket from_environment_sensor(
      const EnvironmentSensorTelemetry& metrics,
      const system::UtcTimestamp& sampled_utc = {}) noexcept {
    TelemetryPacket pkt{};
    pkt.payload_ = TelemetryPayloadVariant{metrics};
    pkt.sampled_at_utc_ = sampled_utc;
    return pkt;
  }

  [[nodiscard]] const TelemetryPayloadVariant& payload() const noexcept {
    return payload_;
  }
  [[nodiscard]] constexpr const system::UtcTimestamp& sampled_at_utc() const noexcept {
    return sampled_at_utc_;
  }

  [[nodiscard]] const DevicePowerTelemetry* device_power() const noexcept {
    return payload_.get_if<DevicePowerTelemetry>();
  }

  [[nodiscard]] const EnvironmentSensorTelemetry* environment_sensor() const noexcept {
    return payload_.get_if<EnvironmentSensorTelemetry>();
  }

  [[nodiscard]] foundation::Status encode_wire(
      std::span<std::uint8_t> out_buffer) const noexcept {
    if (out_buffer.size() < kEncodedWireBytes) {
      return foundation::StatusCode::BufferTooSmall;
    }
    for (std::size_t i = 0U; i < kEncodedWireBytes; ++i) {
      out_buffer[i] = 0U;
    }
    const std::uint32_t unix_sec =
        (sampled_at_utc_.unix_seconds > 0)
            ? static_cast<std::uint32_t>(sampled_at_utc_.unix_seconds & 0xFFFFFFFFLL)
            : 0U;
    foundation::write_little_endian_u32(out_buffer.data() + 20U, unix_sec);

    if (const auto* dev = device_power(); dev != nullptr) {
      out_buffer[0U] = kKindDevicePower;
      out_buffer[1U] = dev->battery_charge_percent;
      foundation::write_little_endian_u16(out_buffer.data() + 2U, dev->battery_voltage_mv);
      foundation::write_little_endian_u16(out_buffer.data() + 4U,
                                          dev->channel_utilization_permille);
      foundation::write_little_endian_u16(out_buffer.data() + 6U, dev->tx_airtime_permille);
      foundation::write_little_endian_u32(out_buffer.data() + 8U, dev->uptime_seconds);
      foundation::write_little_endian_u16(
          out_buffer.data() + 12U, static_cast<std::uint16_t>(dev->mcu_temperature_deci_celsius));
      return foundation::Status::ok();
    }

    if (const auto* env = environment_sensor(); env != nullptr) {
      out_buffer[0U] = kKindEnvironmentSensor;
      out_buffer[1U] = static_cast<std::uint8_t>(env->present_fields.bits() & 0xFFU);
      foundation::write_little_endian_u16(
          out_buffer.data() + 2U, static_cast<std::uint16_t>(env->temperature_centi_celsius));
      foundation::write_little_endian_u16(out_buffer.data() + 4U,
                                          env->relative_humidity_permille);
      foundation::write_little_endian_u32(out_buffer.data() + 6U,
                                          env->barometric_pressure_pascals);
      foundation::write_little_endian_u16(out_buffer.data() + 10U, env->air_quality_iaq);
      foundation::write_little_endian_u32(out_buffer.data() + 12U, env->illuminance_lux);
      return foundation::Status::ok();
    }

    return foundation::StatusCode::InvalidState;
  }

  [[nodiscard]] static foundation::Expected<TelemetryPacket> decode_wire(
      std::span<const std::uint8_t> in_buffer) noexcept {
    if (in_buffer.size() < kEncodedWireBytes) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const std::uint32_t raw_sec = foundation::read_little_endian_u32(in_buffer.data() + 20U);
    const auto ts = system::UtcTimestamp::from_unix_seconds(
        static_cast<std::int64_t>(raw_sec), system::TimeSyncSource::ExternalRadio);

    const std::uint8_t kind = in_buffer[0U];
    if (kind == kKindDevicePower) {
      DevicePowerTelemetry dev{};
      dev.battery_charge_percent = in_buffer[1U];
      dev.battery_voltage_mv = foundation::read_little_endian_u16(in_buffer.data() + 2U);
      dev.channel_utilization_permille = foundation::read_little_endian_u16(in_buffer.data() + 4U);
      dev.tx_airtime_permille = foundation::read_little_endian_u16(in_buffer.data() + 6U);
      dev.uptime_seconds = foundation::read_little_endian_u32(in_buffer.data() + 8U);
      dev.mcu_temperature_deci_celsius =
          static_cast<std::int16_t>(foundation::read_little_endian_u16(in_buffer.data() + 12U));
      return from_device_power(dev, ts);
    }

    if (kind == kKindEnvironmentSensor) {
      EnvironmentSensorTelemetry env{};
      env.present_fields = EnvironmentMetricMask{static_cast<std::uint32_t>(in_buffer[1U])};
      env.temperature_centi_celsius =
          static_cast<std::int16_t>(foundation::read_little_endian_u16(in_buffer.data() + 2U));
      env.relative_humidity_permille = foundation::read_little_endian_u16(in_buffer.data() + 4U);
      env.barometric_pressure_pascals = foundation::read_little_endian_u32(in_buffer.data() + 6U);
      env.air_quality_iaq = foundation::read_little_endian_u16(in_buffer.data() + 10U);
      env.illuminance_lux = foundation::read_little_endian_u32(in_buffer.data() + 12U);
      return from_environment_sensor(env, ts);
    }

    return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
  }

 private:
  TelemetryPayloadVariant payload_{DevicePowerTelemetry{}};
  system::UtcTimestamp sampled_at_utc_{};
};

}  // namespace gbx::api::mesh_radio
