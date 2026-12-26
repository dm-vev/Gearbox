/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMeshRadio
 * File:   MeshChannelConfig.hpp
 *
 * Layer 2 mesh radio protocol, routing, node directory, and packet API header for mesh channel config.
 * Primary types: KeyProtectionKind, ChannelPolicyFlag, PositionPrecisionPolicy, MeshChannelConfig.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>

#include "gbx/Api/MeshRadio/RadioRegion.hpp"
#include "gbx/Api/Security/KeyStoreClient.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::mesh_radio {

inline constexpr std::uint8_t kMaxMeshChannelSlots = 8U;  // Slots 0..7
inline constexpr std::size_t kMaxChannelNameBytes = 24U;

// Exact alias to `gbx::api::security::KeySlotId` referencing an AES-128 / AES-256 pre-shared key
// or RoomServer credential sealed inside the Gearbox6 KeyStore / Keymaster service.
using SecurityKeySlotId = security::KeySlotId;
static_assert(std::is_same_v<SecurityKeySlotId, gbx::api::security::KeySlotId>);

enum class KeyProtectionKind : std::uint8_t {
  None = 0,
  PreSharedKey128 = 1,
  PreSharedKey256 = 2,
};

enum class ChannelPolicyFlag : std::uint32_t {
  None = 0U,
  Enabled = (1U << 0),
  UplinkToCompanionBridge = (1U << 1),
  DownlinkFromCompanionBridge = (1U << 2),
  MuteIncomingAlerts = (1U << 3),
  AllowAutomaticPositionBeacons = (1U << 4),
};

using ChannelPolicyFlags = foundation::Flags<ChannelPolicyFlag>;

// Coordinate truncation policy protecting user privacy on public / shared channels.
// Values equal the number of retained high-order bits in 32-bit `e7` coordinates (32 = exact).
enum class PositionPrecisionPolicy : std::uint8_t {
  Disabled = 0,
  CityCoarse23Km = 12,
  District6Km = 14,
  Neighborhood1500m = 16,
  Street350m = 18,
  Building45m = 21,
  ExactFullPrecision = 32,
};

// Configuration for one of the 8 logical mesh channel slots (`0..7`) across Meshtastic & MeshCore.
class MeshChannelConfig {
 public:
  static constexpr std::int32_t kMaxLatitudeE7 = 900'000'000;
  static constexpr std::int32_t kMaxLongitudeE7 = 1'800'000'000;

  constexpr MeshChannelConfig() noexcept = default;

  MeshChannelConfig(std::uint8_t slot_index, std::string_view utf8_name,
                    KeyProtectionKind protection = KeyProtectionKind::PreSharedKey256,
                    security::KeySlotId key_slot = security::KeySlotId::invalid()) noexcept
      : channel_index_(slot_index),
        key_protection_(protection),
        key_slot_id_(key_slot),
        policy_flags_(ChannelPolicyFlags{ChannelPolicyFlag::Enabled}) {
    name_assigned_ok_ = name_.assign(utf8_name);
  }

  constexpr MeshChannelConfig& set_channel_index(std::uint8_t slot_index) noexcept {
    channel_index_ = slot_index;
    return *this;
  }

  MeshChannelConfig& set_name(std::string_view utf8_name) noexcept {
    name_assigned_ok_ = name_.assign(utf8_name);
    return *this;
  }

  constexpr MeshChannelConfig& set_key_protection(KeyProtectionKind protection,
                                                  security::KeySlotId key_slot) noexcept {
    key_protection_ = protection;
    key_slot_id_ = key_slot;
    return *this;
  }

  constexpr MeshChannelConfig& set_unencrypted() noexcept {
    key_protection_ = KeyProtectionKind::None;
    key_slot_id_ = security::KeySlotId::invalid();
    return *this;
  }

  constexpr MeshChannelConfig& set_policy_flags(ChannelPolicyFlags flags) noexcept {
    policy_flags_ = flags;
    return *this;
  }

  constexpr MeshChannelConfig& set_uplink_enabled(bool enabled) noexcept {
    if (enabled) {
      policy_flags_.set(ChannelPolicyFlag::UplinkToCompanionBridge);
    } else {
      policy_flags_.clear(ChannelPolicyFlag::UplinkToCompanionBridge);
    }
    return *this;
  }

  constexpr MeshChannelConfig& set_downlink_enabled(bool enabled) noexcept {
    if (enabled) {
      policy_flags_.set(ChannelPolicyFlag::DownlinkFromCompanionBridge);
    } else {
      policy_flags_.clear(ChannelPolicyFlag::DownlinkFromCompanionBridge);
    }
    return *this;
  }

  constexpr MeshChannelConfig& set_position_precision(PositionPrecisionPolicy policy) noexcept {
    position_precision_ = policy;
    return *this;
  }

