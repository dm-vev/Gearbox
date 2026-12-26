/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMeshRadio
 * File:   ModemPreset.hpp
 *
 * Layer 2 mesh radio protocol, routing, node directory, and packet API header for modem preset.
 * Primary types: ModemPresetKind, CodingRate, LoRaModulationParams, ModemConfigBuilder.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Api/MeshRadio/RadioRegion.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::mesh_radio {

// Physical Semtech SX1262 LoRa modulation presets shared across Meshtastic & MeshCore profiles,
// including real-world MeshCore EU/UK Narrow (869.618 MHz, 62.5 kHz, SF8) and US/CA Narrow
// (910.525 MHz, 62.5 kHz, SF7) / Wide presets.
enum class ModemPresetKind : std::uint8_t {
  LongFast = 0,
  LongSlow = 1,
  LongModerate = 2,
  MediumFast = 3,
  MediumSlow = 4,
  ShortFast = 5,
  ShortTurbo = 6,
  MeshCoreStandard = 7,
  CustomModem = 8,
  MeshCoreEuNarrow = 9,
  MeshCoreUsNarrow = 10,
  MeshCoreUsStandard = 11,
};

// Forward Error Correction coding rate (`4 / denominator`, where denominator is `5..8`).
enum class CodingRate : std::uint8_t {
  Cr4_5 = 5,
  Cr4_6 = 6,
  Cr4_7 = 7,
  Cr4_8 = 8,
};

// Canonical SX1262 16-bit sync words differentiating private mesh networks from LoRaWAN.
inline constexpr std::uint16_t kMeshtasticSyncWord = 0x2B24U;
inline constexpr std::uint16_t kMeshCoreSyncWord = 0x1424U;
inline constexpr std::uint8_t kMinSpreadingFactor = 5U;
inline constexpr std::uint8_t kMaxSpreadingFactor = 12U;

// Canonical real-world MeshCore & Meshtastic sub-GHz center frequencies.
inline constexpr std::uint32_t kMeshCoreEuNarrowFrequencyHz = 869'618'000U;
inline constexpr std::uint32_t kMeshCoreEuWideFrequencyHz = 869'525'000U;
inline constexpr std::uint32_t kMeshCoreUsDefaultFrequencyHz = 910'525'000U;
inline constexpr std::uint32_t kMeshCoreAnzDefaultFrequencyHz = 915'800'000U;
inline constexpr std::uint32_t kMeshtasticEu868DefaultFrequencyHz = 869'525'000U;
inline constexpr std::uint32_t kMeshtasticUs915DefaultFrequencyHz = 906'875'000U;

struct LoRaModulationParams {
  ModemPresetKind preset{ModemPresetKind::LongFast};
  std::uint32_t bandwidth_hz{250'000U};
  std::uint8_t spreading_factor{11U};  // SF5..SF12
  CodingRate coding_rate{CodingRate::Cr4_5};
  std::uint16_t preamble_symbols{16U};
  std::uint16_t sync_word{kMeshtasticSyncWord};
  bool crc_enabled{true};
  bool implicit_header{false};
  bool force_low_data_rate_optimize{false};

  [[nodiscard]] static constexpr bool is_supported_sx1262_bandwidth(
      std::uint32_t bw_hz) noexcept {
    return bw_hz == 7'800U || bw_hz == 10'400U || bw_hz == 15'600U || bw_hz == 20'800U ||
           bw_hz == 31'250U || bw_hz == 41'700U || bw_hz == 62'500U || bw_hz == 125'000U ||
           bw_hz == 250'000U || bw_hz == 500'000U;
  }

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    if (!is_supported_sx1262_bandwidth(bandwidth_hz)) {
      return make_mesh_radio_status(MeshRadioError::InvalidModulationParams);
    }
    if (spreading_factor < kMinSpreadingFactor || spreading_factor > kMaxSpreadingFactor) {
      return make_mesh_radio_status(MeshRadioError::InvalidModulationParams);
    }
    const auto cr_denom = static_cast<std::uint8_t>(coding_rate);
    if (cr_denom < 5U || cr_denom > 8U) {
      return make_mesh_radio_status(MeshRadioError::InvalidModulationParams);
    }
    if (preamble_symbols < 6U || sync_word == 0U) {
      return make_mesh_radio_status(MeshRadioError::InvalidModulationParams);
    }
    return foundation::Status::ok();
  }

  // Exact symbol duration `T_sym = (2^SF * 1'000'000) / BW_Hz` in nanoseconds for zero truncation.
  [[nodiscard]] constexpr std::uint64_t symbol_duration_nanoseconds() const noexcept {
    if (bandwidth_hz == 0U || spreading_factor > kMaxSpreadingFactor) {
      return 0ULL;
    }
    const std::uint64_t chips_per_symbol = 1ULL << spreading_factor;
    return (chips_per_symbol * 1'000'000'000ULL) / bandwidth_hz;
  }

  // Semtech SX1262 AN1200.22 requires Low Data Rate Optimization (`DE = 1`) whenever `T_sym >= 16.38 ms`.
  [[nodiscard]] constexpr bool uses_low_data_rate_optimization() const noexcept {
    return force_low_data_rate_optimize || (symbol_duration_nanoseconds() >= 16'380'000ULL);
  }

  // Nominal raw air bitrate in bits per second: `SF * BW * 4 / (2^SF * CR_denom)`.
  [[nodiscard]] constexpr std::uint32_t nominal_bitrate_bps() const noexcept {
    if (!validate().is_ok()) {
      return 0U;
    }
    const std::uint64_t num =
        static_cast<std::uint64_t>(spreading_factor) * bandwidth_hz * 4ULL;
    const std::uint64_t den =
        (1ULL << spreading_factor) * static_cast<std::uint8_t>(coding_rate);
    return static_cast<std::uint32_t>(num / den);
  }

  [[nodiscard]] constexpr bool operator==(const LoRaModulationParams&) const noexcept = default;
};

// Fluent builder for custom LoRa physical layer profiles.
class ModemConfigBuilder {
 public:
  constexpr ModemConfigBuilder() noexcept { params_.preset = ModemPresetKind::CustomModem; }

  constexpr explicit ModemConfigBuilder(const LoRaModulationParams& seed) noexcept
      : params_(seed) {}

  constexpr ModemConfigBuilder& set_bandwidth_hz(std::uint32_t bw_hz) noexcept {
    params_.bandwidth_hz = bw_hz;
    params_.preset = ModemPresetKind::CustomModem;
    return *this;
  }

  constexpr ModemConfigBuilder& set_spreading_factor(std::uint8_t sf) noexcept {
    params_.spreading_factor = sf;
    params_.preset = ModemPresetKind::CustomModem;
    return *this;
  }

  constexpr ModemConfigBuilder& set_coding_rate(CodingRate cr) noexcept {
    params_.coding_rate = cr;
    params_.preset = ModemPresetKind::CustomModem;
    return *this;
  }

  constexpr ModemConfigBuilder& set_preamble_symbols(std::uint16_t symbols) noexcept {
    params_.preamble_symbols = symbols;
    return *this;
  }

  constexpr ModemConfigBuilder& set_sync_word(std::uint16_t word) noexcept {
    params_.sync_word = word;
    return *this;
  }

  constexpr ModemConfigBuilder& set_crc_enabled(bool enabled) noexcept {
    params_.crc_enabled = enabled;
    return *this;
  }

  constexpr ModemConfigBuilder& set_implicit_header(bool implicit_hdr) noexcept {
    params_.implicit_header = implicit_hdr;
    return *this;
  }

  constexpr ModemConfigBuilder& set_force_low_data_rate_optimize(bool forced) noexcept {
    params_.force_low_data_rate_optimize = forced;
    return *this;
  }

  [[nodiscard]] foundation::Expected<LoRaModulationParams> build() const noexcept {
    const foundation::Status st = params_.validate();
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return params_;
  }

 private:
  LoRaModulationParams params_{};
};

[[nodiscard]] constexpr LoRaModulationParams modulation_for_preset(
    ModemPresetKind preset) noexcept {
  switch (preset) {
    case ModemPresetKind::LongFast:
      return LoRaModulationParams{
          ModemPresetKind::LongFast, 250'000U, 11U, CodingRate::Cr4_5, 16U, kMeshtasticSyncWord};
    case ModemPresetKind::LongSlow:
      return LoRaModulationParams{
          ModemPresetKind::LongSlow, 125'000U, 12U, CodingRate::Cr4_8, 16U, kMeshtasticSyncWord};
    case ModemPresetKind::LongModerate:
      return LoRaModulationParams{ModemPresetKind::LongModerate, 125'000U, 11U, CodingRate::Cr4_8,
                                  16U, kMeshtasticSyncWord};
    case ModemPresetKind::MediumFast:
      return LoRaModulationParams{
          ModemPresetKind::MediumFast, 250'000U, 9U, CodingRate::Cr4_5, 16U, kMeshtasticSyncWord};
    case ModemPresetKind::MediumSlow:
      return LoRaModulationParams{
          ModemPresetKind::MediumSlow, 250'000U, 10U, CodingRate::Cr4_5, 16U, kMeshtasticSyncWord};
    case ModemPresetKind::ShortFast:
      return LoRaModulationParams{
          ModemPresetKind::ShortFast, 250'000U, 7U, CodingRate::Cr4_5, 16U, kMeshtasticSyncWord};
    case ModemPresetKind::ShortTurbo:
      return LoRaModulationParams{
          ModemPresetKind::ShortTurbo, 500'000U, 7U, CodingRate::Cr4_5, 16U, kMeshtasticSyncWord};
    case ModemPresetKind::MeshCoreStandard:
      return LoRaModulationParams{ModemPresetKind::MeshCoreStandard, 250'000U, 10U,
                                  CodingRate::Cr4_5, 8U, kMeshCoreSyncWord};
    case ModemPresetKind::MeshCoreEuNarrow:
      return LoRaModulationParams{ModemPresetKind::MeshCoreEuNarrow, 62'500U, 8U,
                                  CodingRate::Cr4_8, 8U, kMeshCoreSyncWord};
    case ModemPresetKind::MeshCoreUsNarrow:
      return LoRaModulationParams{ModemPresetKind::MeshCoreUsNarrow, 62'500U, 7U,
                                  CodingRate::Cr4_5, 8U, kMeshCoreSyncWord};
    case ModemPresetKind::MeshCoreUsStandard:
      return LoRaModulationParams{ModemPresetKind::MeshCoreUsStandard, 250'000U, 11U,
                                  CodingRate::Cr4_5, 8U, kMeshCoreSyncWord};
    case ModemPresetKind::CustomModem:
      return LoRaModulationParams{
          ModemPresetKind::CustomModem, 250'000U, 11U, CodingRate::Cr4_5, 16U, kMeshtasticSyncWord};
  }
  return LoRaModulationParams{};
}

// Resolves the canonical default center frequency for `(region, preset)` when no explicit
// `center_frequency_hz` or `frequency_slot_index` override is requested.
[[nodiscard]] constexpr std::uint32_t default_center_frequency_for_preset(
    RadioRegionCode region, ModemPresetKind preset) noexcept {
  if (region == RadioRegionCode::Eu868 && preset == ModemPresetKind::MeshCoreEuNarrow) {
    return kMeshCoreEuNarrowFrequencyHz;
  }
  if (region == RadioRegionCode::Us915 &&
      (preset == ModemPresetKind::MeshCoreUsNarrow ||
       preset == ModemPresetKind::MeshCoreUsStandard ||
       preset == ModemPresetKind::MeshCoreStandard)) {
    return kMeshCoreUsDefaultFrequencyHz;
  }
  if (region == RadioRegionCode::Anz915 &&
      (preset == ModemPresetKind::MeshCoreUsNarrow ||
       preset == ModemPresetKind::MeshCoreUsStandard ||
       preset == ModemPresetKind::MeshCoreStandard)) {
    return kMeshCoreAnzDefaultFrequencyHz;
  }
  return regulatory_band_for(region).default_center_frequency_hz;
}

[[nodiscard]] constexpr std::string_view modem_preset_name(ModemPresetKind preset) noexcept {
  switch (preset) {
    case ModemPresetKind::LongFast: return "LongFast";
    case ModemPresetKind::LongSlow: return "LongSlow";
    case ModemPresetKind::LongModerate: return "LongModerate";
    case ModemPresetKind::MediumFast: return "MediumFast";
    case ModemPresetKind::MediumSlow: return "MediumSlow";
    case ModemPresetKind::ShortFast: return "ShortFast";
    case ModemPresetKind::ShortTurbo: return "ShortTurbo";
    case ModemPresetKind::MeshCoreStandard: return "MeshCoreStandard";
    case ModemPresetKind::MeshCoreEuNarrow: return "MeshCoreEuNarrow";
    case ModemPresetKind::MeshCoreUsNarrow: return "MeshCoreUsNarrow";
    case ModemPresetKind::MeshCoreUsStandard: return "MeshCoreUsStandard";
    case ModemPresetKind::CustomModem: return "CustomModem";
  }
  return "Unknown";
}

// Pure `constexpr` Semtech SX1262 LoRa packet Time-on-Air calculator (Datasheet §6.1.4).
// Zero floating-point operations:
//   - For SF5 & SF6: `T_preamble = (N_preamble + 6.25) * T_sym`, payload denominator `4 * SF`
//   - For SF7..SF12: `T_preamble = (N_preamble + 4.25) * T_sym`, payload denominator `4 * (SF - 2*DE)`
[[nodiscard]] constexpr std::uint64_t calculate_packet_airtime_microseconds(
    const LoRaModulationParams& modulation, std::size_t payload_bytes) noexcept {
  if (!modulation.validate().is_ok()) {
    return 0ULL;
  }

  const std::uint64_t t_sym_ns = modulation.symbol_duration_nanoseconds();
  const bool sf5_or_sf6 = (modulation.spreading_factor <= 6U);

  // Quarter-symbol units so `+ 4.25` = `+ 17/4` and `+ 6.25` = `+ 25/4` stay exact integers.
  const std::uint64_t preamble_quarter_symbols =
      (static_cast<std::uint64_t>(modulation.preamble_symbols) * 4ULL) +
      (sf5_or_sf6 ? 25ULL : 17ULL);

  const std::int64_t crc_bits = modulation.crc_enabled ? 16LL : 0LL;
  const std::int64_t header_term = modulation.implicit_header ? 0LL : 20LL;
  const std::int64_t sf = static_cast<std::int64_t>(modulation.spreading_factor);
  const std::int64_t de =
      (!sf5_or_sf6 && modulation.uses_low_data_rate_optimization()) ? 1LL : 0LL;

  const std::int64_t numerator =
      (8LL * static_cast<std::int64_t>(payload_bytes)) - (4LL * sf) +
      (sf5_or_sf6 ? 0LL : 8LL) + crc_bits + header_term;
  const std::int64_t denominator = 4LL * (sf - (2LL * de));

  std::uint64_t payload_symbols = 8ULL;
  if (numerator > 0LL && denominator > 0LL) {
    const auto ceil_blocks =
        static_cast<std::uint64_t>((numerator + denominator - 1LL) / denominator);
    const auto cr_weight = static_cast<std::uint64_t>(modulation.coding_rate);
    payload_symbols += (ceil_blocks * cr_weight);
  }

  const std::uint64_t total_quarter_symbols =
      preamble_quarter_symbols + (payload_symbols * 4ULL);
  const std::uint64_t total_nanoseconds = (total_quarter_symbols * t_sym_ns) / 4ULL;
  return (total_nanoseconds + 999ULL) / 1'000ULL;
}

[[nodiscard]] constexpr std::uint32_t calculate_packet_airtime_milliseconds(
    const LoRaModulationParams& modulation, std::size_t payload_bytes) noexcept {
  const std::uint64_t airtime_us =
      calculate_packet_airtime_microseconds(modulation, payload_bytes);
  const std::uint64_t airtime_ms = (airtime_us + 999ULL) / 1'000ULL;
  return (airtime_ms > 0xFFFFFFFFULL) ? 0xFFFFFFFFU : static_cast<std::uint32_t>(airtime_ms);
}

static_assert(calculate_packet_airtime_milliseconds(
                  modulation_for_preset(ModemPresetKind::ShortTurbo), 32U) <
              calculate_packet_airtime_milliseconds(
                  modulation_for_preset(ModemPresetKind::ShortFast), 32U));
static_assert(calculate_packet_airtime_milliseconds(
                  modulation_for_preset(ModemPresetKind::LongFast), 32U) <
              calculate_packet_airtime_milliseconds(
                  modulation_for_preset(ModemPresetKind::LongSlow), 32U));
static_assert(modulation_for_preset(ModemPresetKind::LongSlow).uses_low_data_rate_optimization());
static_assert(modulation_for_preset(ModemPresetKind::MeshCoreEuNarrow).validate().is_ok());
static_assert(modulation_for_preset(ModemPresetKind::MeshCoreUsNarrow).validate().is_ok());
static_assert(regulatory_band_for(RadioRegionCode::Eu868)
                  .permits_channel(
                      default_center_frequency_for_preset(RadioRegionCode::Eu868,
                                                          ModemPresetKind::MeshCoreEuNarrow),
                      modulation_for_preset(ModemPresetKind::MeshCoreEuNarrow).bandwidth_hz));
static_assert(regulatory_band_for(RadioRegionCode::Us915)
                  .permits_channel(
                      default_center_frequency_for_preset(RadioRegionCode::Us915,
                                                          ModemPresetKind::MeshCoreUsNarrow),
                      modulation_for_preset(ModemPresetKind::MeshCoreUsNarrow).bandwidth_hz));

}  // namespace gbx::api::mesh_radio
