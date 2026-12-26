/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMeshRadio
 * File:   MeshtasticClient.hpp
 *
 * Layer 2 mesh radio protocol, routing, node directory, and packet API header for meshtastic client.
 * Primary types: MeshtasticPortNumber, PacketDeduplicationWindow, MeshtasticNeighborEdge, MeshtasticNeighborGraphEntry.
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
#include "gbx/Api/MeshRadio/MeshChannelConfig.hpp"
#include "gbx/Api/MeshRadio/NodeIdentity.hpp"
#include "gbx/Api/MeshRadio/PacketEnvelope.hpp"
#include "gbx/Api/MeshRadio/RadioRegion.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/FixedHashMap.hpp"
#include "gbx/Foundation/ScatterBuffer.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::mesh_radio {

inline constexpr std::string_view kRouterHistoryReplayTopicName =
    "mesh_radio.meshtastic.history_replay";

// Canonical Meshtastic wire application `PortNum` identifiers.
enum class MeshtasticPortNumber : std::uint16_t {
  UnknownApp = 0,
  TextMessageApp = 1,
  RemoteHardwareApp = 2,
  PositionApp = 3,
  NodeInfoApp = 4,
  RoutingApp = 5,
  AdminApp = 6,
  TextMessageCompressedApp = 7,
  WaypointApp = 8,
  AudioApp = 9,
  DetectionSensorApp = 10,
  ReplyApp = 32,
  IpTunnelApp = 33,
  PaxcounterApp = 34,
  SerialApp = 64,
  RouterHistoryReplayApp = 65,  // Meshtastic portnum 65 (offline router history replay service)
  RangeTestApp = 66,
  TelemetryApp = 67,
  TracerouteApp = 70,
  NeighborInfoApp = 71,
  AtakPluginApp = 72,
  MapReportApp = 73,
  PrivateCustomBase = 256,
};

// Zero-heap sliding packet-ID deduplication window rejecting flooded duplicate `(sender32, pkt_id)`
// pairs over a bounded monotonic retention window.
template <std::size_t WindowCapacity = 128U>
class PacketDeduplicationWindow {
  static_assert(WindowCapacity >= 16U && ((WindowCapacity & (WindowCapacity - 1U)) == 0U),
                "PacketDeduplicationWindow capacity must be a power of two >= 16");

 public:
  constexpr explicit PacketDeduplicationWindow(
      foundation::Duration retention_ttl = foundation::Duration::from_seconds(600)) noexcept
      : ttl_(retention_ttl) {}

  [[nodiscard]] static constexpr std::uint64_t make_composite_key(NodeNumber32 sender,
                                                                  PacketId packet_id) noexcept {
    return (static_cast<std::uint64_t>(sender.raw()) << 32U) |
           static_cast<std::uint64_t>(packet_id.raw());
  }

  [[nodiscard]] bool contains_recent(NodeNumber32 sender, PacketId packet_id,
                                     foundation::MonotonicTime now) const noexcept {
    const std::uint64_t key = make_composite_key(sender, packet_id);
    const foundation::MonotonicTime* seen_at = index_.find(key);
    if (seen_at == nullptr) {
      return false;
    }
    return (now - *seen_at) <= ttl_;
  }

  // Returns `true` if `(sender, packet_id)` is newly observed and recorded; returns `false` if it
  // is a duplicate within `ttl_` and must not be re-flooded or re-delivered.
  [[nodiscard]] bool observe_unique(NodeNumber32 sender, PacketId packet_id,
                                    foundation::MonotonicTime now) noexcept {
    if (!sender.is_valid() || !packet_id.is_valid()) {
      return false;
    }
    if (contains_recent(sender, packet_id, now)) {
      return false;
    }

    const std::uint64_t key = make_composite_key(sender, packet_id);
    // Evict oldest FIFO entry once ring reaches 50% of open-addressing map capacity.
    if (ring_filled_ >= (WindowCapacity / 2U)) {
      const std::uint64_t evicted_key = eviction_ring_[ring_head_];
      (void)index_.erase(evicted_key);
    } else {
      ++ring_filled_;
    }
    eviction_ring_[ring_head_] = key;
    ring_head_ = (ring_head_ + 1U) & (WindowCapacity - 1U);
    (void)index_.insert_or_assign(key, now);
    return true;
  }

