/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMeshRadio
 * File:   PacketEnvelope.hpp
 *
 * Layer 2 mesh radio protocol, routing, node directory, and packet API header for packet envelope.
 * Primary types: PacketIdTag, PacketPriority, PayloadKind, ChannelBroadcastTarget.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

#include "gbx/Api/MeshRadio/MeshChannelConfig.hpp"
#include "gbx/Api/MeshRadio/MeshProtocol.hpp"
#include "gbx/Api/MeshRadio/NodeIdentity.hpp"
#include "gbx/Api/MeshRadio/RadioRegion.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"
#include "gbx/Foundation/Utf8.hpp"
#include "gbx/Foundation/Variant.hpp"

namespace gbx::api::mesh_radio {

struct PacketIdTag {};
using PacketId = foundation::StrongId<PacketIdTag, std::uint32_t>;

inline constexpr std::uint8_t kMeshtasticMaxHopLimit =
    protocol_descriptor_for(MeshProtocolKind::Meshtastic).max_hop_count;
inline constexpr std::uint8_t kMeshCoreMaxHopLimit =
    protocol_descriptor_for(MeshProtocolKind::MeshCore).max_hop_count;
inline constexpr std::uint8_t kMaxHopLimit = kMeshCoreMaxHopLimit;
inline constexpr std::size_t kMaxPacketPayloadBytes = 232U;

[[nodiscard]] constexpr std::uint8_t max_hop_limit_for_protocol(
    MeshProtocolKind protocol) noexcept {
  return protocol_descriptor_for(protocol).max_hop_count;
}

enum class PacketPriority : std::uint8_t {
  BackgroundTelemetry = 0,
  DefaultStandard = 1,
  InteractiveChat = 2,
  RoutingControl = 3,
  ImmediateAck = 4,
  EmergencyAlert = 5,
};

enum class PayloadKind : std::uint8_t {
  TextMessage = 0,
  Position = 1,
  Telemetry = 2,
  Traceroute = 3,
  NodeInfo = 4,
  RoomPost = 5,
  CustomBinary = 6,
};

struct ChannelBroadcastTarget {
  std::uint8_t channel_index{0U};

  [[nodiscard]] constexpr bool operator==(const ChannelBroadcastTarget&) const noexcept = default;
};

struct DirectNodeTarget {
  NodeIdentity recipient{};
  std::uint8_t channel_hint{0U};

  [[nodiscard]] constexpr bool operator==(const DirectNodeTarget&) const noexcept = default;
};

using PacketDestination = foundation::Variant<ChannelBroadcastTarget, DirectNodeTarget>;

// Self-contained zero-heap inbound/outbound LoRa mesh packet envelope spanning MeshCore &
// Meshtastic framing with protocol-specific hop-limit & MTU validation.
class PacketEnvelope {
 public:
  PacketEnvelope() noexcept = default;

  [[nodiscard]] static PacketEnvelope make_channel_text(
      MeshProtocolKind protocol, std::uint8_t channel_index, std::string_view utf8_message,
      std::uint8_t hop_limit = 3U, bool want_ack = false) noexcept {
    PacketEnvelope env{};
    env.protocol_ = protocol;
    env.destination_ = PacketDestination{ChannelBroadcastTarget{channel_index}};
    const std::uint8_t max_hops = max_hop_limit_for_protocol(protocol);
    env.hop_limit_ = (hop_limit <= max_hops) ? hop_limit : max_hops;
    env.hop_start_ = env.hop_limit_;
    env.want_ack_ = want_ack;
    env.priority_ = PacketPriority::InteractiveChat;
    env.payload_kind_ = PayloadKind::TextMessage;
    (void)env.set_utf8_payload(utf8_message);
    return env;
  }

  [[nodiscard]] static PacketEnvelope make_direct_text(
      MeshProtocolKind protocol, const NodeIdentity& recipient, std::string_view utf8_message,
      bool want_ack = true, std::uint8_t hop_limit = 3U) noexcept {
    PacketEnvelope env{};
    env.protocol_ = protocol;
    env.destination_ = PacketDestination{DirectNodeTarget{recipient, 0U}};
    const std::uint8_t max_hops = max_hop_limit_for_protocol(protocol);
    env.hop_limit_ = (hop_limit <= max_hops) ? hop_limit : max_hops;
    env.hop_start_ = env.hop_limit_;
    env.want_ack_ = want_ack;
    env.priority_ = PacketPriority::InteractiveChat;
    env.payload_kind_ = PayloadKind::TextMessage;
    (void)env.set_utf8_payload(utf8_message);
    return env;
  }

