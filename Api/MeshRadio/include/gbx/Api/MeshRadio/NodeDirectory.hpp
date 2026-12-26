/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMeshRadio
 * File:   NodeDirectory.hpp
 *
 * Layer 2 mesh radio protocol, routing, node directory, and packet API header for node directory.
 * Primary types: NodeSortCriteria, NodeQuery, NodeUpdateReason, NodeUpdateEvent.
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
#include "gbx/Api/MeshRadio/MeshProtocol.hpp"
#include "gbx/Api/MeshRadio/NodeIdentity.hpp"
#include "gbx/Api/MeshRadio/NodeRecord.hpp"
#include "gbx/Api/MeshRadio/PacketEnvelope.hpp"
#include "gbx/Api/MeshRadio/TelemetryPacket.hpp"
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

namespace gbx::api::mesh_radio {

inline constexpr std::string_view kNodeUpdatesTopicName = "mesh_radio.node_updates";

enum class NodeSortCriteria : std::uint8_t {
  MostRecentlyHeard = 0,
  StrongestSnr = 1,
  NearestDistance = 2,
  FavoritesFirst = 3,
  DisplayNameAscending = 4,
};

struct NodeQuery {
  foundation::Optional<MeshProtocolKind> protocol_filter{};
  foundation::Optional<NodeRole> role_filter{};
  NodeSortCriteria sort_by{NodeSortCriteria::MostRecentlyHeard};
  bool favorites_only{false};
  bool include_ignored{false};
  bool require_known_position{false};
  std::uint8_t max_hops_away{kMaxHopLimit};
  std::int32_t reference_latitude_e7{0};
  std::int32_t reference_longitude_e7{0};
  foundation::StaticString<32> search_query_utf8{};
  bool require_environment_telemetry{false};
};

enum class NodeUpdateReason : std::uint8_t {
  FirstDiscovered = 0,
  IdentityOrNameUpdated = 1,
  SignalMetricsUpdated = 2,
  PositionUpdated = 3,
  TelemetryUpdated = 4,
  UserFlagsChanged = 5,
  PurgedStale = 6,
};

struct NodeUpdateEvent {
  NodeUpdateReason reason{NodeUpdateReason::FirstDiscovered};
  NodeRecord node{};
};

// Move-only RAII EventBus subscription receiving real-time `NodeUpdateEvent` notifications.
class NodeUpdateSubscription {
 public:
  NodeUpdateSubscription() noexcept = default;
  explicit NodeUpdateSubscription(ipc::TopicSubscription inner_sub) noexcept
      : subscription_(std::move(inner_sub)) {}

  NodeUpdateSubscription(const NodeUpdateSubscription&) = delete;
  NodeUpdateSubscription& operator=(const NodeUpdateSubscription&) = delete;
  NodeUpdateSubscription(NodeUpdateSubscription&&) noexcept = default;
  NodeUpdateSubscription& operator=(NodeUpdateSubscription&&) noexcept = default;
  ~NodeUpdateSubscription() noexcept = default;

