/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMeshRadio
 * File:   DeliveryReceipt.hpp
 *
 * Layer 2 mesh radio protocol, routing, node directory, and packet API header for delivery receipt.
 * Primary types: DeliveryStage, DeliveryReceipt.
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
#include "gbx/Api/MeshRadio/PacketEnvelope.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::mesh_radio {

// Fine-grained end-to-end LoRa mesh delivery lifecycle from offline SD outbox queueing through
// CAD channel access, neighbor implicit relay overhearing, and cryptographic recipient ACK.
enum class DeliveryStage : std::uint8_t {
  QueuedOffline = 0,
  WaitingForCadClearChannel = 1,
  TransmittedOverAir = 2,
  RelayedHeardByNeighbor = 3,
  AcknowledgedByRecipient = 4,
  DutyCycleDeferred = 5,
  MaxRetransmissionsExceeded = 6,
  DecryptionFailed = 7,
};

[[nodiscard]] constexpr std::string_view delivery_stage_name(DeliveryStage stage) noexcept {
  switch (stage) {
    case DeliveryStage::QueuedOffline: return "QueuedOffline";
    case DeliveryStage::WaitingForCadClearChannel: return "WaitingForCadClearChannel";
    case DeliveryStage::TransmittedOverAir: return "TransmittedOverAir";
    case DeliveryStage::RelayedHeardByNeighbor: return "RelayedHeardByNeighbor";
    case DeliveryStage::AcknowledgedByRecipient: return "AcknowledgedByRecipient";
    case DeliveryStage::DutyCycleDeferred: return "DutyCycleDeferred";
    case DeliveryStage::MaxRetransmissionsExceeded: return "MaxRetransmissionsExceeded";
    case DeliveryStage::DecryptionFailed: return "DecryptionFailed";
  }
  return "Unknown";
}

struct DeliveryReceipt {
  PacketId packet_id{};
  MeshProtocolKind protocol{MeshProtocolKind::Meshtastic};
  DeliveryStage stage{DeliveryStage::QueuedOffline};
  NodeIdentity reporting_node{};
  std::uint8_t hop_count{0U};
  std::uint8_t transmission_attempts{0U};
  std::uint32_t round_trip_time_ms{0U};
  std::int8_t ack_snr_quarter_db{0};
  std::int16_t ack_rssi_dbm{-140};
  system::UtcTimestamp updated_at_utc{};
  foundation::Status detail_status{foundation::Status::ok()};

  [[nodiscard]] constexpr bool is_confirmed_delivered() const noexcept {
    return stage == DeliveryStage::AcknowledgedByRecipient;
  }

  [[nodiscard]] constexpr bool is_heard_on_mesh() const noexcept {
    return stage == DeliveryStage::RelayedHeardByNeighbor ||
           stage == DeliveryStage::AcknowledgedByRecipient;
  }

  [[nodiscard]] constexpr bool is_permanent_failure() const noexcept {
    return stage == DeliveryStage::MaxRetransmissionsExceeded ||
           stage == DeliveryStage::DecryptionFailed;
  }

  [[nodiscard]] constexpr bool is_terminal() const noexcept {
    return is_confirmed_delivered() || is_permanent_failure();
  }

  [[nodiscard]] constexpr std::int16_t ack_snr_tenths_db() const noexcept {
    return static_cast<std::int16_t>((static_cast<std::int32_t>(ack_snr_quarter_db) * 10) / 4);
  }
};

}  // namespace gbx::api::mesh_radio