  constexpr PacketEnvelope& set_packet_id(PacketId id) noexcept {
    packet_id_ = id;
    return *this;
  }

  constexpr PacketEnvelope& set_protocol(MeshProtocolKind protocol) noexcept {
    protocol_ = protocol;
    return *this;
  }

  constexpr PacketEnvelope& set_sender(const NodeIdentity& sender) noexcept {
    sender_ = sender;
    return *this;
  }

  PacketEnvelope& set_destination(const PacketDestination& destination) noexcept {
    destination_ = destination;
    return *this;
  }

  constexpr PacketEnvelope& set_hop_limit(std::uint8_t hops) noexcept {
    hop_limit_ = hops;
    if (hop_start_ < hops) {
      hop_start_ = hops;
    }
    return *this;
  }

  constexpr PacketEnvelope& set_hop_start(std::uint8_t initial_hops) noexcept {
    hop_start_ = initial_hops;
    return *this;
  }

  constexpr PacketEnvelope& set_want_ack(bool requested) noexcept {
    want_ack_ = requested;
    return *this;
  }

  constexpr PacketEnvelope& set_priority(PacketPriority priority) noexcept {
    priority_ = priority;
    return *this;
  }

  constexpr PacketEnvelope& set_payload_kind(PayloadKind kind) noexcept {
    payload_kind_ = kind;
    return *this;
  }

  constexpr PacketEnvelope& set_timestamp_utc(const system::UtcTimestamp& ts) noexcept {
    timestamp_utc_ = ts;
    return *this;
  }

  constexpr PacketEnvelope& set_rx_signal(std::int16_t rssi_dbm,
                                          std::int8_t snr_quarter_db) noexcept {
    rx_rssi_dbm_ = rssi_dbm;
    rx_snr_quarter_db_ = snr_quarter_db;
    return *this;
  }

  [[nodiscard]] foundation::Status set_binary_payload(
      std::span<const std::uint8_t> raw_bytes) noexcept {
    const std::size_t max_allowed =
        protocol_descriptor_for(protocol_).max_application_payload_bytes;
    const std::size_t cap =
        (max_allowed <= kMaxPacketPayloadBytes) ? max_allowed : kMaxPacketPayloadBytes;
    if (raw_bytes.size() > cap) {
      payload_overflowed_ = true;
      return make_mesh_radio_status(MeshRadioError::PayloadTooLarge);
    }
    if (!raw_bytes.empty()) {
      std::memcpy(payload_.data(), raw_bytes.data(), raw_bytes.size());
    }
    payload_length_ = static_cast<std::uint16_t>(raw_bytes.size());
    payload_overflowed_ = false;
    return foundation::Status::ok();
  }

  // Validates full Latin + Cyrillic UTF-8 integrity before staging text into the radio envelope.
  [[nodiscard]] foundation::Status set_utf8_payload(std::string_view utf8_text) noexcept {
    std::size_t pos = 0U;
    while (pos < utf8_text.size()) {
      const auto decoded = foundation::utf8::decode_one(utf8_text.substr(pos));
      if (!decoded.valid || decoded.byte_length == 0U) {
        return foundation::StatusCode::MalformedPayload;
      }
      pos += decoded.byte_length;
    }
    return set_binary_payload(std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(utf8_text.data()), utf8_text.size()});
  }