  void clear() noexcept {
    index_.clear();
    eviction_ring_.fill(0ULL);
    ring_head_ = 0U;
    ring_filled_ = 0U;
  }

  [[nodiscard]] std::size_t tracked_count() const noexcept { return index_.size(); }

 private:
  foundation::Duration ttl_;
  foundation::FixedHashMap<std::uint64_t, foundation::MonotonicTime, WindowCapacity> index_{};
  std::array<std::uint64_t, WindowCapacity> eviction_ring_{};
  std::size_t ring_head_{0U};
  std::size_t ring_filled_{0U};
};

struct MeshtasticNeighborEdge {
  NodeNumber32 neighbor_node{};
  std::int8_t snr_quarter_db{0};
  std::uint32_t last_rx_age_seconds{0U};
};

struct MeshtasticNeighborGraphEntry {
  static constexpr std::size_t kMaxNeighborsPerNode = 16U;

  NodeNumber32 reporting_node{};
  NodeNumber32 last_sent_by_node{};
  std::uint32_t broadcast_interval_seconds{900U};
  std::array<MeshtasticNeighborEdge, kMaxNeighborsPerNode> neighbors{};
  std::uint8_t neighbor_count{0U};

  [[nodiscard]] std::span<const MeshtasticNeighborEdge> neighbor_edges() const noexcept {
    const std::size_t n =
        (neighbor_count <= kMaxNeighborsPerNode) ? neighbor_count : kMaxNeighborsPerNode;
    return std::span<const MeshtasticNeighborEdge>{neighbors.data(), n};
  }
};

// Discovered Meshtastic PortNum 65 archive-router node observed via `ROUTER_HEARTBEAT` beacons or
// active router discovery probes.
struct StoreForwardRouterRecord {
  NodeNumber32 router_node{};
  NodeIdentity identity{};
  std::uint8_t hops_away{0U};
  std::int16_t last_rssi_dbm{-140};
  std::int8_t last_snr_quarter_db{0};
  std::uint32_t heartbeat_period_seconds{900U};
  bool is_secondary_backup_router{false};
  system::UtcTimestamp last_heartbeat_utc{};
};

// Request parameters asking a Meshtastic history-archive router node (portnum 65) to replay
// missed messages cached while this communicator was out of RF range or powered off.
struct RouterHistoryReplayRequest {
  NodeNumber32 target_archive_router{};  // 0 = auto-discover nearest archive router
  std::uint32_t history_window_minutes{60U};
  std::uint16_t max_messages_to_replay{25U};
};

// Lifecycle phase of a PortNum 65 history replay transaction.
enum class RouterHistoryReplayPhase : std::uint8_t {
  Idle = 0,
  DiscoveringRouter = 1,
  RequestTransmitted = 2,
  StreamingReplay = 3,
  Completed = 4,
  NoArchiveRouterAvailable = 5,
  TimedOut = 6,
  Failed = 7,
};

// Progress and completion report for a Meshtastic PortNum 65 router history replay session.
struct RouterHistoryReplayStatus {
  PacketId request_packet_id{};
  NodeNumber32 archive_router{};
  RouterHistoryReplayPhase phase{RouterHistoryReplayPhase::Idle};
  std::uint16_t available_messages_on_router{0U};
  std::uint16_t replayed_messages_received{0U};
  std::uint16_t duplicate_messages_skipped{0U};
  std::uint32_t requested_window_minutes{0U};
  system::UtcTimestamp updated_at_utc{};
  foundation::Status detail_status{foundation::Status::ok()};

  [[nodiscard]] constexpr bool is_completed() const noexcept {
    return phase == RouterHistoryReplayPhase::Completed;
  }

  [[nodiscard]] constexpr bool is_in_progress() const noexcept {
    return phase == RouterHistoryReplayPhase::DiscoveringRouter ||
           phase == RouterHistoryReplayPhase::RequestTransmitted ||
           phase == RouterHistoryReplayPhase::StreamingReplay;
  }

