/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMeshRadio
 * File:   MeshMessagingClient.hpp
 *
 * Layer 2 mesh radio protocol, routing, node directory, and packet API header for mesh messaging client.
 * Primary types: ConversationTarget, MeshChatMessage, ConversationHistoryQuery, BackgroundRxStrategy.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Ipc/EventBusClient.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/MeshRadio/DeliveryReceipt.hpp"
#include "gbx/Api/MeshRadio/MeshChannelConfig.hpp"
#include "gbx/Api/MeshRadio/MeshProtocol.hpp"
#include "gbx/Api/MeshRadio/NodeIdentity.hpp"
#include "gbx/Api/MeshRadio/PacketEnvelope.hpp"
#include "gbx/Api/MeshRadio/PositionBeacon.hpp"
#include "gbx/Api/MeshRadio/TelemetryPacket.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/FixedVector.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/ScatterBuffer.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Foundation/Variant.hpp"

namespace gbx::api::mesh_radio {

inline constexpr std::string_view kIncomingMeshMessagesTopicName = "mesh_radio.incoming_messages";
inline constexpr std::string_view kPositionBeaconsTopicName = "mesh_radio.position_beacons";
inline constexpr std::string_view kTelemetryPacketsTopicName = "mesh_radio.telemetry_packets";

// Identifies either a 1:1 encrypted peer thread or a shared channel slot conversation on SD.
struct ConversationTarget {
  MeshProtocolKind protocol{MeshProtocolKind::Meshtastic};
  PacketDestination destination{ChannelBroadcastTarget{0U}};

  [[nodiscard]] static ConversationTarget for_channel(
      MeshProtocolKind protocol, std::uint8_t channel_index) noexcept {
    return ConversationTarget{protocol, PacketDestination{ChannelBroadcastTarget{channel_index}}};
  }

  [[nodiscard]] static ConversationTarget for_direct_peer(
      MeshProtocolKind protocol, const NodeIdentity& peer) noexcept {
    return ConversationTarget{protocol, PacketDestination{DirectNodeTarget{peer, 0U}}};
  }

  [[nodiscard]] constexpr bool is_direct_peer() const noexcept {
    return destination.index() == PacketDestination::index_of_type<DirectNodeTarget>();
  }

  [[nodiscard]] constexpr bool is_channel_broadcast() const noexcept {
    return destination.index() == PacketDestination::index_of_type<ChannelBroadcastTarget>();
  }
};

// Persistent chat message stored inside `/sd/sys/mesh/conversations/` with full Cyrillic/Latin
// UTF-8 fidelity and live `DeliveryStage` tracking.
struct MeshChatMessage {
  std::uint64_t journal_sequence_id{0ULL};
  PacketId packet_id{};
  ConversationTarget conversation{};
  NodeIdentity sender{};
  bool sent_by_local_user{false};
  DeliveryStage delivery_stage{DeliveryStage::QueuedOffline};
  system::UtcTimestamp timestamp_utc{};
  std::int16_t rx_rssi_dbm{-140};
  std::int8_t rx_snr_quarter_db{0};
  std::uint8_t hops_travelled{0U};
  foundation::Optional<PacketId> reply_to_packet_id{};
  foundation::StaticString<kMaxPacketPayloadBytes> utf8_body{};
};

struct ConversationHistoryQuery {
  ConversationTarget conversation{};
  std::uint64_t before_journal_sequence_id{0ULL};  // 0 = fetch most recent page
  std::uint16_t max_count{32U};
};

// SX1262 background receive duty-cycle policy balancing instant wake-on-LoRa responsiveness
// against 2000 mAh LiPo battery life across Gearbox6 Normal / Outdoor / Eco profiles.
enum class BackgroundRxStrategy : std::uint8_t {
  ContinuousRxLowLatency = 0,
  HardwareCadDutyCycle = 1,
  EcoLongPreambleSleep = 2,
};

struct DutyCycleRxConfig {
  BackgroundRxStrategy strategy{BackgroundRxStrategy::HardwareCadDutyCycle};
  std::uint16_t sleep_interval_ms{20U};
  std::uint8_t cad_symbol_count{4U};  // 1, 2, 4, 8, or 16 LoRa CAD symbols
  bool wake_system_from_light_sleep{true};

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    const bool valid_symbols = (cad_symbol_count == 1U || cad_symbol_count == 2U ||
                                cad_symbol_count == 4U || cad_symbol_count == 8U ||
                                cad_symbol_count == 16U);
    if (!valid_symbols) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (strategy != BackgroundRxStrategy::ContinuousRxLowLatency && sleep_interval_ms == 0U) {
      return foundation::StatusCode::InvalidArgument;
    }
    return foundation::Status::ok();
  }
};

