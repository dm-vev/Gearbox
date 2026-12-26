/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMeshRadio
 * File:   MeshProtocol.hpp
 *
 * Layer 2 mesh radio protocol, routing, node directory, and packet API header for mesh protocol.
 * Primary types: MeshProtocolKind, ProtocolCapabilityFlag, AddressingFormat, ProtocolDescriptor.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Api/MeshRadio/ModemPreset.hpp"
#include "gbx/Api/MeshRadio/RadioRegion.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::mesh_radio {

// Dual-stack LoRa mesh protocols sharing the single T-Deck Plus Semtech SX1262 transceiver.
enum class MeshProtocolKind : std::uint8_t {
  MeshCore = 0,
  Meshtastic = 1,
};

[[nodiscard]] constexpr MeshProtocolKind opposite_mesh_protocol(MeshProtocolKind kind) noexcept {
  return (kind == MeshProtocolKind::MeshCore) ? MeshProtocolKind::Meshtastic
                                              : MeshProtocolKind::MeshCore;
}

enum class ProtocolCapabilityFlag : std::uint32_t {
  None = 0U,
  DirectNodeMessaging = (1U << 0),
  MultiChannelBroadcast = (1U << 1),
  PublicKeyDirectEncryption = (1U << 2),
  DeterministicSourceRouting = (1U << 3),
  ManagedFloodRelay = (1U << 4),
  OfflineRoomServerSync = (1U << 5),
  DeferredRouterHistory = (1U << 6),
  PositionBeaconing = (1U << 7),
  DeviceTelemetry = (1U << 8),
  MultiHopTraceroute = (1U << 9),
  NeighborGraphTelemetry = (1U << 10),
};

using ProtocolCapabilities = foundation::Flags<ProtocolCapabilityFlag>;

enum class AddressingFormat : std::uint8_t {
  Ed25519PublicKeyPrefix = 0,  // MeshCore 32-byte Ed25519 public key + 1-byte repeater path hash
  NodeNumber32Hex = 1,         // Meshtastic 32-bit node ID (`!xxxxxxxx`) + X25519 PKI
};

struct ProtocolDescriptor {
  MeshProtocolKind kind{MeshProtocolKind::MeshCore};
  std::string_view display_name{"MeshCore"};
  std::string_view short_badge{"MC"};  // 2-char badge rendered on status bar & map pins
  AddressingFormat addressing_format{AddressingFormat::Ed25519PublicKeyPrefix};
  ModemPresetKind default_modem_preset{ModemPresetKind::MeshCoreStandard};
  std::size_t max_application_payload_bytes{184U};
  std::uint8_t max_hop_count{64U};
  ProtocolCapabilities capabilities{};
};

[[nodiscard]] constexpr ProtocolDescriptor protocol_descriptor_for(MeshProtocolKind kind) noexcept {
  switch (kind) {
    case MeshProtocolKind::MeshCore:
      return ProtocolDescriptor{
          MeshProtocolKind::MeshCore,
          "MeshCore",
          "MC",
          AddressingFormat::Ed25519PublicKeyPrefix,
          ModemPresetKind::MeshCoreStandard,
          184U,
          64U,  // MeshCore v1 supports up to 64 1-byte repeater path hashes
          ProtocolCapabilities{ProtocolCapabilityFlag::DirectNodeMessaging} |
              ProtocolCapabilities{ProtocolCapabilityFlag::MultiChannelBroadcast} |
              ProtocolCapabilities{ProtocolCapabilityFlag::PublicKeyDirectEncryption} |
              ProtocolCapabilities{ProtocolCapabilityFlag::DeterministicSourceRouting} |
              ProtocolCapabilities{ProtocolCapabilityFlag::ManagedFloodRelay} |
              ProtocolCapabilities{ProtocolCapabilityFlag::OfflineRoomServerSync} |
              ProtocolCapabilities{ProtocolCapabilityFlag::PositionBeaconing} |
              ProtocolCapabilities{ProtocolCapabilityFlag::DeviceTelemetry} |
              ProtocolCapabilities{ProtocolCapabilityFlag::MultiHopTraceroute},
      };
    case MeshProtocolKind::Meshtastic:
      return ProtocolDescriptor{
          MeshProtocolKind::Meshtastic,
          "Meshtastic",
          "MT",
          AddressingFormat::NodeNumber32Hex,
          ModemPresetKind::LongFast,
          232U,
          7U,  // Meshtastic 3-bit `hop_limit` wire field (`0..7`)
          ProtocolCapabilities{ProtocolCapabilityFlag::DirectNodeMessaging} |
              ProtocolCapabilities{ProtocolCapabilityFlag::MultiChannelBroadcast} |
              ProtocolCapabilities{ProtocolCapabilityFlag::PublicKeyDirectEncryption} |
              ProtocolCapabilities{ProtocolCapabilityFlag::ManagedFloodRelay} |
              ProtocolCapabilities{ProtocolCapabilityFlag::DeferredRouterHistory} |
              ProtocolCapabilities{ProtocolCapabilityFlag::PositionBeaconing} |
              ProtocolCapabilities{ProtocolCapabilityFlag::DeviceTelemetry} |
              ProtocolCapabilities{ProtocolCapabilityFlag::MultiHopTraceroute} |
              ProtocolCapabilities{ProtocolCapabilityFlag::NeighborGraphTelemetry},
      };
  }
  return ProtocolDescriptor{};
}

