/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiIpc
 * File:   EventTopic.hpp
 *
 * Layer 2 inter-process messaging, RPC, pulse, and event-bus API header for event topic.
 * Primary types: TopicIdTag, DeliveryQos, RetainedStatePolicy, EventDeliveryEnvelope.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <type_traits>

#include "gbx/Api/Ipc/MessageHeader.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Hash.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::ipc {

// Fixed 32-byte broker->subscriber wire prefix carrying the original publisher's ProcessId,
// full 64-bit monotonic topic sequence number, publication timestamp, and topic ID inside each
// 2048-byte (`kMaxAsyncMessageBytes`) async Channel packet.
inline constexpr std::size_t kEventDeliveryEnvelopeBytes = 32U;
inline constexpr std::uint32_t kMaxEventPayloadBytes =
    kMaxAsyncMessageBytes - static_cast<std::uint32_t>(kEventDeliveryEnvelopeBytes);

struct TopicIdTag {};
using TopicId = foundation::StrongId<TopicIdTag, std::uint64_t>;

// Computes a deterministic compile-time 64-bit FNV-1a `TopicId` from a hierarchical topic name
// (e.g. `"gbx.power.battery_state"`, `"gbx.radio.mesh_packet_received"`).
[[nodiscard]] constexpr TopicId topic_id_from_name(std::string_view topic_name) noexcept {
  if (topic_name.empty()) {
    return TopicId::invalid();
  }
  const std::uint64_t raw_hash = foundation::hash_fnv1a_64(topic_name);
  return TopicId{raw_hash != 0ULL ? raw_hash : 1ULL};
}

// Subscriber queue overflow policy when a slow consumer falls behind bursty event publishers.
enum class DeliveryQos : std::uint8_t {
  DropOldest = 0,  // Evicts oldest unread sample so subscriber always sees freshest telemetry
  DropNewest = 1,  // Rejects incoming sample when subscriber ring is full
  Reliable = 2,    // Backpressures publisher up to deadline without silently dropping events
};

// Broker retention semantics for late-joining subscribers (e.g. active theme, locale, GNSS fix).
enum class RetainedStatePolicy : std::uint8_t {
  Volatile = 0,                 // Only live publications after subscription are delivered
  RetainLatestPerTopic = 1,     // Broker caches and immediately delivers latest snapshot on join
  RetainLatestPerPublisher = 2  // Broker retains latest snapshot keyed by publisher ProcessId
};

// 32-byte little-endian EventBus delivery header prepended by the EventBus Broker to each
// subscriber `Channel` packet so `PublishedEvent::publisher_process_id` preserves the kernel-
// authenticated original publisher PID rather than the Broker daemon's forwarding PID.
struct EventDeliveryEnvelope {
  static constexpr std::size_t kWireSizeBytes = kEventDeliveryEnvelopeBytes;

  TopicId topic_id{};
  std::uint64_t sequence_number{0ULL};
  system::ProcessId publisher_process_id{};
  SchemaVersion schema_version{1U};
  std::uint16_t payload_bytes{0U};
  foundation::MonotonicTime published_at{};

  constexpr void encode_little_endian(
      std::span<std::uint8_t, kWireSizeBytes> out_wire) const noexcept {
    foundation::write_little_endian_u64(out_wire.data() + 0U, topic_id.raw());
    foundation::write_little_endian_u64(out_wire.data() + 8U, sequence_number);
    foundation::write_little_endian_u32(out_wire.data() + 16U, publisher_process_id.raw());
    foundation::write_little_endian_u16(out_wire.data() + 20U, schema_version);
    foundation::write_little_endian_u16(out_wire.data() + 22U, payload_bytes);
    foundation::write_little_endian_u64(out_wire.data() + 24U, published_at.nanoseconds());
  }