// Over-the-air position beacon reception event published on `kPositionBeaconsTopicName`.
struct ReceivedPositionBeaconEvent {
  MeshProtocolKind protocol{MeshProtocolKind::Meshtastic};
  NodeIdentity sender{};
  std::uint8_t channel_index{0U};
  std::uint8_t hops_travelled{0U};
  std::int16_t rx_rssi_dbm{-140};
  std::int8_t rx_snr_quarter_db{0};
  PositionBeacon beacon{};
};

// Over-the-air device power or environmental sensor telemetry reception event published on
// `kTelemetryPacketsTopicName`.
struct ReceivedTelemetryEvent {
  MeshProtocolKind protocol{MeshProtocolKind::Meshtastic};
  NodeIdentity sender{};
  std::uint8_t channel_index{0U};
  std::uint8_t hops_travelled{0U};
  std::int16_t rx_rssi_dbm{-140};
  std::int8_t rx_snr_quarter_db{0};
  TelemetryPacket packet{};
};

using MeshMessagingEvent = foundation::Variant<MeshChatMessage, DeliveryReceipt>;

// Move-only RAII EventBus subscription receiving incoming `MeshChatMessage`s and outbound
// `DeliveryReceipt` updates.
class IncomingMessageSubscription {
 public:
  IncomingMessageSubscription() noexcept = default;
  explicit IncomingMessageSubscription(ipc::TopicSubscription inner_sub) noexcept
      : subscription_(std::move(inner_sub)) {}

  IncomingMessageSubscription(const IncomingMessageSubscription&) = delete;
  IncomingMessageSubscription& operator=(const IncomingMessageSubscription&) = delete;
  IncomingMessageSubscription(IncomingMessageSubscription&&) noexcept = default;
  IncomingMessageSubscription& operator=(IncomingMessageSubscription&&) noexcept = default;
  ~IncomingMessageSubscription() noexcept = default;

