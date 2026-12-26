/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMeshRadio
 * File:   NodeRecord.hpp
 *
 * Layer 2 mesh radio protocol, routing, node directory, and packet API header for node record.
 * Primary types: NodeRole, NodeHardwareModel, NodeBatteryInfo, NodeKnownPosition.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>
#include <string_view>

#include "gbx/Api/MeshRadio/MeshProtocol.hpp"
#include "gbx/Api/MeshRadio/NodeIdentity.hpp"
#include "gbx/Api/MeshRadio/TelemetryPacket.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::mesh_radio {

enum class NodeRole : std::uint8_t {
  Client = 0,
  ClientMute = 1,
  Router = 2,
  Repeater = 3,
  RoomServer = 4,
  Sensor = 5,
};

[[nodiscard]] constexpr std::string_view node_role_label(NodeRole role) noexcept {
  switch (role) {
    case NodeRole::Client: return "Client";
    case NodeRole::ClientMute: return "ClientMute";
    case NodeRole::Router: return "Router";
    case NodeRole::Repeater: return "Repeater";
    case NodeRole::RoomServer: return "RoomServer";
    case NodeRole::Sensor: return "Sensor";
  }
  return "Unknown";
}

enum class NodeHardwareModel : std::uint16_t {
  Unknown = 0,
  LilygoTDeckPlus = 1,
  LilygoTBeamSupreme = 2,
  LilygoTLoraPager = 3,
  HeltecWirelessTracker = 4,
  HeltecLora32V3 = 5,
  RakWisBlock4631 = 6,
  SeeedSenseCapT1000E = 7,
  StationG2HighPower = 8,
  GenericEsp32S3Sx1262 = 9,
  GenericNrf52840Sx1262 = 10,
};

struct NodeBatteryInfo {
  std::uint8_t charge_percent{0U};       // 0..100%; 101 indicates external USB power
  std::uint16_t voltage_millivolts{0U};  // e.g. 4120 mV
  bool external_power_present{false};
};

struct NodeKnownPosition {
  static constexpr std::int32_t kMaxLatitudeE7 = 900'000'000;
  static constexpr std::int32_t kMaxLongitudeE7 = 1'800'000'000;

  std::int32_t latitude_e7{0};
  std::int32_t longitude_e7{0};
  std::int32_t altitude_mm{0};
  std::uint16_t precision_radius_meters{0U};
  system::UtcTimestamp fix_timestamp_utc{};

  [[nodiscard]] constexpr bool is_valid() const noexcept {
    return latitude_e7 >= -kMaxLatitudeE7 && latitude_e7 <= kMaxLatitudeE7 &&
           longitude_e7 >= -kMaxLongitudeE7 && longitude_e7 <= kMaxLongitudeE7 &&
           (latitude_e7 != 0 || longitude_e7 != 0);
  }
};

// Unified persistent node record stored in `/sd/sys/mesh/nodedb.dat` across both MeshCore &
// Meshtastic sessions, projected onto chat rosters, remote sensor telemetry views, and
// `Api/Navigation` map overlays.
struct NodeRecord {
  static constexpr std::size_t kShortNameMaxBytes = 4U;
  static constexpr std::size_t kLongNameMaxBytes = 48U;

  NodeIdentity identity{};
  MeshProtocolKind protocol{MeshProtocolKind::Meshtastic};
  foundation::StaticString<kShortNameMaxBytes> short_name{};
  foundation::StaticString<kLongNameMaxBytes> long_name{};
  NodeHardwareModel hardware_model{NodeHardwareModel::Unknown};
  NodeRole role{NodeRole::Client};

  std::uint8_t hops_away{0U};  // 0 = direct RF neighbor
  system::UtcTimestamp last_heard_utc{};
  std::int16_t last_rssi_dbm{-140};
  std::int8_t last_snr_quarter_db{0};

  foundation::Optional<NodeBatteryInfo> battery{};
  foundation::Optional<NodeKnownPosition> last_known_position{};
  foundation::Optional<DevicePowerTelemetry> latest_power_telemetry{};
  foundation::Optional<EnvironmentSensorTelemetry> latest_environment_telemetry{};
  system::UtcTimestamp telemetry_updated_utc{};

  bool is_favorite{false};
  bool is_ignored{false};

  void apply_telemetry_packet(const TelemetryPacket& packet) noexcept {
    telemetry_updated_utc = packet.sampled_at_utc();
    if (const auto* dev = packet.device_power(); dev != nullptr) {
      latest_power_telemetry.emplace(*dev);
      battery.emplace(NodeBatteryInfo{
          dev->battery_charge_percent,
          dev->battery_voltage_mv,
          dev->is_externally_powered(),
      });
    } else if (const auto* env = packet.environment_sensor(); env != nullptr) {
      latest_environment_telemetry.emplace(*env);
    }
  }

  [[nodiscard]] constexpr bool has_environment_telemetry() const noexcept {
    return latest_environment_telemetry.has_value();
  }

  [[nodiscard]] constexpr bool is_direct_neighbor() const noexcept { return hops_away == 0U; }

  [[nodiscard]] constexpr bool is_infrastructure_relay() const noexcept {
    return role == NodeRole::Router || role == NodeRole::Repeater || role == NodeRole::RoomServer;
  }

  [[nodiscard]] constexpr std::int16_t last_snr_tenths_db() const noexcept {
    return static_cast<std::int16_t>((static_cast<std::int32_t>(last_snr_quarter_db) * 10) / 4);
  }

  [[nodiscard]] constexpr foundation::Duration age_at(
      const system::UtcTimestamp& current_utc) const noexcept {
    if (current_utc.unix_seconds <= last_heard_utc.unix_seconds) {
      return foundation::Duration::zero();
    }
    return current_utc - last_heard_utc;
  }

  [[nodiscard]] constexpr bool heard_within(
      const system::UtcTimestamp& current_utc,
      foundation::Duration freshness_window) const noexcept {
    return last_heard_utc.unix_seconds > 0 && age_at(current_utc) <= freshness_window;
  }

  [[nodiscard]] std::string_view effective_display_name() const noexcept {
    if (!long_name.empty()) {
      return long_name.view();
    }
    return short_name.view();
  }
};

}  // namespace gbx::api::mesh_radio