  [[nodiscard]] bool is_active() const noexcept { return subscription_.is_active(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_active(); }
  void unsubscribe() noexcept { subscription_.unsubscribe(); }

  [[nodiscard]] foundation::Expected<NodeUpdateEvent> try_next_update() noexcept {
    auto raw = subscription_.try_next_event();
    if (!raw.has_value()) {
      return foundation::unexpected(raw.error());
    }
    return decode_node_update_event(raw.value());
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<NodeUpdateEvent>> async_next_update(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto raw = co_await subscription_.async_next_event(executor, deadline);
    if (!raw.has_value()) {
      co_return foundation::unexpected(raw.error());
    }
    co_return decode_node_update_event(raw.value());
  }

 private:
  [[nodiscard]] static foundation::Expected<NodeUpdateEvent> decode_node_update_event(
      const ipc::PublishedEvent& published) noexcept;

  ipc::TopicSubscription subscription_{};
};

// Persistent SD-backed (`/sd/sys/mesh/nodedb.dat`) dual-protocol node directory client.
class NodeDirectory {
 public:
  enum class RpcMethod : ipc::MethodOrdinal {
    QueryNodes = 1U,
    GetNode = 2U,
    GetNodeByNumber32 = 3U,
    LocalSelfNode = 4U,
    SetFavorite = 5U,
    SetIgnored = 6U,
    SetTrustState = 7U,
    PurgeStaleNodes = 8U,
    QueryNodeEnvironmentTelemetry = 9U,
  };

  NodeDirectory() noexcept = default;
  explicit NodeDirectory(ipc::RpcClient rpc_client) noexcept : rpc_(std::move(rpc_client)) {}

  NodeDirectory(const NodeDirectory&) = delete;
  NodeDirectory& operator=(const NodeDirectory&) = delete;
  NodeDirectory(NodeDirectory&&) noexcept = default;
  NodeDirectory& operator=(NodeDirectory&&) noexcept = default;
  ~NodeDirectory() noexcept = default;

  [[nodiscard]] static foundation::Expected<NodeDirectory> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static NodeDirectory adopt(ipc::RpcClient rpc_client) noexcept {
    return NodeDirectory{std::move(rpc_client)};
  }

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }

  // Queries matching nodes sorted by recency / SNR / distance / favorites into `out_records`.
  [[nodiscard]] foundation::Expected<std::size_t> query_nodes(
      const NodeQuery& query, std::span<NodeRecord> out_records,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  template <std::size_t Capacity>
  [[nodiscard]] foundation::Expected<std::size_t> query_nodes_into(
      const NodeQuery& query, foundation::FixedVector<NodeRecord, Capacity>& out_vector,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    out_vector.clear();
    std::array<NodeRecord, Capacity> staging{};
    const auto count_res = query_nodes(query, staging, deadline);
    if (!count_res.has_value()) {
      return foundation::unexpected(count_res.error());
    }
    for (std::size_t i = 0U; i < count_res.value(); ++i) {
      (void)out_vector.push_back(staging[i]);
    }
    return out_vector.size();
  }

  // Non-blocking WaitSet-driven scatter-gather coroutine node query (deposits reply directly into
  // caller-owned `out_records` without blocking the EventLoop or allocating staging heap memory).
  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_query_nodes(
      NodeQuery query, std::span<NodeRecord> out_records,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    struct QueryRequestEnvelope {
      NodeQuery criteria{};
      std::uint32_t max_records{0U};
    };
    const QueryRequestEnvelope req{
        query,
        (out_records.size() > 0xFFFFFFFFULL) ? 0xFFFFFFFFU
                                             : static_cast<std::uint32_t>(out_records.size()),
    };
    std::array<std::uint8_t, 4U> count_wire{};
    const foundation::ConstScatterBuffer send_seg{reinterpret_cast<const std::uint8_t*>(&req),
                                                  sizeof(req)};
    std::array<foundation::ScatterBuffer, 2U> reply_segs{{
        foundation::ScatterBuffer{count_wire.data(), count_wire.size()},
        foundation::ScatterBuffer{reinterpret_cast<std::uint8_t*>(out_records.data()),
                                  out_records.size_bytes()},
    }};
    const std::size_t reply_seg_count = out_records.empty() ? 1U : 2U;

    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::QueryNodes),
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
    if (actual_count > out_records.size()) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    co_return actual_count;
  }

  [[nodiscard]] foundation::Expected<NodeRecord> get_node(
      const NodeIdentity& identity,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<NodeRecord>> async_get_node(
      NodeIdentity identity,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    NodeRecord record{};
    const foundation::ConstScatterBuffer send_seg{reinterpret_cast<const std::uint8_t*>(&identity),
                                                  sizeof(identity)};
    const foundation::ScatterBuffer reply_seg{reinterpret_cast<std::uint8_t*>(&record),
                                              sizeof(record)};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::GetNode),
        std::span<const foundation::ConstScatterBuffer>{&send_seg, 1U}, {},
        std::span<const foundation::ScatterBuffer>{&reply_seg, 1U}, {}, deadline, executor);
    if (!outcome.has_value()) {
      co_return foundation::unexpected(outcome.error());
    }
    if (outcome.value().reply_bytes_received != sizeof(record)) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    co_return record;
  }