  [[nodiscard]] bool is_active() const noexcept { return subscription_.is_active(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_active(); }
  void unsubscribe() noexcept { subscription_.unsubscribe(); }

  [[nodiscard]] foundation::Expected<MeshMessagingEvent> try_next_event() noexcept {
    auto raw = subscription_.try_next_event();
    if (!raw.has_value()) {
      return foundation::unexpected(raw.error());
    }
    return decode_messaging_event(raw.value());
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<MeshMessagingEvent>> async_next_event(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto raw = co_await subscription_.async_next_event(executor, deadline);
    if (!raw.has_value()) {
      co_return foundation::unexpected(raw.error());
    }
    co_return decode_messaging_event(raw.value());
  }

 private:
  [[nodiscard]] static foundation::Expected<MeshMessagingEvent> decode_messaging_event(
      const ipc::PublishedEvent& published) noexcept;

  ipc::TopicSubscription subscription_{};
};

// Move-only RAII EventBus subscription receiving decoded `ReceivedPositionBeaconEvent` frames.
class PositionBeaconSubscription {
 public:
  PositionBeaconSubscription() noexcept = default;
  explicit PositionBeaconSubscription(ipc::TopicSubscription inner_sub) noexcept
      : subscription_(std::move(inner_sub)) {}

  PositionBeaconSubscription(const PositionBeaconSubscription&) = delete;
  PositionBeaconSubscription& operator=(const PositionBeaconSubscription&) = delete;
  PositionBeaconSubscription(PositionBeaconSubscription&&) noexcept = default;
  PositionBeaconSubscription& operator=(PositionBeaconSubscription&&) noexcept = default;
  ~PositionBeaconSubscription() noexcept = default;

  [[nodiscard]] bool is_active() const noexcept { return subscription_.is_active(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_active(); }
  void unsubscribe() noexcept { subscription_.unsubscribe(); }

  [[nodiscard]] foundation::Expected<ReceivedPositionBeaconEvent> try_next_beacon() noexcept {
    auto raw = subscription_.try_next_event();
    if (!raw.has_value()) {
      return foundation::unexpected(raw.error());
    }
    return decode_position_beacon_event(raw.value());
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<ReceivedPositionBeaconEvent>>
  async_next_beacon(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto raw = co_await subscription_.async_next_event(executor, deadline);
    if (!raw.has_value()) {
      co_return foundation::unexpected(raw.error());
    }
    co_return decode_position_beacon_event(raw.value());
  }

 private:
  [[nodiscard]] static foundation::Expected<ReceivedPositionBeaconEvent>
  decode_position_beacon_event(const ipc::PublishedEvent& published) noexcept;

  ipc::TopicSubscription subscription_{};
};

// Move-only RAII EventBus subscription receiving decoded `ReceivedTelemetryEvent` frames.
class TelemetrySubscription {
 public:
  TelemetrySubscription() noexcept = default;
  explicit TelemetrySubscription(ipc::TopicSubscription inner_sub) noexcept
      : subscription_(std::move(inner_sub)) {}

  TelemetrySubscription(const TelemetrySubscription&) = delete;
  TelemetrySubscription& operator=(const TelemetrySubscription&) = delete;
  TelemetrySubscription(TelemetrySubscription&&) noexcept = default;
  TelemetrySubscription& operator=(TelemetrySubscription&&) noexcept = default;
  ~TelemetrySubscription() noexcept = default;

  [[nodiscard]] bool is_active() const noexcept { return subscription_.is_active(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_active(); }
  void unsubscribe() noexcept { subscription_.unsubscribe(); }

  [[nodiscard]] foundation::Expected<ReceivedTelemetryEvent> try_next_telemetry() noexcept {
    auto raw = subscription_.try_next_event();
    if (!raw.has_value()) {
      return foundation::unexpected(raw.error());
    }
    return decode_telemetry_event(raw.value());
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<ReceivedTelemetryEvent>>
  async_next_telemetry(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto raw = co_await subscription_.async_next_event(executor, deadline);
    if (!raw.has_value()) {
      co_return foundation::unexpected(raw.error());
    }
    co_return decode_telemetry_event(raw.value());
  }

 private:
  [[nodiscard]] static foundation::Expected<ReceivedTelemetryEvent> decode_telemetry_event(
      const ipc::PublishedEvent& published) noexcept;

  ipc::TopicSubscription subscription_{};
};

// Unified high-level MeshCore + Meshtastic chat, channel config, position beaconing, telemetry,
// and persistent SD outbox client. Messages composed for the currently paused protocol are
// journaled durably to SD and transmitted automatically when that protocol becomes active or when
// airtime duty-cycle budget replenishes.
class MeshMessagingClient {
 public:
  enum class RpcMethod : ipc::MethodOrdinal {
    SendText = 1U,
    SendTextAwaitAck = 2U,
    QueryConversationHistory = 3U,
    PendingOutboxCount = 4U,
    ConfigureDutyCycleRx = 5U,
    SetProtocolChannelConfig = 6U,
    GetProtocolChannelConfig = 7U,
    ConfigureSmartBeaconing = 8U,
    GetSmartBeaconingConfig = 9U,
    BroadcastPositionBeacon = 10U,
    BroadcastTelemetry = 11U,
    RequestPeerTelemetry = 12U,
  };

  MeshMessagingClient() noexcept = default;
  explicit MeshMessagingClient(ipc::RpcClient rpc_client) noexcept : rpc_(std::move(rpc_client)) {}

  MeshMessagingClient(const MeshMessagingClient&) = delete;
  MeshMessagingClient& operator=(const MeshMessagingClient&) = delete;
  MeshMessagingClient(MeshMessagingClient&&) noexcept = default;
  MeshMessagingClient& operator=(MeshMessagingClient&&) noexcept = default;
  ~MeshMessagingClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<MeshMessagingClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static MeshMessagingClient adopt(ipc::RpcClient rpc_client) noexcept {
    return MeshMessagingClient{std::move(rpc_client)};
  }

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }

  // --- Text Messaging & Persistent SD Outbox ---

  [[nodiscard]] foundation::Expected<PacketId> send_text(
      const ConversationTarget& target, std::string_view utf8_text,
      foundation::Optional<PacketId> reply_to = foundation::kNullOpt,
      std::uint8_t hop_limit = 3U,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<PacketId>> async_send_text(
      ConversationTarget target,
      foundation::StaticString<kMaxPacketPayloadBytes> utf8_text,
      foundation::Optional<PacketId> reply_to = foundation::kNullOpt,
      std::uint8_t hop_limit = 3U,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    const std::uint8_t max_hops = max_hop_limit_for_protocol(target.protocol);
    if (utf8_text.empty()) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    if (hop_limit > max_hops) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }
    struct SendTextMeta {
      ConversationTarget conv{};
      std::uint32_t reply_to_raw{0U};
      std::uint8_t has_reply_to{0U};
      std::uint8_t hops{3U};
      std::uint16_t text_len{0U};
    };
    const SendTextMeta meta{
        target,
        reply_to.has_value() ? reply_to.value().raw() : 0U,
        reply_to.has_value() ? static_cast<std::uint8_t>(1U) : static_cast<std::uint8_t>(0U),
        hop_limit,
        static_cast<std::uint16_t>(utf8_text.size()),
    };
    std::array<foundation::ConstScatterBuffer, 2U> send_segs{{
        foundation::ConstScatterBuffer{reinterpret_cast<const std::uint8_t*>(&meta), sizeof(meta)},
        foundation::ConstScatterBuffer{
            reinterpret_cast<const std::uint8_t*>(utf8_text.c_str()), utf8_text.size()},
    }};
    std::array<std::uint8_t, 4U> rep_wire{};
    const foundation::ScatterBuffer reply_seg{rep_wire.data(), rep_wire.size()};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::SendText), send_segs, {},
        std::span<const foundation::ScatterBuffer>{&reply_seg, 1U}, {}, deadline, executor);
    if (!outcome.has_value()) {
      co_return foundation::unexpected(outcome.error());
    }
    if (outcome.value().reply_bytes_received != rep_wire.size()) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    co_return PacketId{foundation::read_little_endian_u32(rep_wire.data())};
  }

  // Transmits a UTF-8 message and suspends the calling C++20 coroutine on `WaitSet` until an
  // over-the-air delivery receipt (recipient ACK or neighbor relay confirmation) arrives or
  // `deadline` expires — without blocking the cooperative EventLoop.
  [[nodiscard]] coroutines::Task<foundation::Expected<DeliveryReceipt>> async_send_text_await_ack(
      ConversationTarget target,
      foundation::StaticString<kMaxPacketPayloadBytes> utf8_text,
      foundation::Optional<PacketId> reply_to = foundation::kNullOpt,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (utf8_text.empty()) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    struct SendTextAwaitMeta {
      ConversationTarget conv{};
      std::uint32_t reply_to_raw{0U};
      std::uint8_t has_reply_to{0U};
      std::uint8_t reserved{0U};
      std::uint16_t text_len{0U};
    };
    const SendTextAwaitMeta meta{
        target,
        reply_to.has_value() ? reply_to.value().raw() : 0U,
        reply_to.has_value() ? static_cast<std::uint8_t>(1U) : static_cast<std::uint8_t>(0U),
        0U,
        static_cast<std::uint16_t>(utf8_text.size()),
    };
    std::array<foundation::ConstScatterBuffer, 2U> send_segs{{
        foundation::ConstScatterBuffer{reinterpret_cast<const std::uint8_t*>(&meta), sizeof(meta)},
        foundation::ConstScatterBuffer{
            reinterpret_cast<const std::uint8_t*>(utf8_text.c_str()), utf8_text.size()},
    }};
    DeliveryReceipt receipt{};
    const foundation::ScatterBuffer reply_seg{reinterpret_cast<std::uint8_t*>(&receipt),
                                              sizeof(receipt)};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::SendTextAwaitAck), send_segs, {},
        std::span<const foundation::ScatterBuffer>{&reply_seg, 1U}, {}, deadline, executor);
    if (!outcome.has_value()) {
      co_return foundation::unexpected(outcome.error());
    }
    if (outcome.value().reply_bytes_received != sizeof(receipt)) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    co_return receipt;
  }

  // Paginates persistent SD conversation history in reverse-chronological or chronological slices.
  [[nodiscard]] foundation::Expected<std::size_t> query_conversation_history(
      const ConversationHistoryQuery& query, std::span<MeshChatMessage> out_messages,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  template <std::size_t Capacity>
  [[nodiscard]] foundation::Expected<std::size_t> query_conversation_history_into(
      const ConversationHistoryQuery& query,
      foundation::FixedVector<MeshChatMessage, Capacity>& out_messages,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    out_messages.clear();
    std::array<MeshChatMessage, Capacity> staging{};
    const auto res = query_conversation_history(query, staging, deadline);
    if (!res.has_value()) {
      return foundation::unexpected(res.error());
    }
    for (std::size_t i = 0U; i < res.value(); ++i) {
      (void)out_messages.push_back(staging[i]);
    }
    return out_messages.size();
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>>
  async_query_conversation_history(
      ConversationHistoryQuery query, std::span<MeshChatMessage> out_messages,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    struct HistoryQueryWire {
      ConversationHistoryQuery criteria{};
      std::uint32_t max_records{0U};
    };
    const HistoryQueryWire req{
        query,
        (out_messages.size() > 0xFFFFFFFFULL) ? 0xFFFFFFFFU
                                              : static_cast<std::uint32_t>(out_messages.size()),
    };
    std::array<std::uint8_t, 4U> count_wire{};
    const foundation::ConstScatterBuffer send_seg{reinterpret_cast<const std::uint8_t*>(&req),
                                                  sizeof(req)};
    std::array<foundation::ScatterBuffer, 2U> reply_segs{{
        foundation::ScatterBuffer{count_wire.data(), count_wire.size()},
        foundation::ScatterBuffer{reinterpret_cast<std::uint8_t*>(out_messages.data()),
                                  out_messages.size_bytes()},
    }};
    const std::size_t reply_seg_count = out_messages.empty() ? 1U : 2U;

    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::QueryConversationHistory),
        std::span<const foundation::ConstScatterBuffer>{&send_seg, 1U}, {},
        std::span<const foundation::ScatterBuffer>{reply_segs.data(), reply_seg_count}, {},
        deadline, executor);
    if (!outcome.has_value()) {
      co_return foundation::unexpected(outcome.error());
    }
    if (outcome.value().reply_bytes_received < count_wire.size()) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const std::size_t actual_count = foundation::read_little_endian_u32(count_wire.data());
    if (actual_count > out_messages.size()) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    co_return actual_count;
  }

  [[nodiscard]] foundation::Expected<std::uint32_t> pending_outbox_count(
      foundation::Optional<MeshProtocolKind> protocol_filter = foundation::kNullOpt,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // --- Protocol-Qualified Channel PSK Slot Configuration (MeshCore & Meshtastic Slots 0..7) ---

  [[nodiscard]] foundation::Status set_channel_config(
      MeshProtocolKind protocol, const MeshChannelConfig& config,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_set_channel_config(
      MeshProtocolKind protocol, MeshChannelConfig config,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    const foundation::Status valid_st = config.validate();
    if (!valid_st.is_ok()) {
      co_return valid_st;
    }
    struct ChannelSetWire {
      MeshProtocolKind target_protocol{MeshProtocolKind::Meshtastic};
      MeshChannelConfig channel_cfg{};
    };
    const ChannelSetWire req{protocol, config};
    const foundation::ConstScatterBuffer send_seg{reinterpret_cast<const std::uint8_t*>(&req),
                                                  sizeof(req)};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::SetProtocolChannelConfig),
        std::span<const foundation::ConstScatterBuffer>{&send_seg, 1U}, {}, {}, {}, deadline,
        executor);
    co_return outcome.has_value() ? foundation::Status::ok() : outcome.error();
  }

  [[nodiscard]] foundation::Expected<MeshChannelConfig> get_channel_config(
      MeshProtocolKind protocol, std::uint8_t channel_index,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<MeshChannelConfig>> async_get_channel_config(
      MeshProtocolKind protocol, std::uint8_t channel_index,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (channel_index >= kMaxMeshChannelSlots) {
      co_return foundation::unexpected(make_mesh_radio_status(MeshRadioError::ChannelSlotInvalid));
    }
    const std::array<std::uint8_t, 2U> req_wire{static_cast<std::uint8_t>(protocol), channel_index};
    MeshChannelConfig out_cfg{};
    const foundation::ConstScatterBuffer send_seg{req_wire.data(), req_wire.size()};
    const foundation::ScatterBuffer reply_seg{reinterpret_cast<std::uint8_t*>(&out_cfg),
                                              sizeof(out_cfg)};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::GetProtocolChannelConfig),
        std::span<const foundation::ConstScatterBuffer>{&send_seg, 1U}, {},
        std::span<const foundation::ScatterBuffer>{&reply_seg, 1U}, {}, deadline, executor);
    if (!outcome.has_value()) {
      co_return foundation::unexpected(outcome.error());
    }
    if (outcome.value().reply_bytes_received != sizeof(out_cfg)) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    co_return out_cfg;
  }