  [[nodiscard]] constexpr bool is_terminal() const noexcept {
    return phase == RouterHistoryReplayPhase::Completed ||
           phase == RouterHistoryReplayPhase::NoArchiveRouterAvailable ||
           phase == RouterHistoryReplayPhase::TimedOut ||
           phase == RouterHistoryReplayPhase::Failed;
  }

  // Canonical little-endian IPC / EventBus wire serializer (`ExplicitMessageCodablePayload`).
  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    foundation::Status st = writer.write_u32(request_packet_id.raw());
    if (!st.is_ok()) return st;
    st = writer.write_u32(archive_router.raw());
    if (!st.is_ok()) return st;
    st = writer.write_u8(static_cast<std::uint8_t>(phase));
    if (!st.is_ok()) return st;
    st = writer.write_u16(available_messages_on_router);
    if (!st.is_ok()) return st;
    st = writer.write_u16(replayed_messages_received);
    if (!st.is_ok()) return st;
    st = writer.write_u16(duplicate_messages_skipped);
    if (!st.is_ok()) return st;
    st = writer.write_u32(requested_window_minutes);
    if (!st.is_ok()) return st;
    st = writer.write_i64(updated_at_utc.unix_seconds);
    if (!st.is_ok()) return st;
    st = writer.write_u32(updated_at_utc.nanoseconds);
    if (!st.is_ok()) return st;
    st = writer.write_u8(static_cast<std::uint8_t>(updated_at_utc.sync_source));
    if (!st.is_ok()) return st;
    st = writer.write_u32(updated_at_utc.drift_ms);
    if (!st.is_ok()) return st;
    return writer.write_status(detail_status);
  }

  [[nodiscard]] static foundation::Expected<RouterHistoryReplayStatus> decode(
      ipc::MessageReader& reader) noexcept {
    const auto req_id = reader.read_u32();
    const auto router_id = reader.read_u32();
    const auto raw_phase = reader.read_u8();
    const auto avail = reader.read_u16();
    const auto replayed = reader.read_u16();
    const auto dup = reader.read_u16();
    const auto win_min = reader.read_u32();
    const auto sec = reader.read_i64();
    const auto nsec = reader.read_u32();
    const auto src = reader.read_u8();
    const auto drift = reader.read_u32();
    const auto st = reader.read_status();
    if (!req_id.has_value() || !router_id.has_value() || !raw_phase.has_value() ||
        !avail.has_value() || !replayed.has_value() || !dup.has_value() ||
        !win_min.has_value() || !sec.has_value() || !nsec.has_value() || !src.has_value() ||
        !drift.has_value() || !st.has_value() || raw_phase.value() > 7U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    return RouterHistoryReplayStatus{
        PacketId{req_id.value()},
        NodeNumber32{router_id.value()},
        static_cast<RouterHistoryReplayPhase>(raw_phase.value()),
        avail.value(),
        replayed.value(),
        dup.value(),
        win_min.value(),
        system::UtcTimestamp{
            sec.value(),
            nsec.value(),
            static_cast<system::TimeSyncSource>(src.value()),
            drift.value(),
        },
        st.value(),
    };
  }
};

// Move-only RAII EventBus subscription delivering `RouterHistoryReplayStatus` updates.
class RouterHistoryReplaySubscription {
 public:
  RouterHistoryReplaySubscription() noexcept = default;
  explicit RouterHistoryReplaySubscription(ipc::TopicSubscription inner_sub) noexcept
      : subscription_(std::move(inner_sub)) {}

  RouterHistoryReplaySubscription(const RouterHistoryReplaySubscription&) = delete;
  RouterHistoryReplaySubscription& operator=(const RouterHistoryReplaySubscription&) = delete;
  RouterHistoryReplaySubscription(RouterHistoryReplaySubscription&&) noexcept = default;
  RouterHistoryReplaySubscription& operator=(RouterHistoryReplaySubscription&&) noexcept = default;
  ~RouterHistoryReplaySubscription() noexcept = default;

