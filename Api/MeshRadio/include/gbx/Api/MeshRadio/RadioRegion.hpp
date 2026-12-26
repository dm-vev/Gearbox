/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMeshRadio
 * File:   RadioRegion.hpp
 *
 * Layer 2 mesh radio protocol, routing, node directory, and packet API header for radio region.
 * Primary types: MeshRadioError, RadioRegionCode, RegulatoryBandDescriptor, AirtimeBudgetTracker.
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
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::mesh_radio {

// Dedicated UserDefined error domain for `Api/MeshRadio` (`0x1170U`, `>= ErrorDomain::UserDefinedBase`),
// globally disjoint from all other `Api/*` custom error domains (`0x1040..0x10FF` and `Api/Navigation` `0x1180U`).
inline constexpr std::uint16_t kMeshRadioErrorDomain = 0x1170U;
inline constexpr std::uint16_t kMeshRadioErrorDomainId = kMeshRadioErrorDomain;

static_assert(kMeshRadioErrorDomain >=
              static_cast<std::uint16_t>(foundation::ErrorDomain::UserDefinedBase));
static_assert(kMeshRadioErrorDomain < 0x8000U);
static_assert(kMeshRadioErrorDomain != 0x1040U && kMeshRadioErrorDomain != 0x1050U &&
              kMeshRadioErrorDomain != 0x1060U && kMeshRadioErrorDomain != 0x1070U &&
              kMeshRadioErrorDomain != 0x1080U && kMeshRadioErrorDomain != 0x1090U &&
              kMeshRadioErrorDomain != 0x1180U);

enum class MeshRadioError : std::uint16_t {
  RegionUnset = 1,
  FrequencyOutOfBand = 2,
  TxPowerExceedsRegulatoryLimit = 3,
  DutyCycleExhausted = 4,
  AirplaneProfileActive = 5,
  ProtocolSwitchInProgress = 6,
  ProtocolMismatch = 7,
  InvalidModulationParams = 8,
  ChannelSlotInvalid = 9,
  KeySlotRequired = 10,
  NodeNotFound = 11,
  PayloadTooLarge = 12,
  CadChannelBusy = 13,
  AckTimedOut = 14,
  DecryptionFailed = 15,
  RoomAuthenticationFailed = 16,
  DuplicatePacketDropped = 17,
};

[[nodiscard]] constexpr foundation::Status make_mesh_radio_status(MeshRadioError code) noexcept {
  return foundation::Status{
      foundation::make_custom_status_code(kMeshRadioErrorDomain, static_cast<std::uint16_t>(code))};
}

// Regulatory sub-GHz ISM / SRD frequency plans supported by the T-Deck Plus Semtech SX1262 radio.
// Exposes both ETSI EN 300 220 EU868 sub-bands explicitly:
//   - `Eu868` / `Eu868G3TenPercent`: 869.400 - 869.650 MHz, +27 dBm ERP, 10.0% hourly duty cycle
//   - `Eu868Srd1Percent`:            868.000 - 868.600 MHz, +14 dBm ERP, 1.0% hourly duty cycle
enum class RadioRegionCode : std::uint8_t {
  Unset = 0,
  Eu868 = 1,
  Eu868G3TenPercent = 1,
  Ru868 = 2,
  Us915 = 3,
  Anz915 = 4,
  As923 = 5,
  Kr920 = 6,
  In865 = 7,
  Ism433 = 8,
  Eu868Srd1Percent = 9,
};

// Semtech SX1262 physical RF amplifier bounds on LilyGO T-Deck Plus.
inline constexpr std::int8_t kSx1262MinTxPowerDbm = -9;
inline constexpr std::int8_t kSx1262MaxTxPowerDbm = 22;
inline constexpr std::uint32_t kMillisecondsPerMinute = 60'000U;
inline constexpr std::uint32_t kMillisecondsPerHour = 3'600'000U;

// Immutable `constexpr` regulatory band parameters for a `RadioRegionCode`.
struct RegulatoryBandDescriptor {
  RadioRegionCode region{RadioRegionCode::Unset};
  std::string_view region_label{"UNSET"};
  std::uint32_t frequency_start_hz{0U};
  std::uint32_t frequency_end_hz{0U};
  std::uint32_t default_center_frequency_hz{0U};
  std::uint32_t channel_spacing_hz{0U};
  std::int8_t max_regulatory_eirp_dbm{0};
  std::uint16_t hourly_duty_cycle_permille{0U};  // 10 = 1.0%, 100 = 10.0%, 1000 = 100.0%
  bool listen_before_talk_required{false};

  [[nodiscard]] constexpr bool is_configured() const noexcept {
    return region != RadioRegionCode::Unset && frequency_start_hz > 0U &&
           frequency_end_hz > frequency_start_hz && hourly_duty_cycle_permille > 0U &&
           hourly_duty_cycle_permille <= 1000U;
  }

  // Maximum legal TX airtime per rolling 1-hour window in milliseconds.
  [[nodiscard]] constexpr std::uint32_t max_hourly_airtime_ms() const noexcept {
    return static_cast<std::uint32_t>(
        (static_cast<std::uint64_t>(kMillisecondsPerHour) * hourly_duty_cycle_permille) / 1000ULL);
  }

  // Clamps a requested TX power in dBm to both the regional regulatory cap and SX1262 PA limits.
  [[nodiscard]] constexpr std::int8_t clamp_sx1262_tx_power_dbm(
      std::int8_t requested_dbm) const noexcept {
    const std::int8_t regional_cap = (max_regulatory_eirp_dbm < kSx1262MaxTxPowerDbm)
                                         ? max_regulatory_eirp_dbm
                                         : kSx1262MaxTxPowerDbm;
    if (requested_dbm < kSx1262MinTxPowerDbm) {
      return kSx1262MinTxPowerDbm;
    }
    if (requested_dbm > regional_cap) {
      return regional_cap;
    }
    return requested_dbm;
  }

  // Checks whether `[center_hz - bandwidth_hz/2, center_hz + bandwidth_hz/2]` stays inside band.
  [[nodiscard]] constexpr bool permits_channel(std::uint32_t center_hz,
                                               std::uint32_t bandwidth_hz) const noexcept {
    if (!is_configured() || bandwidth_hz == 0U) {
      return false;
    }
    const std::uint32_t half_bw = bandwidth_hz / 2U;
    if (center_hz < half_bw) {
      return false;
    }
    const std::uint32_t low_edge = center_hz - half_bw;
    const std::uint32_t high_edge = center_hz + half_bw;
    return low_edge >= frequency_start_hz && high_edge <= frequency_end_hz;
  }

  [[nodiscard]] constexpr std::uint16_t channel_slot_count(
      std::uint32_t bandwidth_hz) const noexcept {
    if (!is_configured() || bandwidth_hz == 0U) {
      return 0U;
    }
    const std::uint32_t step = (channel_spacing_hz >= bandwidth_hz && channel_spacing_hz > 0U)
                                   ? channel_spacing_hz
                                   : bandwidth_hz;
    if (step == 0U || (frequency_end_hz - frequency_start_hz) < bandwidth_hz) {
      return 0U;
    }
    const std::uint32_t span = (frequency_end_hz - frequency_start_hz) - bandwidth_hz;
    const std::uint32_t count = (span / step) + 1U;
    return (count > 0xFFFFU) ? static_cast<std::uint16_t>(0xFFFFU)
                             : static_cast<std::uint16_t>(count);
  }

  [[nodiscard]] constexpr std::uint32_t try_slot_center_frequency_hz(
      std::uint16_t slot_index, std::uint32_t bandwidth_hz) const noexcept {
    const std::uint16_t slots = channel_slot_count(bandwidth_hz);
    if (slots == 0U || slot_index >= slots) {
      return 0U;
    }
    const std::uint32_t step = (channel_spacing_hz >= bandwidth_hz && channel_spacing_hz > 0U)
                                   ? channel_spacing_hz
                                   : bandwidth_hz;
    const std::uint32_t center =
        frequency_start_hz + (bandwidth_hz / 2U) + (static_cast<std::uint32_t>(slot_index) * step);
    return permits_channel(center, bandwidth_hz) ? center : 0U;
  }

  [[nodiscard]] foundation::Expected<std::uint32_t> slot_center_frequency_hz(
      std::uint16_t slot_index, std::uint32_t bandwidth_hz) const noexcept {
    const std::uint32_t center = try_slot_center_frequency_hz(slot_index, bandwidth_hz);
    if (center == 0U) {
      return foundation::unexpected(make_mesh_radio_status(MeshRadioError::FrequencyOutOfBand));
    }
    return center;
  }
};

// Compile-time regulatory table for all supported regions (no hidden default boolean parameter).
[[nodiscard]] constexpr RegulatoryBandDescriptor regulatory_band_for(
    RadioRegionCode region) noexcept {
  switch (region) {
    case RadioRegionCode::Eu868:
      return RegulatoryBandDescriptor{
          RadioRegionCode::Eu868,
          "EU868",
          869'400'000U,
          869'650'000U,
          869'525'000U,
          250'000U,
          27,
          100U,  // 10.0% hourly duty cycle (360,000 ms/hour, ETSI EN 300 220 G3 sub-band)
          false,
      };
    case RadioRegionCode::Eu868Srd1Percent:
      return RegulatoryBandDescriptor{
          RadioRegionCode::Eu868Srd1Percent,
          "EU868-SRD",
          868'000'000U,
          868'600'000U,
          868'125'000U,
          125'000U,
          14,
          10U,  // 1.0% hourly duty cycle (36,000 ms/hour, ETSI EN 300 220 general SRD sub-band)
          false,
      };
    case RadioRegionCode::Ru868:
      return RegulatoryBandDescriptor{
          RadioRegionCode::Ru868,
          "RU868",
          868'700'000U,
          869'200'000U,
          868'950'000U,
          250'000U,
          20,
          100U,  // 10.0% hourly duty cycle
          false,
      };
    case RadioRegionCode::Us915:
      return RegulatoryBandDescriptor{
          RadioRegionCode::Us915,
          "US915",
          902'000'000U,
          928'000'000U,
          906'875'000U,
          250'000U,
          30,
          1000U,  // 100% (FCC Part 15.247 wide-band / FHSS)
          false,
      };
    case RadioRegionCode::Anz915:
      return RegulatoryBandDescriptor{
          RadioRegionCode::Anz915,
          "ANZ915",
          915'000'000U,
          928'000'000U,
          919'875'000U,
          250'000U,
          30,
          1000U,  // 100%
          false,
      };
    case RadioRegionCode::As923:
      return RegulatoryBandDescriptor{
          RadioRegionCode::As923,
          "AS923",
          920'000'000U,
          925'000'000U,
          923'125'000U,
          250'000U,
          16,
          100U,  // 10.0% with LBT
          true,
      };
    case RadioRegionCode::Kr920:
      return RegulatoryBandDescriptor{
          RadioRegionCode::Kr920,
          "KR920",
          920'900'000U,
          923'300'000U,
          922'125'000U,
          250'000U,
          14,
          100U,  // 10.0% with LBT
          true,
      };
    case RadioRegionCode::In865:
      return RegulatoryBandDescriptor{
          RadioRegionCode::In865,
          "IN865",
          865'000'000U,
          867'000'000U,
          865'375'000U,
          250'000U,
          30,
          1000U,
          false,
      };
    case RadioRegionCode::Ism433:
      return RegulatoryBandDescriptor{
          RadioRegionCode::Ism433,
          "ISM433",
          433'050'000U,
          434'790'000U,
          433'875'000U,
          125'000U,
          10,
          10U,  // 1.0% hourly duty cycle (ETSI EN 300 220)
          false,
      };
    case RadioRegionCode::Unset:
      break;
  }
  return RegulatoryBandDescriptor{};
}

// Two-parameter compatibility overload mapping `(RadioRegionCode::Eu868, false)` to
// `RadioRegionCode::Eu868Srd1Percent` while always honoring explicit `Eu868Srd1Percent`.
[[nodiscard]] constexpr RegulatoryBandDescriptor regulatory_band_for(
    RadioRegionCode region, bool eu868_high_duty_g3_subband) noexcept {
  if (region == RadioRegionCode::Eu868 && !eu868_high_duty_g3_subband) {
    return regulatory_band_for(RadioRegionCode::Eu868Srd1Percent);
  }
  return regulatory_band_for(region);
}

[[nodiscard]] inline foundation::Expected<RadioRegionCode> parse_radio_region_code(
    std::string_view text) noexcept {
  if (text == "EU868" || text == "eu868" || text == "EU868-G3" || text == "eu868-g3") {
    return RadioRegionCode::Eu868;
  }
  if (text == "EU868-SRD" || text == "eu868-srd" || text == "EU868_SRD" || text == "eu868_srd") {
    return RadioRegionCode::Eu868Srd1Percent;
  }
  if (text == "RU868" || text == "ru868") return RadioRegionCode::Ru868;
  if (text == "US915" || text == "us915") return RadioRegionCode::Us915;
  if (text == "ANZ915" || text == "anz915") return RadioRegionCode::Anz915;
  if (text == "AS923" || text == "as923") return RadioRegionCode::As923;
  if (text == "KR920" || text == "kr920") return RadioRegionCode::Kr920;
  if (text == "IN865" || text == "in865") return RadioRegionCode::In865;
  if (text == "ISM433" || text == "ism433") return RadioRegionCode::Ism433;
  return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
}

// Deterministic zero-heap rolling 60-minute airtime budget tracker (60 x 1-minute buckets).
// Enforces ETSI / regional hourly duty-cycle permille limits across protocol hot-switches so
// switching between MeshCore and Meshtastic never resets or violates legal RF airtime accounting.
class AirtimeBudgetTracker {
 public:
  static constexpr std::size_t kMinuteBucketCount = 60U;

  constexpr AirtimeBudgetTracker() noexcept = default;

  constexpr explicit AirtimeBudgetTracker(RadioRegionCode region) noexcept
      : band_(regulatory_band_for(region)) {}

  constexpr AirtimeBudgetTracker(RadioRegionCode region,
                                 bool eu868_high_duty_g3_subband) noexcept
      : band_(regulatory_band_for(region, eu868_high_duty_g3_subband)) {}

  constexpr void reconfigure_region(RadioRegionCode region) noexcept {
    band_ = regulatory_band_for(region);
  }

  constexpr void reconfigure_region(RadioRegionCode region,
                                    bool eu868_high_duty_g3_subband) noexcept {
    band_ = regulatory_band_for(region, eu868_high_duty_g3_subband);
  }

  constexpr void reset_all(foundation::MonotonicTime now = {}) noexcept {
    tx_buckets_ms_.fill(0U);
    rx_buckets_ms_.fill(0U);
    rolling_tx_ms_ = 0U;
    rolling_rx_ms_ = 0U;
    current_minute_epoch_ = now.milliseconds() / kMillisecondsPerMinute;
    initialized_clock_ = (now.nanoseconds() != 0ULL);
  }

  [[nodiscard]] constexpr const RegulatoryBandDescriptor& band() const noexcept { return band_; }

  [[nodiscard]] constexpr std::uint32_t rolling_hour_tx_ms(
      foundation::MonotonicTime now) noexcept {
    advance_window_to(now);
    return rolling_tx_ms_;
  }

  [[nodiscard]] constexpr std::uint32_t rolling_hour_rx_ms(
      foundation::MonotonicTime now) noexcept {
    advance_window_to(now);
    return rolling_rx_ms_;
  }

  [[nodiscard]] constexpr std::uint32_t remaining_tx_budget_ms(
      foundation::MonotonicTime now) noexcept {
    if (!band_.is_configured()) {
      return 0U;
    }
    advance_window_to(now);
    const std::uint32_t cap = band_.max_hourly_airtime_ms();
    return (rolling_tx_ms_ < cap) ? (cap - rolling_tx_ms_) : 0U;
  }

  [[nodiscard]] constexpr bool can_transmit(std::uint32_t packet_airtime_ms,
                                            foundation::MonotonicTime now) noexcept {
    if (!band_.is_configured()) {
      return false;
    }
    return packet_airtime_ms <= remaining_tx_budget_ms(now);
  }

  // Records an over-the-air TX packet duration or fails with `MeshRadioError::DutyCycleExhausted`.
  // `emergency_override` records the transmission even if over budget (e.g. SOS beacon) while
  // accurately debiting future non-emergency transmissions.
  [[nodiscard]] constexpr foundation::Status record_transmission(
      std::uint32_t packet_airtime_ms, foundation::MonotonicTime now,
      bool emergency_override = false) noexcept {
    if (!band_.is_configured()) {
      return make_mesh_radio_status(MeshRadioError::RegionUnset);
    }
    advance_window_to(now);
    const std::uint32_t cap = band_.max_hourly_airtime_ms();
    if (!emergency_override &&
        (packet_airtime_ms > cap || (cap - packet_airtime_ms) < rolling_tx_ms_)) {
      return make_mesh_radio_status(MeshRadioError::DutyCycleExhausted);
    }
    const std::size_t slot = static_cast<std::size_t>(current_minute_epoch_ % kMinuteBucketCount);
    tx_buckets_ms_[slot] += packet_airtime_ms;
    rolling_tx_ms_ += packet_airtime_ms;
    return foundation::Status::ok();
  }

  constexpr void record_reception(std::uint32_t packet_airtime_ms,
                                  foundation::MonotonicTime now) noexcept {
    advance_window_to(now);
    const std::size_t slot = static_cast<std::size_t>(current_minute_epoch_ % kMinuteBucketCount);
    rx_buckets_ms_[slot] += packet_airtime_ms;
    rolling_rx_ms_ += packet_airtime_ms;
  }

  // Returns TX airtime utilization over the last 60 minutes in permille (`0..1000`).
  [[nodiscard]] constexpr std::uint16_t tx_utilization_permille(
      foundation::MonotonicTime now) noexcept {
    advance_window_to(now);
    const std::uint64_t permille =
        (static_cast<std::uint64_t>(rolling_tx_ms_) * 1000ULL) / kMillisecondsPerHour;
    return (permille > 1000ULL) ? static_cast<std::uint16_t>(1000U)
                                : static_cast<std::uint16_t>(permille);
  }

  // Returns combined TX + RX channel occupancy over the last 60 minutes in permille (`0..1000`).
  [[nodiscard]] constexpr std::uint16_t channel_utilization_permille(
      foundation::MonotonicTime now) noexcept {
    advance_window_to(now);
    const std::uint64_t total_ms =
        static_cast<std::uint64_t>(rolling_tx_ms_) + static_cast<std::uint64_t>(rolling_rx_ms_);
    const std::uint64_t permille = (total_ms * 1000ULL) / kMillisecondsPerHour;
    return (permille > 1000ULL) ? static_cast<std::uint16_t>(1000U)
                                : static_cast<std::uint16_t>(permille);
  }

  // Computes the minimum cooldown wait duration until `packet_airtime_ms` becomes legal to send.
  [[nodiscard]] constexpr foundation::Duration cooldown_until_transmissible(
      std::uint32_t packet_airtime_ms, foundation::MonotonicTime now) noexcept {
    if (!band_.is_configured()) {
      return foundation::Duration::infinite();
    }
    advance_window_to(now);
    const std::uint32_t cap = band_.max_hourly_airtime_ms();
    if (packet_airtime_ms > cap) {
      return foundation::Duration::infinite();
    }
    if ((rolling_tx_ms_ + packet_airtime_ms) <= cap) {
      return foundation::Duration::zero();
    }

    const std::uint32_t excess_ms = (rolling_tx_ms_ + packet_airtime_ms) - cap;
    std::uint32_t reclaimed_ms = 0U;
    std::uint32_t minutes_to_wait = 0U;
    // Oldest bucket in the 60-minute ring is `(current_minute_epoch_ + 1) % 60`.
    for (std::size_t step = 1U; step <= kMinuteBucketCount; ++step) {
      const std::size_t oldest_slot =
          static_cast<std::size_t>((current_minute_epoch_ + step) % kMinuteBucketCount);
      reclaimed_ms += tx_buckets_ms_[oldest_slot];
      minutes_to_wait = static_cast<std::uint32_t>(step);
      if (reclaimed_ms >= excess_ms) {
        break;
      }
    }
    const std::uint64_t elapsed_in_minute_ms = now.milliseconds() % kMillisecondsPerMinute;
    const std::uint64_t total_wait_ms =
        (static_cast<std::uint64_t>(minutes_to_wait) * kMillisecondsPerMinute) -
        elapsed_in_minute_ms;
    return foundation::Duration::from_milliseconds(static_cast<std::int64_t>(total_wait_ms));
  }

 private:
  constexpr void advance_window_to(foundation::MonotonicTime now) noexcept {
    const std::uint64_t target_minute = now.milliseconds() / kMillisecondsPerMinute;
    if (!initialized_clock_) {
      current_minute_epoch_ = target_minute;
      initialized_clock_ = true;
      return;
    }
    if (target_minute <= current_minute_epoch_) {
      return;
    }
    const std::uint64_t delta_minutes = target_minute - current_minute_epoch_;
    if (delta_minutes >= kMinuteBucketCount) {
      tx_buckets_ms_.fill(0U);
      rx_buckets_ms_.fill(0U);
      rolling_tx_ms_ = 0U;
      rolling_rx_ms_ = 0U;
      current_minute_epoch_ = target_minute;
      return;
    }
    for (std::uint64_t m = 1ULL; m <= delta_minutes; ++m) {
      const std::size_t expired_slot =
          static_cast<std::size_t>((current_minute_epoch_ + m) % kMinuteBucketCount);
      rolling_tx_ms_ = (rolling_tx_ms_ >= tx_buckets_ms_[expired_slot])
                           ? (rolling_tx_ms_ - tx_buckets_ms_[expired_slot])
                           : 0U;
      rolling_rx_ms_ = (rolling_rx_ms_ >= rx_buckets_ms_[expired_slot])
                           ? (rolling_rx_ms_ - rx_buckets_ms_[expired_slot])
                           : 0U;
      tx_buckets_ms_[expired_slot] = 0U;
      rx_buckets_ms_[expired_slot] = 0U;
    }
    current_minute_epoch_ = target_minute;
  }

  RegulatoryBandDescriptor band_{};
  std::array<std::uint32_t, kMinuteBucketCount> tx_buckets_ms_{};
  std::array<std::uint32_t, kMinuteBucketCount> rx_buckets_ms_{};
  std::uint32_t rolling_tx_ms_{0U};
  std::uint32_t rolling_rx_ms_{0U};
  std::uint64_t current_minute_epoch_{0ULL};
  bool initialized_clock_{false};
};

static_assert(regulatory_band_for(RadioRegionCode::Eu868Srd1Percent).max_hourly_airtime_ms() ==
              36'000U);
static_assert(regulatory_band_for(RadioRegionCode::Eu868Srd1Percent).max_regulatory_eirp_dbm == 14);
static_assert(regulatory_band_for(RadioRegionCode::Eu868G3TenPercent).max_hourly_airtime_ms() ==
              360'000U);
static_assert(regulatory_band_for(RadioRegionCode::Eu868).permits_channel(869'618'000U, 62'500U));
static_assert(regulatory_band_for(RadioRegionCode::Us915).permits_channel(910'525'000U, 62'500U));
static_assert(
    regulatory_band_for(RadioRegionCode::Us915).try_slot_center_frequency_hz(19U, 250'000U) ==
    906'875'000U);
static_assert(regulatory_band_for(RadioRegionCode::Us915).clamp_sx1262_tx_power_dbm(30) == 22);
static_assert(regulatory_band_for(RadioRegionCode::Ism433).clamp_sx1262_tx_power_dbm(20) == 10);

}  // namespace gbx::api::mesh_radio