  // --- Position Beaconing & Smart-Beaconing Configuration / Broadcast ---

  [[nodiscard]] foundation::Status configure_smart_beaconing(
      const SmartBeaconingConfig& config,
      PositionSourceKind source = PositionSourceKind::InternalUbloxGnss,
      std::uint8_t broadcast_channel_index = 0U,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_configure_smart_beaconing(
      SmartBeaconingConfig config,
      PositionSourceKind source = PositionSourceKind::InternalUbloxGnss,
      std::uint8_t broadcast_channel_index = 0U,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (broadcast_channel_index >= kMaxMeshChannelSlots) {
      co_return make_mesh_radio_status(MeshRadioError::ChannelSlotInvalid);
    }
    struct SmartBeaconReqWire {
      SmartBeaconingConfig cfg{};
      PositionSourceKind pos_source{PositionSourceKind::InternalUbloxGnss};
      std::uint8_t channel_idx{0U};
    };
    const SmartBeaconReqWire req{config, source, broadcast_channel_index};
    const foundation::ConstScatterBuffer send_seg{reinterpret_cast<const std::uint8_t*>(&req),
                                                  sizeof(req)};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::ConfigureSmartBeaconing),
        std::span<const foundation::ConstScatterBuffer>{&send_seg, 1U}, {}, {}, {}, deadline,
        executor);
    co_return outcome.has_value() ? foundation::Status::ok() : outcome.error();
  }

  [[nodiscard]] foundation::Expected<SmartBeaconingConfig> get_smart_beaconing_config(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<SmartBeaconingConfig>>
  async_get_smart_beaconing_config(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    SmartBeaconingConfig cfg{};
    const foundation::ScatterBuffer reply_seg{reinterpret_cast<std::uint8_t*>(&cfg), sizeof(cfg)};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::GetSmartBeaconingConfig), {}, {},
        std::span<const foundation::ScatterBuffer>{&reply_seg, 1U}, {}, deadline, executor);
    if (!outcome.has_value()) {
      co_return foundation::unexpected(outcome.error());
    }
    if (outcome.value().reply_bytes_received != sizeof(cfg)) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    co_return cfg;
  }

  [[nodiscard]] foundation::Expected<PacketId> broadcast_position_beacon(
      const PositionBeacon& beacon, std::uint8_t channel_index = 0U,
      foundation::Optional<MeshProtocolKind> protocol_override = foundation::kNullOpt,
      std::uint8_t hop_limit = 3U,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<PacketId>> async_broadcast_position_beacon(
      PositionBeacon beacon, std::uint8_t channel_index = 0U,
      foundation::Optional<MeshProtocolKind> protocol_override = foundation::kNullOpt,
      std::uint8_t hop_limit = 3U,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (channel_index >= kMaxMeshChannelSlots) {
      co_return foundation::unexpected(make_mesh_radio_status(MeshRadioError::ChannelSlotInvalid));
    }
    const foundation::Status valid_st = beacon.validate();
    if (!valid_st.is_ok()) {
      co_return foundation::unexpected(valid_st);
    }
    std::array<std::uint8_t, PositionBeacon::kEncodedWireBytes + 4U> req_wire{};
    const foundation::Status enc_st = beacon.encode_wire(
        std::span<std::uint8_t>{req_wire.data(), PositionBeacon::kEncodedWireBytes});
    if (!enc_st.is_ok()) {
      co_return foundation::unexpected(enc_st);
    }
    req_wire[PositionBeacon::kEncodedWireBytes + 0U] = channel_index;
    req_wire[PositionBeacon::kEncodedWireBytes + 1U] = protocol_override.has_value() ? 1U : 0U;
    req_wire[PositionBeacon::kEncodedWireBytes + 2U] =
        static_cast<std::uint8_t>(protocol_override.value_or(MeshProtocolKind::Meshtastic));
    req_wire[PositionBeacon::kEncodedWireBytes + 3U] = hop_limit;

    std::array<std::uint8_t, 4U> rep_wire{};
    const foundation::ConstScatterBuffer send_seg{req_wire.data(), req_wire.size()};
    const foundation::ScatterBuffer reply_seg{rep_wire.data(), rep_wire.size()};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::BroadcastPositionBeacon),
        std::span<const foundation::ConstScatterBuffer>{&send_seg, 1U}, {},
        std::span<const foundation::ScatterBuffer>{&reply_seg, 1U}, {}, deadline, executor);
    if (!outcome.has_value()) {
      co_return foundation::unexpected(outcome.error());
    }
    if (outcome.value().reply_bytes_received != rep_wire.size()) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    co_return PacketId{foundation::read_little_endian_u32(rep_wire.data())};
  }

  // --- Device Power & Environmental Sensor Telemetry Broadcasts & Queries ---

  [[nodiscard]] foundation::Expected<PacketId> broadcast_telemetry(
      const TelemetryPacket& telemetry, std::uint8_t channel_index = 0U,
      foundation::Optional<MeshProtocolKind> protocol_override = foundation::kNullOpt,
      std::uint8_t hop_limit = 3U,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<PacketId>> async_broadcast_telemetry(
      TelemetryPacket telemetry, std::uint8_t channel_index = 0U,
      foundation::Optional<MeshProtocolKind> protocol_override = foundation::kNullOpt,
      std::uint8_t hop_limit = 3U,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (channel_index >= kMaxMeshChannelSlots) {
      co_return foundation::unexpected(make_mesh_radio_status(MeshRadioError::ChannelSlotInvalid));
    }
    std::array<std::uint8_t, TelemetryPacket::kEncodedWireBytes + 4U> req_wire{};
    const foundation::Status enc_st = telemetry.encode_wire(
        std::span<std::uint8_t>{req_wire.data(), TelemetryPacket::kEncodedWireBytes});
    if (!enc_st.is_ok()) {
      co_return foundation::unexpected(enc_st);
    }
    req_wire[TelemetryPacket::kEncodedWireBytes + 0U] = channel_index;
    req_wire[TelemetryPacket::kEncodedWireBytes + 1U] = protocol_override.has_value() ? 1U : 0U;
    req_wire[TelemetryPacket::kEncodedWireBytes + 2U] =
        static_cast<std::uint8_t>(protocol_override.value_or(MeshProtocolKind::Meshtastic));
    req_wire[TelemetryPacket::kEncodedWireBytes + 3U] = hop_limit;

    std::array<std::uint8_t, 4U> rep_wire{};
    const foundation::ConstScatterBuffer send_seg{req_wire.data(), req_wire.size()};
    const foundation::ScatterBuffer reply_seg{rep_wire.data(), rep_wire.size()};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::BroadcastTelemetry),
        std::span<const foundation::ConstScatterBuffer>{&send_seg, 1U}, {},
        std::span<const foundation::ScatterBuffer>{&reply_seg, 1U}, {}, deadline, executor);
    if (!outcome.has_value()) {
      co_return foundation::unexpected(outcome.error());
    }
    if (outcome.value().reply_bytes_received != rep_wire.size()) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    co_return PacketId{foundation::read_little_endian_u32(rep_wire.data())};
  }

  // Requests an on-demand device power (`kKindDevicePower`) or environmental sensor
  // (`kKindEnvironmentSensor`) telemetry report from `target_peer`.
  [[nodiscard]] foundation::Expected<TelemetryPacket> request_peer_telemetry(
      MeshProtocolKind protocol, const NodeIdentity& target_peer,
      std::uint8_t telemetry_kind = TelemetryPacket::kKindEnvironmentSensor,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<TelemetryPacket>>
  async_request_peer_telemetry(
      MeshProtocolKind protocol, NodeIdentity target_peer,
      std::uint8_t telemetry_kind = TelemetryPacket::kKindEnvironmentSensor,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!target_peer.is_valid()) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    struct TelemetryQueryReq {
      NodeIdentity peer{};
      MeshProtocolKind proto{MeshProtocolKind::Meshtastic};
      std::uint8_t kind{TelemetryPacket::kKindEnvironmentSensor};
    };
    const TelemetryQueryReq req{target_peer, protocol, telemetry_kind};
    std::array<std::uint8_t, TelemetryPacket::kEncodedWireBytes> rep_wire{};
    const foundation::ConstScatterBuffer send_seg{reinterpret_cast<const std::uint8_t*>(&req),
                                                  sizeof(req)};
    const foundation::ScatterBuffer reply_seg{rep_wire.data(), rep_wire.size()};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::RequestPeerTelemetry),
        std::span<const foundation::ConstScatterBuffer>{&send_seg, 1U}, {},
        std::span<const foundation::ScatterBuffer>{&reply_seg, 1U}, {}, deadline, executor);
    if (!outcome.has_value()) {
      co_return foundation::unexpected(outcome.error());
    }
    if (outcome.value().reply_bytes_received != rep_wire.size()) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    co_return TelemetryPacket::decode_wire(rep_wire);
  }

  // --- EventBus Subscriptions & Radio Duty-Cycle RX Configuration ---

  [[nodiscard]] foundation::Expected<IncomingMessageSubscription> subscribe_incoming_messages(
      ipc::EventBusClient& event_bus, ipc::SubscribeOptions options = {}) const noexcept;

  [[nodiscard]] foundation::Expected<PositionBeaconSubscription> subscribe_position_beacons(
      ipc::EventBusClient& event_bus, ipc::SubscribeOptions options = {}) const noexcept;

  [[nodiscard]] foundation::Expected<TelemetrySubscription> subscribe_telemetry(
      ipc::EventBusClient& event_bus, ipc::SubscribeOptions options = {}) const noexcept;

  [[nodiscard]] foundation::Status configure_duty_cycle_rx(
      const DutyCycleRxConfig& config,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_configure_duty_cycle_rx(
      DutyCycleRxConfig config,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    const foundation::Status valid_st = config.validate();
    if (!valid_st.is_ok()) {
      co_return valid_st;
    }
    const foundation::ConstScatterBuffer send_seg{reinterpret_cast<const std::uint8_t*>(&config),
                                                  sizeof(config)};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::ConfigureDutyCycleRx),
        std::span<const foundation::ConstScatterBuffer>{&send_seg, 1U}, {}, {}, {}, deadline,
        executor);
    co_return outcome.has_value() ? foundation::Status::ok() : outcome.error();
  }

 private:
  ipc::RpcClient rpc_{};
};

}  // namespace gbx::api::mesh_radio