  [[nodiscard]] foundation::Expected<NodeRecord> get_node_by_number32(
      NodeNumber32 short_node_num,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<NodeRecord> local_self_node(
      MeshProtocolKind protocol,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Queries cached environmental sensor telemetry (temperature, humidity, pressure, IAQ, lux)
  // recorded from a remote weather / telemetry node.
  [[nodiscard]] foundation::Expected<foundation::Optional<EnvironmentSensorTelemetry>>
  query_node_environment_telemetry(
      const NodeIdentity& identity,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<
      foundation::Expected<foundation::Optional<EnvironmentSensorTelemetry>>>
  async_query_node_environment_telemetry(
      NodeIdentity identity,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    struct EnvReplyWire {
      std::uint8_t has_value{0U};
      std::array<std::uint8_t, 3U> reserved{};
      EnvironmentSensorTelemetry telemetry{};
    };
    EnvReplyWire rep{};
    const foundation::ConstScatterBuffer send_seg{reinterpret_cast<const std::uint8_t*>(&identity),
                                                  sizeof(identity)};
    const foundation::ScatterBuffer reply_seg{reinterpret_cast<std::uint8_t*>(&rep), sizeof(rep)};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::QueryNodeEnvironmentTelemetry),
        std::span<const foundation::ConstScatterBuffer>{&send_seg, 1U}, {},
        std::span<const foundation::ScatterBuffer>{&reply_seg, 1U}, {}, deadline, executor);
    if (!outcome.has_value()) {
      co_return foundation::unexpected(outcome.error());
    }
    if (outcome.value().reply_bytes_received != sizeof(rep)) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    if (rep.has_value == 0U) {
      co_return foundation::Optional<EnvironmentSensorTelemetry>{foundation::kNullOpt};
    }
    co_return foundation::Optional<EnvironmentSensorTelemetry>{rep.telemetry};
  }

  [[nodiscard]] foundation::Status set_favorite(
      const NodeIdentity& identity, bool favorite,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status set_ignored(
      const NodeIdentity& identity, bool ignored,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status set_trust_state(
      const NodeIdentity& identity, KeyTrustState trust,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Purges non-favorite nodes unheard for longer than `max_silence_age`; returns purged count.
  [[nodiscard]] foundation::Expected<std::uint32_t> purge_stale_nodes(
      foundation::Duration max_silence_age,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<std::uint32_t>> async_purge_stale_nodes(
      foundation::Duration max_silence_age,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    std::array<std::uint8_t, 8U> req_wire{};
    foundation::write_little_endian_u64(req_wire.data(),
                                        static_cast<std::uint64_t>(max_silence_age.nanoseconds()));
    std::array<std::uint8_t, 4U> rep_wire{};
    const foundation::ConstScatterBuffer send_seg{req_wire.data(), req_wire.size()};
    const foundation::ScatterBuffer reply_seg{rep_wire.data(), rep_wire.size()};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::PurgeStaleNodes),
        std::span<const foundation::ConstScatterBuffer>{&send_seg, 1U}, {},
        std::span<const foundation::ScatterBuffer>{&reply_seg, 1U}, {}, deadline, executor);
    if (!outcome.has_value()) {
      co_return foundation::unexpected(outcome.error());
    }
    if (outcome.value().reply_bytes_received != rep_wire.size()) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    co_return foundation::read_little_endian_u32(rep_wire.data());
  }

  [[nodiscard]] foundation::Expected<NodeUpdateSubscription> subscribe_node_updates(
      ipc::EventBusClient& event_bus, ipc::SubscribeOptions options = {}) const noexcept;

 private:
  ipc::RpcClient rpc_{};
};

}  // namespace gbx::api::mesh_radio
