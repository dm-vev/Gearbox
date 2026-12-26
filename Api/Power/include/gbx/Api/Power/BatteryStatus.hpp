/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiPower
 * File:   BatteryStatus.hpp
 *
 * Layer 2 battery, charger, communication profile, and wake-lock API header for battery status.
 * Primary types: BatteryHealthLevel, BatteryStatus, CurvePoint.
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

#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::power {

enum class BatteryHealthLevel : std::uint8_t {
  Unknown = 0U,
  Good = 1U,
  ColdDerated = 2U,         // Below 5.0 C: reduced discharge ceiling / fast-charge inhibited
  WarmWarning = 3U,         // Above 45.0 C: JEITA warm voltage/current derating
  DegradedCapacity = 4U,    // Full-charge capacity < 75% of 2000 mAh design rating
  OvervoltageFault = 5U,    // Cell terminal voltage > 4280 mV safety threshold
  OvertemperatureFault = 6U // Cell temperature >= 60.0 C critical cutoff
};

[[nodiscard]] constexpr std::string_view battery_health_name(BatteryHealthLevel level) noexcept {
  switch (level) {
    case BatteryHealthLevel::Unknown:
      return "Unknown";
    case BatteryHealthLevel::Good:
      return "Good";
    case BatteryHealthLevel::ColdDerated:
      return "ColdDerated";
    case BatteryHealthLevel::WarmWarning:
      return "WarmWarning";
    case BatteryHealthLevel::DegradedCapacity:
      return "DegradedCapacity";
    case BatteryHealthLevel::OvervoltageFault:
      return "OvervoltageFault";
    case BatteryHealthLevel::OvertemperatureFault:
      return "OvertemperatureFault";
  }
  return "Unknown";
}

// Single-cell 2000 mAh LiPo pack telemetry for LilyGO T-Deck Plus.
struct BatteryStatus {
  static constexpr std::uint16_t kUnknownRemainingMinutes = 0xFFFFU;
  static constexpr std::uint16_t kNominalDesignCapacityMah = 2000U;
  static constexpr std::int16_t kJeitaFastChargeMinDeciC = 50;   // +5.0 C
  static constexpr std::int16_t kJeitaFastChargeMaxDeciC = 450;  // +45.0 C

  std::uint16_t voltage_mv{3850U};
  std::int16_t current_ma{0};  // Negative = discharging, positive = charging
  std::uint8_t state_of_charge_percent{100U};
  std::int16_t temperature_deci_c{250};  // Tenths of degrees Celsius (250 = 25.0 C)
  std::uint16_t estimated_remaining_minutes{kUnknownRemainingMinutes};
  std::uint16_t design_capacity_mah{kNominalDesignCapacityMah};
  std::uint16_t full_charge_capacity_mah{kNominalDesignCapacityMah};
  BatteryHealthLevel health_level{BatteryHealthLevel::Good};
  bool is_present{true};
  bool is_discharging{true};
  bool is_low_warning{false};
  bool is_critical_low{false};
  bool current_sensor_present{false};
  foundation::MonotonicTime sampled_at{};

  // Signed instantaneous pack power in milliwatts (negative while draining battery).
  [[nodiscard]] constexpr std::int32_t instantaneous_power_mw() const noexcept {
    return (static_cast<std::int32_t>(voltage_mv) * static_cast<std::int32_t>(current_ma)) / 1000;
  }

  [[nodiscard]] constexpr std::uint16_t capacity_health_permille() const noexcept {
    if (design_capacity_mah == 0U) {
      return 0U;
    }
    const std::uint32_t scaled =
        (static_cast<std::uint32_t>(full_charge_capacity_mah) * 1000U) / design_capacity_mah;
    return static_cast<std::uint16_t>(scaled <= 1000U ? scaled : 1000U);
  }

  [[nodiscard]] constexpr bool has_remaining_time_estimate() const noexcept {
    return estimated_remaining_minutes != kUnknownRemainingMinutes;
  }

  [[nodiscard]] constexpr bool is_temperature_within_jeita_fast_charge() const noexcept {
    return temperature_deci_c >= kJeitaFastChargeMinDeciC &&
           temperature_deci_c <= kJeitaFastChargeMaxDeciC;
  }

  [[nodiscard]] constexpr bool should_recommend_eco_profile() const noexcept {
    return is_discharging && (is_low_warning || is_critical_low || state_of_charge_percent <= 20U);
  }