  [[nodiscard]] bool is_active() const noexcept { return subscription_.is_active(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_active(); }
  void unsubscribe() noexcept { subscription_.unsubscribe(); }

  [[nodiscard]] foundation::Expected<RouterHistoryReplayStatus> try_next_status() noexcept {
    auto raw = subscription_.try_next_event();
    if (!raw.has_value()) {
      return foundation::unexpected(raw.error());
    }
    return raw.value().decode_struct<RouterHistoryReplayStatus>();
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<RouterHistoryReplayStatus>>
  async_next_status(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto raw = co_await subscription_.async_next_event(executor, deadline);
    if (!raw.has_value()) {
      co_return foundation::unexpected(raw.error());
    }
    co_return raw.value().decode_struct<RouterHistoryReplayStatus>();
  }

 private:
  ipc::TopicSubscription subscription_{};
};

// Move-only RAII subscription delivering raw `PacketEnvelope`s matching a specific `PortNumber`.
class MeshtasticPortSubscription {
 public:
  MeshtasticPortSubscription() noexcept = default;
  MeshtasticPortSubscription(MeshtasticPortNumber subscribed_port,
                             ipc::TopicSubscription inner_sub) noexcept
      : port_(subscribed_port), subscription_(std::move(inner_sub)) {}

  MeshtasticPortSubscription(const MeshtasticPortSubscription&) = delete;
  MeshtasticPortSubscription& operator=(const MeshtasticPortSubscription&) = delete;
  MeshtasticPortSubscription(MeshtasticPortSubscription&&) noexcept = default;
  MeshtasticPortSubscription& operator=(MeshtasticPortSubscription&&) noexcept = default;
  ~MeshtasticPortSubscription() noexcept = default;

  [[nodiscard]] bool is_active() const noexcept { return subscription_.is_active(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_active(); }
  [[nodiscard]] MeshtasticPortNumber port_number() const noexcept { return port_; }
  void unsubscribe() noexcept { subscription_.unsubscribe(); }

  [[nodiscard]] foundation::Expected<PacketEnvelope> try_next_packet() noexcept {
    auto raw = subscription_.try_next_event();
    if (!raw.has_value()) {
      return foundation::unexpected(raw.error());
    }
    return decode_port_packet_event(raw.value());
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<PacketEnvelope>> async_next_packet(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto raw = co_await subscription_.async_next_event(executor, deadline);
    if (!raw.has_value()) {
      co_return foundation::unexpected(raw.error());
    }
    co_return decode_port_packet_event(raw.value());
  }

 private:
  [[nodiscard]] static foundation::Expected<PacketEnvelope> decode_port_packet_event(
      const ipc::PublishedEvent& published) noexcept;

  MeshtasticPortNumber port_{MeshtasticPortNumber::UnknownApp};
  ipc::TopicSubscription subscription_{};
};

// Client exposing Meshtastic-specific protocol capabilities: `PortNum` dispatch, 8-slot PSK
// channel management, neighbor-info topology graph queries, and PortNum 65 archive-router
// discovery + history replay tracking.
class MeshtasticClient {
 public:
  struct OwnedPortPayload {
    std::array<std::uint8_t, kMaxPacketPayloadBytes> bytes{};
    std::uint16_t length{0U};

    [[nodiscard]] static constexpr std::size_t capacity() noexcept {
      return kMaxPacketPayloadBytes;
    }
    [[nodiscard]] constexpr const std::uint8_t* data() const noexcept { return bytes.data(); }
    [[nodiscard]] constexpr std::size_t size() const noexcept { return length; }
    [[nodiscard]] constexpr bool empty() const noexcept { return length == 0U; }
  };

  enum class RpcMethod : ipc::MethodOrdinal {
    SetChannelConfig = 1U,
    GetChannelConfig = 2U,
    SendPortPacket = 3U,
    QueryNeighborGraph = 4U,
    RequestRouterHistoryReplay = 5U,
    DiscoverArchiveRouters = 6U,
    ProbeArchiveRouters = 7U,
    QueryHistoryReplayStatus = 8U,
    ReplayRouterHistoryUntilComplete = 9U,
  };

  MeshtasticClient() noexcept = default;
  explicit MeshtasticClient(ipc::RpcClient rpc_client) noexcept : rpc_(std::move(rpc_client)) {}

  MeshtasticClient(const MeshtasticClient&) = delete;
  MeshtasticClient& operator=(const MeshtasticClient&) = delete;
  MeshtasticClient(MeshtasticClient&&) noexcept = default;
  MeshtasticClient& operator=(MeshtasticClient&&) noexcept = default;
  ~MeshtasticClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<MeshtasticClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static MeshtasticClient adopt(ipc::RpcClient rpc_client) noexcept {
    return MeshtasticClient{std::move(rpc_client)};
  }

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }

  // --- Multi-Channel PSK Slot Configuration (Slots 0..7) ---

  [[nodiscard]] foundation::Status set_channel_config(
      const MeshChannelConfig& config,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_set_channel_config(
      MeshChannelConfig config,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    const foundation::Status valid_st = config.validate();
    if (!valid_st.is_ok()) {
      co_return valid_st;
    }
    const foundation::ConstScatterBuffer send_seg{reinterpret_cast<const std::uint8_t*>(&config),
                                                  sizeof(config)};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::SetChannelConfig),
        std::span<const foundation::ConstScatterBuffer>{&send_seg, 1U}, {}, {}, {}, deadline,
        executor);
    co_return outcome.has_value() ? foundation::Status::ok() : outcome.error();
  }

  [[nodiscard]] foundation::Expected<MeshChannelConfig> get_channel_config(
      std::uint8_t channel_index,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<MeshChannelConfig>> async_get_channel_config(
      std::uint8_t channel_index,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (channel_index >= kMaxMeshChannelSlots) {
      co_return foundation::unexpected(make_mesh_radio_status(MeshRadioError::ChannelSlotInvalid));
    }
    MeshChannelConfig out_cfg{};
    const foundation::ConstScatterBuffer send_seg{&channel_index, sizeof(channel_index)};
    const foundation::ScatterBuffer reply_seg{reinterpret_cast<std::uint8_t*>(&out_cfg),
                                              sizeof(out_cfg)};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::GetChannelConfig),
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

  // --- PortNum Dispatch & Custom Application Payloads ---

  [[nodiscard]] foundation::Expected<PacketId> send_port_packet(
      MeshtasticPortNumber port_number, const PacketDestination& destination,
      std::span<const std::uint8_t> payload, bool want_ack = false,
      std::uint8_t hop_limit = 3U,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // By-value coroutine overload: owns `payload` inside the lazy `Task` frame so callers never risk
  // dangling `std::span` views across suspension points.
  [[nodiscard]] coroutines::Task<foundation::Expected<PacketId>> async_send_port_packet_owned(
      MeshtasticPortNumber port_number, PacketDestination destination,
      OwnedPortPayload payload, bool payload_overflowed,
      bool want_ack = false, std::uint8_t hop_limit = 3U,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (payload_overflowed) {
      co_return foundation::unexpected(make_mesh_radio_status(MeshRadioError::PayloadTooLarge));
    }
    if (hop_limit > kMeshtasticMaxHopLimit) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }
    struct PortSendHeader {
      PacketDestination dest{};
      std::uint16_t port_raw{0U};
      std::uint16_t payload_len{0U};
      std::uint8_t ack_flag{0U};
      std::uint8_t hops{3U};
    };
    const PortSendHeader hdr{
        destination,
        static_cast<std::uint16_t>(port_number),
        static_cast<std::uint16_t>(payload.size()),
        static_cast<std::uint8_t>(want_ack ? 1U : 0U),
        hop_limit,
    };
    std::array<foundation::ConstScatterBuffer, 2U> send_segs{{
        foundation::ConstScatterBuffer{reinterpret_cast<const std::uint8_t*>(&hdr), sizeof(hdr)},
        foundation::ConstScatterBuffer{payload.data(), payload.size()},
    }};
    const std::size_t send_seg_count = payload.empty() ? 1U : 2U;
    std::array<std::uint8_t, 4U> rep_wire{};
    const foundation::ScatterBuffer reply_seg{rep_wire.data(), rep_wire.size()};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::SendPortPacket),
        std::span<const foundation::ConstScatterBuffer>{send_segs.data(), send_seg_count}, {},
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

  // Eagerly copies `payload` by value into `OwnedPortPayload` synchronously before returning the
  // lazy `Task`, preventing any dangling span if the caller passes a temporary buffer.
  [[nodiscard]] coroutines::Task<foundation::Expected<PacketId>> async_send_port_packet(
      MeshtasticPortNumber port_number, PacketDestination destination,
      std::span<const std::uint8_t> payload, bool want_ack = false,
      std::uint8_t hop_limit = 3U, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    const std::size_t max_mt =
        protocol_descriptor_for(MeshProtocolKind::Meshtastic).max_application_payload_bytes;
    OwnedPortPayload owned{};
    const bool overflowed =
        (payload.size() > max_mt) || (payload.size() > OwnedPortPayload::capacity());
    if (!overflowed) {
      owned.length = static_cast<std::uint16_t>(payload.size());
      for (std::size_t i = 0U; i < payload.size(); ++i) {
        owned.bytes[i] = payload[i];
      }
    }
    return async_send_port_packet_owned(port_number, destination, owned, overflowed,
                                        want_ack, hop_limit, executor, deadline);
  }

  [[nodiscard]] foundation::Expected<MeshtasticPortSubscription> subscribe_port_packets(
      MeshtasticPortNumber port_number, ipc::EventBusClient& event_bus,
      ipc::SubscribeOptions options = {}) const noexcept;

  // --- Neighbor-Info Topology Graph ---

  [[nodiscard]] foundation::Expected<std::size_t> query_neighbor_graph(
      std::span<MeshtasticNeighborGraphEntry> out_entries,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_query_neighbor_graph(
      std::span<MeshtasticNeighborGraphEntry> out_entries,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    std::array<std::uint8_t, 4U> req_wire{};
    const std::uint32_t cap32 =
        (out_entries.size() > 0xFFFFFFFFULL) ? 0xFFFFFFFFU
                                             : static_cast<std::uint32_t>(out_entries.size());
    foundation::write_little_endian_u32(req_wire.data(), cap32);
    std::array<std::uint8_t, 4U> count_wire{};
    const foundation::ConstScatterBuffer send_seg{req_wire.data(), req_wire.size()};
    std::array<foundation::ScatterBuffer, 2U> reply_segs{{
        foundation::ScatterBuffer{count_wire.data(), count_wire.size()},
        foundation::ScatterBuffer{reinterpret_cast<std::uint8_t*>(out_entries.data()),
                                  out_entries.size_bytes()},
    }};
    const std::size_t reply_seg_count = out_entries.empty() ? 1U : 2U;
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::QueryNeighborGraph),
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
    if (actual_count > out_entries.size()) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    co_return actual_count;
  }

  // --- PortNum 65 Archive-Router Discovery & Offline History Replay ---

  // Lists recently heard PortNum 65 archive-router nodes (`ROUTER_HEARTBEAT` advertisements),
  // ordered by signal quality / hop proximity.
  [[nodiscard]] foundation::Expected<std::size_t> discover_archive_routers(
      std::span<StoreForwardRouterRecord> out_routers,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_discover_archive_routers(
      std::span<StoreForwardRouterRecord> out_routers,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    std::array<std::uint8_t, 4U> req_wire{};
    const std::uint32_t cap32 =
        (out_routers.size() > 0xFFFFFFFFULL) ? 0xFFFFFFFFU
                                             : static_cast<std::uint32_t>(out_routers.size());
    foundation::write_little_endian_u32(req_wire.data(), cap32);
    std::array<std::uint8_t, 4U> count_wire{};
    const foundation::ConstScatterBuffer send_seg{req_wire.data(), req_wire.size()};
    std::array<foundation::ScatterBuffer, 2U> reply_segs{{
        foundation::ScatterBuffer{count_wire.data(), count_wire.size()},
        foundation::ScatterBuffer{reinterpret_cast<std::uint8_t*>(out_routers.data()),
                                  out_routers.size_bytes()},
    }};
    const std::size_t reply_seg_count = out_routers.empty() ? 1U : 2U;
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::DiscoverArchiveRouters),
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
    if (actual_count > out_routers.size()) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    co_return actual_count;
  }

  // Broadcasts an active PortNum 65 `CLIENT_PING` probe to solicit immediate archive-router
  // announcements on the mesh.
  [[nodiscard]] foundation::Expected<PacketId> probe_archive_routers(
      std::uint8_t hop_limit = 3U,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<PacketId>> async_probe_archive_routers(
      std::uint8_t hop_limit = 3U,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (hop_limit > kMeshtasticMaxHopLimit) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }
    std::array<std::uint8_t, 4U> rep_wire{};
    const foundation::ConstScatterBuffer send_seg{&hop_limit, sizeof(hop_limit)};
    const foundation::ScatterBuffer reply_seg{rep_wire.data(), rep_wire.size()};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::ProbeArchiveRouters),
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

  [[nodiscard]] foundation::Expected<PacketId> request_router_history_replay(
      const RouterHistoryReplayRequest& request,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<PacketId>>
  async_request_router_history_replay(
      RouterHistoryReplayRequest request, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    std::array<std::uint8_t, 10U> req_wire{};
    foundation::write_little_endian_u32(req_wire.data() + 0U, request.target_archive_router.raw());
    foundation::write_little_endian_u32(req_wire.data() + 4U, request.history_window_minutes);
    foundation::write_little_endian_u16(req_wire.data() + 8U, request.max_messages_to_replay);

    std::array<std::uint8_t, 4U> rep_wire{};
    const foundation::ConstScatterBuffer send_seg{req_wire.data(), req_wire.size()};
    const foundation::ScatterBuffer reply_seg{rep_wire.data(), rep_wire.size()};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::RequestRouterHistoryReplay),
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

  // Queries current or completed status of a PortNum 65 history replay transaction (`invalid()`
  // queries the most recent replay session).
  [[nodiscard]] foundation::Expected<RouterHistoryReplayStatus> query_history_replay_status(
      PacketId request_packet_id = PacketId::invalid(),
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<RouterHistoryReplayStatus>>
  async_query_history_replay_status(
      PacketId request_packet_id = PacketId::invalid(),
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    std::array<std::uint8_t, 4U> req_wire{};
    foundation::write_little_endian_u32(req_wire.data(), request_packet_id.raw());
    RouterHistoryReplayStatus status{};
    const foundation::ConstScatterBuffer send_seg{req_wire.data(), req_wire.size()};
    const foundation::ScatterBuffer reply_seg{reinterpret_cast<std::uint8_t*>(&status),
                                              sizeof(status)};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::QueryHistoryReplayStatus),
        std::span<const foundation::ConstScatterBuffer>{&send_seg, 1U}, {},
        std::span<const foundation::ScatterBuffer>{&reply_seg, 1U}, {}, deadline, executor);
    if (!outcome.has_value()) {
      co_return foundation::unexpected(outcome.error());
    }
    if (outcome.value().reply_bytes_received != sizeof(status)) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    co_return status;
  }

  // Initiates a PortNum 65 history replay request and suspends non-blockingly on `WaitSet` until
  // the archive router finishes streaming all cached messages (or `deadline` expires).
  [[nodiscard]] coroutines::Task<foundation::Expected<RouterHistoryReplayStatus>>
  async_replay_router_history_until_complete(
      RouterHistoryReplayRequest request,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    std::array<std::uint8_t, 10U> req_wire{};
    foundation::write_little_endian_u32(req_wire.data() + 0U, request.target_archive_router.raw());
    foundation::write_little_endian_u32(req_wire.data() + 4U, request.history_window_minutes);
    foundation::write_little_endian_u16(req_wire.data() + 8U, request.max_messages_to_replay);

    RouterHistoryReplayStatus final_status{};
    const foundation::ConstScatterBuffer send_seg{req_wire.data(), req_wire.size()};
    const foundation::ScatterBuffer reply_seg{reinterpret_cast<std::uint8_t*>(&final_status),
                                              sizeof(final_status)};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::ReplayRouterHistoryUntilComplete),
        std::span<const foundation::ConstScatterBuffer>{&send_seg, 1U}, {},
        std::span<const foundation::ScatterBuffer>{&reply_seg, 1U}, {}, deadline, executor);
    if (!outcome.has_value()) {
      co_return foundation::unexpected(outcome.error());
    }
    if (outcome.value().reply_bytes_received != sizeof(final_status)) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    co_return final_status;
  }

  [[nodiscard]] foundation::Expected<RouterHistoryReplaySubscription>
  subscribe_history_replay_status(
      ipc::EventBusClient& event_bus, ipc::SubscribeOptions options = {}) const noexcept;

 private:
  ipc::RpcClient rpc_{};
};

}  // namespace gbx::api::mesh_radio