// Instantaneous physical & MAC state of the SX1262 transceiver.
enum class RadioLinkState : std::uint8_t {
  PoweredOff = 0,
  DisabledByAirplaneProfile = 1,
  BackgroundCadReceive = 2,
  ContinuousReceive = 3,
  DemodulatingPacket = 4,
  WaitingCadClearChannel = 5,
  TransmittingPacket = 6,
  DutyCycleThrottled = 7,
  HotSwitchingProtocol = 8,
  HardwareFault = 9,
};

// Snapshot of active LoRa radio telemetry, signal quality, and airtime utilization.
struct RadioStateSummary {
  MeshProtocolKind active_protocol{MeshProtocolKind::Meshtastic};
  MeshProtocolKind paused_protocol{MeshProtocolKind::MeshCore};
  RadioRegionCode region{RadioRegionCode::Unset};
  ModemPresetKind modem_preset{ModemPresetKind::LongFast};
  std::uint32_t center_frequency_hz{0U};
  std::int8_t configured_tx_power_dbm{0};
  RadioLinkState link_state{RadioLinkState::PoweredOff};

  std::int16_t last_rssi_dbm{-140};
  std::int8_t last_snr_quarter_db{0};  // SX1262 reports SNR in 0.25 dB increments
  std::int16_t ambient_noise_floor_dbm{-120};

  std::uint16_t channel_utilization_permille{0U};  // 0..1000 -> 0.0%..100.0%
  std::uint16_t tx_airtime_permille{0U};           // 0..1000 -> 0.0%..100.0%

  std::uint32_t rx_packets_ok{0U};
  std::uint32_t tx_packets_sent{0U};
  std::uint32_t rx_crc_errors{0U};
  foundation::MonotonicTime sampled_at{};

  [[nodiscard]] constexpr bool is_radio_online() const noexcept {
    return link_state != RadioLinkState::PoweredOff &&
           link_state != RadioLinkState::DisabledByAirplaneProfile &&
           link_state != RadioLinkState::HardwareFault;
  }

  // Last packet SNR converted to tenths of a dB (`-25` = -2.5 dB, `85` = +8.5 dB).
  [[nodiscard]] constexpr std::int16_t last_snr_tenths_db() const noexcept {
    return static_cast<std::int16_t>((static_cast<std::int32_t>(last_snr_quarter_db) * 10) / 4);
  }

  [[nodiscard]] constexpr std::uint8_t channel_utilization_percent() const noexcept {
    const std::uint16_t pct = static_cast<std::uint16_t>((channel_utilization_permille + 5U) / 10U);
    return (pct > 100U) ? static_cast<std::uint8_t>(100U) : static_cast<std::uint8_t>(pct);
  }

  [[nodiscard]] constexpr std::uint8_t tx_airtime_percent() const noexcept {
    const std::uint16_t pct = static_cast<std::uint16_t>((tx_airtime_permille + 5U) / 10U);
    return (pct > 100U) ? static_cast<std::uint8_t>(100U) : static_cast<std::uint8_t>(pct);
  }

  // 0..4 signal bars heuristic combining RSSI and LoRa SNR for the 320x240 status bar.
  [[nodiscard]] constexpr std::uint8_t signal_bars() const noexcept {
    if (!is_radio_online()) {
      return 0U;
    }
    if (last_rssi_dbm >= -95 && last_snr_quarter_db >= 20) {
      return 4U;
    }
    if (last_rssi_dbm >= -108 && last_snr_quarter_db >= 0) {
      return 3U;
    }
    if (last_rssi_dbm >= -118 && last_snr_quarter_db >= -30) {
      return 2U;
    }
    if (last_rssi_dbm > -135) {
      return 1U;
    }
    return 0U;
  }
};

static_assert(protocol_descriptor_for(MeshProtocolKind::MeshCore).short_badge == "MC");
static_assert(protocol_descriptor_for(MeshProtocolKind::MeshCore).max_hop_count == 64U);
static_assert(protocol_descriptor_for(MeshProtocolKind::Meshtastic).short_badge == "MT");
static_assert(protocol_descriptor_for(MeshProtocolKind::Meshtastic).max_hop_count == 7U);

}  // namespace gbx::api::mesh_radio