  // Piecewise-linear single-cell LiCoO2/LiPo relaxed open-circuit voltage (3300..4200 mV)
  // state-of-charge estimator used on ADC-monitored boards and deterministic host unit tests.
  [[nodiscard]] static constexpr std::uint8_t estimate_soc_from_open_circuit_mv(
      std::uint16_t cell_mv) noexcept {
    struct CurvePoint {
      std::uint16_t mv;
      std::uint8_t soc;
    };
    constexpr std::array<CurvePoint, 12U> kCurve{{
        {3300U, 0U},
        {3450U, 5U},
        {3580U, 10U},
        {3680U, 20U},
        {3730U, 30U},
        {3770U, 40U},
        {3810U, 50U},
        {3860U, 60U},
        {3920U, 70U},
        {3990U, 80U},
        {4080U, 90U},
        {4200U, 100U},
    }};
    if (cell_mv <= kCurve.front().mv) {
      return 0U;
    }
    if (cell_mv >= kCurve.back().mv) {
      return 100U;
    }
    for (std::size_t idx = 1U; idx < kCurve.size(); ++idx) {
      if (cell_mv <= kCurve[idx].mv) {
        const std::uint32_t span_mv = kCurve[idx].mv - kCurve[idx - 1U].mv;
        const std::uint32_t delta_mv = cell_mv - kCurve[idx - 1U].mv;
        const std::uint32_t span_soc = kCurve[idx].soc - kCurve[idx - 1U].soc;
        return static_cast<std::uint8_t>(kCurve[idx - 1U].soc + ((delta_mv * span_soc) / span_mv));
      }
    }
    return 100U;
  }

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    (void)writer.write_u16(voltage_mv);
    (void)writer.write_i16(current_ma);
    (void)writer.write_u8(state_of_charge_percent);
    (void)writer.write_i16(temperature_deci_c);
    (void)writer.write_u16(estimated_remaining_minutes);
    (void)writer.write_u16(design_capacity_mah);
    (void)writer.write_u16(full_charge_capacity_mah);
    (void)writer.write_u8(static_cast<std::uint8_t>(health_level));
    (void)writer.write_bool(is_present);
    (void)writer.write_bool(is_discharging);
    (void)writer.write_bool(is_low_warning);
    (void)writer.write_bool(is_critical_low);
    (void)writer.write_bool(current_sensor_present);
    return writer.write_monotonic_time(sampled_at);
  }

  [[nodiscard]] static foundation::Expected<BatteryStatus> decode(
      ipc::MessageReader& reader) noexcept {
    const auto v_mv = reader.read_u16();
    const auto i_ma = reader.read_i16();
    const auto soc = reader.read_u8();
    const auto temp = reader.read_i16();
    const auto rem_min = reader.read_u16();
    const auto des_mah = reader.read_u16();
    const auto full_mah = reader.read_u16();
    const auto raw_hlth = reader.read_u8();
    const auto pres = reader.read_bool();
    const auto dis = reader.read_bool();
    const auto low = reader.read_bool();
    const auto crit = reader.read_bool();
    const auto cur_sens = reader.read_bool();
    const auto ts = reader.read_monotonic_time();
    if (!v_mv.has_value() || !i_ma.has_value() || !soc.has_value() || !temp.has_value() ||
        !rem_min.has_value() || !des_mah.has_value() || !full_mah.has_value() ||
        !raw_hlth.has_value() || !pres.has_value() || !dis.has_value() || !low.has_value() ||
        !crit.has_value() || !cur_sens.has_value() || !ts.has_value() ||
        raw_hlth.value() > static_cast<std::uint8_t>(BatteryHealthLevel::OvertemperatureFault)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }

    BatteryStatus out{};
    out.voltage_mv = v_mv.value();
    out.current_ma = i_ma.value();
    out.state_of_charge_percent = soc.value();
    out.temperature_deci_c = temp.value();
    out.estimated_remaining_minutes = rem_min.value();
    out.design_capacity_mah = des_mah.value();
    out.full_charge_capacity_mah = full_mah.value();
    out.health_level = static_cast<BatteryHealthLevel>(raw_hlth.value());
    out.is_present = pres.value();
    out.is_discharging = dis.value();
    out.is_low_warning = low.value();
    out.is_critical_low = crit.value();
    out.current_sensor_present = cur_sens.value();
    out.sampled_at = ts.value();
    return out;
  }

  [[nodiscard]] constexpr bool operator==(const BatteryStatus&) const noexcept = default;
};

static_assert(BatteryStatus::estimate_soc_from_open_circuit_mv(3250U) == 0U);
static_assert(BatteryStatus::estimate_soc_from_open_circuit_mv(3810U) == 50U);
static_assert(BatteryStatus::estimate_soc_from_open_circuit_mv(4200U) == 100U);

}  // namespace gbx::api::power