  [[nodiscard]] constexpr PacketId packet_id() const noexcept { return packet_id_; }
  [[nodiscard]] constexpr MeshProtocolKind protocol() const noexcept { return protocol_; }
  [[nodiscard]] constexpr const NodeIdentity& sender() const noexcept { return sender_; }
  [[nodiscard]] constexpr const PacketDestination& destination() const noexcept {
    return destination_;
  }
  [[nodiscard]] constexpr std::uint8_t hop_limit() const noexcept { return hop_limit_; }
  [[nodiscard]] constexpr std::uint8_t hop_start() const noexcept { return hop_start_; }
  [[nodiscard]] constexpr std::uint8_t max_protocol_hops() const noexcept {
    return max_hop_limit_for_protocol(protocol_);
  }
  [[nodiscard]] constexpr std::uint8_t hops_travelled() const noexcept {
    return (hop_start_ >= hop_limit_) ? static_cast<std::uint8_t>(hop_start_ - hop_limit_) : 0U;
  }
  [[nodiscard]] constexpr bool want_ack() const noexcept { return want_ack_; }
  [[nodiscard]] constexpr PacketPriority priority() const noexcept { return priority_; }
  [[nodiscard]] constexpr PayloadKind payload_kind() const noexcept { return payload_kind_; }
  [[nodiscard]] constexpr const system::UtcTimestamp& timestamp_utc() const noexcept {
    return timestamp_utc_;
  }
  [[nodiscard]] constexpr std::int16_t rx_rssi_dbm() const noexcept { return rx_rssi_dbm_; }
  [[nodiscard]] constexpr std::int8_t rx_snr_quarter_db() const noexcept {
    return rx_snr_quarter_db_;
  }

  [[nodiscard]] constexpr bool is_broadcast() const noexcept {
    return destination_.index() == PacketDestination::index_of_type<ChannelBroadcastTarget>();
  }

  [[nodiscard]] constexpr bool is_direct() const noexcept {
    return destination_.index() == PacketDestination::index_of_type<DirectNodeTarget>();
  }

  [[nodiscard]] std::span<const std::uint8_t> payload_bytes() const noexcept {
    const std::size_t len =
        (payload_length_ <= kMaxPacketPayloadBytes) ? payload_length_ : kMaxPacketPayloadBytes;
    return std::span<const std::uint8_t>{payload_.data(), len};
  }

  [[nodiscard]] foundation::Expected<std::string_view> payload_as_utf8() const noexcept {
    const auto bytes = payload_bytes();
    const std::string_view sv{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    std::size_t pos = 0U;
    while (pos < sv.size()) {
      const auto decoded = foundation::utf8::decode_one(sv.substr(pos));
      if (!decoded.valid || decoded.byte_length == 0U) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
      }
      pos += decoded.byte_length;
    }
    return sv;
  }

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (payload_overflowed_) {
      return make_mesh_radio_status(MeshRadioError::PayloadTooLarge);
    }
    const std::uint8_t max_hops = max_hop_limit_for_protocol(protocol_);
    if (hop_limit_ > max_hops || hop_start_ > max_hops) {
      return foundation::StatusCode::OutOfRange;
    }
    if (const auto* bcast = destination_.get_if<ChannelBroadcastTarget>(); bcast != nullptr) {
      if (bcast->channel_index >= kMaxMeshChannelSlots) {
        return make_mesh_radio_status(MeshRadioError::ChannelSlotInvalid);
      }
    } else if (const auto* direct = destination_.get_if<DirectNodeTarget>(); direct != nullptr) {
      if (!direct->recipient.is_valid()) {
        return foundation::StatusCode::InvalidArgument;
      }
    }
    const std::size_t max_allowed =
        protocol_descriptor_for(protocol_).max_application_payload_bytes;
    if (payload_length_ > max_allowed || payload_length_ > kMaxPacketPayloadBytes) {
      return make_mesh_radio_status(MeshRadioError::PayloadTooLarge);
    }
    return foundation::Status::ok();
  }

 private:
  PacketId packet_id_{};
  MeshProtocolKind protocol_{MeshProtocolKind::Meshtastic};
  NodeIdentity sender_{};
  PacketDestination destination_{ChannelBroadcastTarget{0U}};
  std::uint8_t hop_limit_{3U};
  std::uint8_t hop_start_{3U};
  bool want_ack_{false};
  bool payload_overflowed_{false};
  PacketPriority priority_{PacketPriority::DefaultStandard};
  PayloadKind payload_kind_{PayloadKind::TextMessage};
  system::UtcTimestamp timestamp_utc_{};
  std::int16_t rx_rssi_dbm_{-140};
  std::int8_t rx_snr_quarter_db_{0};
  std::uint16_t payload_length_{0U};
  alignas(4) std::array<std::uint8_t, kMaxPacketPayloadBytes> payload_{};
};

static_assert(kMeshtasticMaxHopLimit == 7U);
static_assert(kMeshCoreMaxHopLimit == 64U);

}  // namespace gbx::api::mesh_radio