  [[nodiscard]] constexpr std::uint8_t channel_index() const noexcept { return channel_index_; }
  [[nodiscard]] std::string_view name() const noexcept { return name_.view(); }
  [[nodiscard]] constexpr KeyProtectionKind key_protection() const noexcept {
    return key_protection_;
  }
  [[nodiscard]] constexpr security::KeySlotId key_slot_id() const noexcept { return key_slot_id_; }
  [[nodiscard]] constexpr ChannelPolicyFlags policy_flags() const noexcept { return policy_flags_; }
  [[nodiscard]] constexpr PositionPrecisionPolicy position_precision() const noexcept {
    return position_precision_;
  }

  [[nodiscard]] constexpr bool is_enabled() const noexcept {
    return policy_flags_.has(ChannelPolicyFlag::Enabled);
  }
  [[nodiscard]] constexpr bool is_primary_slot() const noexcept { return channel_index_ == 0U; }

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (channel_index_ >= kMaxMeshChannelSlots) {
      return make_mesh_radio_status(MeshRadioError::ChannelSlotInvalid);
    }
    if (!name_assigned_ok_) {
      return foundation::StatusCode::BufferTooSmall;
    }
    if (key_protection_ != KeyProtectionKind::None && !key_slot_id_.is_valid()) {
      return make_mesh_radio_status(MeshRadioError::KeySlotRequired);
    }
    if (key_protection_ == KeyProtectionKind::None && key_slot_id_.is_valid()) {
      return foundation::StatusCode::InvalidArgument;
    }
    return foundation::Status::ok();
  }

  // Applies the channel's `PositionPrecisionPolicy` bitmask to a signed `e7` coordinate, centering
  // the quantized cell to avoid systematic southwest bias and clamping the result strictly within
  // `[-max_abs_bound_e7, +max_abs_bound_e7]` so polar / antimeridian coordinates never exceed
  // `[-90e7, +90e7]` or `[-180e7, +180e7]`.
  [[nodiscard]] constexpr std::int32_t quantize_coordinate_e7(
      std::int32_t raw_coord_e7,
      std::int32_t max_abs_bound_e7 = kMaxLongitudeE7) const noexcept {
    const std::int32_t bound = (max_abs_bound_e7 > 0) ? max_abs_bound_e7 : kMaxLongitudeE7;
    const auto retained_bits = static_cast<std::uint8_t>(position_precision_);
    if (retained_bits == 0U) {
      return 0;
    }
    std::int32_t clamped_in = raw_coord_e7;
    if (clamped_in > bound) {
      clamped_in = bound;
    } else if (clamped_in < -bound) {
      clamped_in = -bound;
    }
    if (retained_bits >= 32U) {
      return clamped_in;
    }
    const std::uint8_t drop_bits = static_cast<std::uint8_t>(32U - retained_bits);
    const std::uint32_t mask = 0xFFFFFFFFU << drop_bits;
    const std::uint32_t half_cell = 1U << (drop_bits - 1U);
    const auto raw_u32 = static_cast<std::uint32_t>(clamped_in);
    const auto quantized = static_cast<std::int32_t>((raw_u32 & mask) | half_cell);
    if (quantized > bound) {
      return bound;
    }
    if (quantized < -bound) {
      return -bound;
    }
    return quantized;
  }

  [[nodiscard]] constexpr std::int32_t quantize_latitude_e7(
      std::int32_t raw_latitude_e7) const noexcept {
    return quantize_coordinate_e7(raw_latitude_e7, kMaxLatitudeE7);
  }

  [[nodiscard]] constexpr std::int32_t quantize_longitude_e7(
      std::int32_t raw_longitude_e7) const noexcept {
    return quantize_coordinate_e7(raw_longitude_e7, kMaxLongitudeE7);
  }

 private:
  std::uint8_t channel_index_{0U};
  foundation::StaticString<kMaxChannelNameBytes> name_{};
  bool name_assigned_ok_{true};
  KeyProtectionKind key_protection_{KeyProtectionKind::None};
  security::KeySlotId key_slot_id_{};
  ChannelPolicyFlags policy_flags_{ChannelPolicyFlag::Enabled};
  PositionPrecisionPolicy position_precision_{PositionPrecisionPolicy::Neighborhood1500m};
};

static_assert([]() constexpr {
  MeshChannelConfig cfg{};
  cfg.set_position_precision(PositionPrecisionPolicy::CityCoarse23Km);
  const std::int32_t north_pole = cfg.quantize_latitude_e7(900'000'000);
  const std::int32_t south_pole = cfg.quantize_latitude_e7(-900'000'000);
  cfg.set_position_precision(PositionPrecisionPolicy::District6Km);
  const std::int32_t east_antimeridian = cfg.quantize_longitude_e7(1'800'000'000);
  const std::int32_t west_antimeridian = cfg.quantize_longitude_e7(-1'800'000'000);
  return north_pole <= 900'000'000 && south_pole >= -900'000'000 &&
         east_antimeridian <= 1'800'000'000 && west_antimeridian >= -1'800'000'000;
}());

}  // namespace gbx::api::mesh_radio