  [[nodiscard]] static constexpr foundation::Expected<EventDeliveryEnvelope> decode_little_endian(
      std::span<const std::uint8_t> wire_bytes) noexcept {
    if (wire_bytes.size() < kWireSizeBytes) {
      return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    EventDeliveryEnvelope env{};
    env.topic_id = TopicId{foundation::read_little_endian_u64(wire_bytes.data() + 0U)};
    env.sequence_number = foundation::read_little_endian_u64(wire_bytes.data() + 8U);
    env.publisher_process_id =
        system::ProcessId{foundation::read_little_endian_u32(wire_bytes.data() + 16U)};
    env.schema_version = foundation::read_little_endian_u16(wire_bytes.data() + 20U);
    env.payload_bytes = foundation::read_little_endian_u16(wire_bytes.data() + 22U);
    env.published_at =
        foundation::MonotonicTime{foundation::read_little_endian_u64(wire_bytes.data() + 24U)};
    if (!env.topic_id.is_valid() || env.schema_version == 0U ||
        env.payload_bytes > kMaxEventPayloadBytes) {
      return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    return env;
  }

  [[nodiscard]] constexpr bool operator==(const EventDeliveryEnvelope&) const noexcept = default;
};

// Runtime registration contract describing a system or environment pub-sub topic.
class EventTopicDescriptor {
 public:
  static constexpr std::size_t kMaxTopicNameBytes = 63U;
  static constexpr std::uint16_t kDefaultMaxPayloadBytes = 256U;
  static constexpr std::uint16_t kDefaultQueueDepth = 16U;

  EventTopicDescriptor() noexcept = default;

  explicit EventTopicDescriptor(
      std::string_view canonical_name,
      SchemaVersion version = 1U,
      DeliveryQos qos = DeliveryQos::DropOldest,
      RetainedStatePolicy retention = RetainedStatePolicy::Volatile) noexcept
      : topic_id_(topic_id_from_name(canonical_name)),
        schema_version_(version),
        delivery_qos_(qos),
        retained_policy_(retention) {
    name_valid_ = name_.assign(canonical_name) && (name_.size() == canonical_name.size());
  }

  EventTopicDescriptor& set_delivery_qos(DeliveryQos qos) noexcept {
    delivery_qos_ = qos;
    return *this;
  }

  EventTopicDescriptor& set_retained_policy(RetainedStatePolicy policy) noexcept {
    retained_policy_ = policy;
    return *this;
  }

  EventTopicDescriptor& set_max_payload_bytes(std::uint16_t max_bytes) noexcept {
    max_payload_bytes_ = max_bytes;
    return *this;
  }

  EventTopicDescriptor& set_default_queue_depth(std::uint16_t depth) noexcept {
    default_queue_depth_ = depth;
    return *this;
  }

  EventTopicDescriptor& require_publish_capability(
      system::ProcessCapabilityMask capability_mask) noexcept {
    publish_capability_ = capability_mask;
    return *this;
  }

  EventTopicDescriptor& require_subscribe_capability(
      system::ProcessCapabilityMask capability_mask) noexcept {
    subscribe_capability_ = capability_mask;
    return *this;
  }

  [[nodiscard]] TopicId id() const noexcept { return topic_id_; }
  [[nodiscard]] std::string_view name() const noexcept { return name_.view(); }
  [[nodiscard]] SchemaVersion schema_version() const noexcept { return schema_version_; }
  [[nodiscard]] DeliveryQos delivery_qos() const noexcept { return delivery_qos_; }
  [[nodiscard]] RetainedStatePolicy retained_policy() const noexcept { return retained_policy_; }
  [[nodiscard]] std::uint16_t max_payload_bytes() const noexcept { return max_payload_bytes_; }
  [[nodiscard]] std::uint16_t default_queue_depth() const noexcept { return default_queue_depth_; }
  [[nodiscard]] system::ProcessCapabilityMask publish_capability() const noexcept {
    return publish_capability_;
  }
  [[nodiscard]] system::ProcessCapabilityMask subscribe_capability() const noexcept {
    return subscribe_capability_;
  }

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (!name_valid_ || name_.empty() || !topic_id_.is_valid()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (schema_version_ == 0U || schema_version_ > MessageHeader::kMaxWireSchemaVersion ||
        max_payload_bytes_ == 0U || default_queue_depth_ == 0U) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (max_payload_bytes_ > kMaxEventPayloadBytes) {
      return foundation::StatusCode::MessageTooLarge;
    }
    return foundation::Status::ok();
  }

 private:
  TopicId topic_id_{};
  foundation::StaticString<kMaxTopicNameBytes> name_{};
  bool name_valid_{false};
  SchemaVersion schema_version_{1U};
  DeliveryQos delivery_qos_{DeliveryQos::DropOldest};
  RetainedStatePolicy retained_policy_{RetainedStatePolicy::Volatile};
  std::uint16_t max_payload_bytes_{kDefaultMaxPayloadBytes};
  std::uint16_t default_queue_depth_{kDefaultQueueDepth};
  system::ProcessCapabilityMask publish_capability_{};
  system::ProcessCapabilityMask subscribe_capability_{};
};

// Compile-time strongly-typed topic contract binding a fixed topic ID, wire payload struct, and QoS.
template <typename PayloadStruct, SchemaVersion Version = 1U,
          DeliveryQos DefaultQos = DeliveryQos::DropOldest,
          RetainedStatePolicy DefaultRetention = RetainedStatePolicy::Volatile>
requires(std::is_trivially_copyable_v<PayloadStruct> && !std::is_pointer_v<PayloadStruct> &&
         Version >= 1U && Version <= MessageHeader::kMaxWireSchemaVersion &&
         sizeof(PayloadStruct) <= kMaxEventPayloadBytes)
struct TypedEventTopic {
  using PayloadType = PayloadStruct;

  TopicId id{};
  std::string_view canonical_name{};

  [[nodiscard]] static constexpr TypedEventTopic from_name(std::string_view name_literal) noexcept {
    return TypedEventTopic{topic_id_from_name(name_literal), name_literal};
  }

  [[nodiscard]] static constexpr SchemaVersion schema_version() noexcept { return Version; }
  [[nodiscard]] static constexpr DeliveryQos delivery_qos() noexcept { return DefaultQos; }
  [[nodiscard]] static constexpr RetainedStatePolicy retained_policy() noexcept {
    return DefaultRetention;
  }

  [[nodiscard]] EventTopicDescriptor to_descriptor() const noexcept {
    EventTopicDescriptor desc{canonical_name, Version, DefaultQos, DefaultRetention};
    const std::size_t max_wire =
        (sizeof(PayloadStruct) + 64U <= kMaxEventPayloadBytes)
            ? (sizeof(PayloadStruct) + 64U)
            : static_cast<std::size_t>(kMaxEventPayloadBytes);
    desc.set_max_payload_bytes(static_cast<std::uint16_t>(max_wire));
    return desc;
  }
};

static_assert(kEventDeliveryEnvelopeBytes + kMaxEventPayloadBytes == kMaxAsyncMessageBytes);
static_assert(EventDeliveryEnvelope::kWireSizeBytes == 32U);
static_assert(topic_id_from_name("gbx.system.battery").is_valid());
static_assert(topic_id_from_name("gbx.system.battery") !=
              topic_id_from_name("gbx.system.storage"));
static_assert(!topic_id_from_name("").is_valid());

}  // namespace gbx::api::ipc
