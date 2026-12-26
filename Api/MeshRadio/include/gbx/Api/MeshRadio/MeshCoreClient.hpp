/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMeshRadio
 * File:   MeshCoreClient.hpp
 *
 * Layer 2 mesh radio protocol, routing, node directory, and packet API header for mesh core client.
 * Primary types: MeshCoreRoutingStrategy, MeshCoreSourcePath, MeshCoreContactAdvertisement, RoomSessionIdTag.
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

#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/MeshRadio/MeshChannelConfig.hpp"
#include "gbx/Api/MeshRadio/NodeIdentity.hpp"
#include "gbx/Api/MeshRadio/NodeRecord.hpp"
#include "gbx/Api/MeshRadio/PacketEnvelope.hpp"
#include "gbx/Api/Security/KeyStoreClient.hpp"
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
#include "gbx/Foundation/StrongId.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::mesh_radio {

inline constexpr std::size_t kMaxMeshCorePathHops = kMeshCoreMaxHopLimit;
inline constexpr std::size_t kEd25519SignatureBytes = 64U;
inline constexpr std::size_t kMaxRoomPostBytes = 180U;

// MeshCore routing strategy per contact: initial flood route discovery automatically locks onto a
// deterministic 1-byte-per-repeater source path to minimize mesh airtime congestion.
enum class MeshCoreRoutingStrategy : std::uint8_t {
  FloodRouteDiscovery = 0,
  DeterministicPathHash = 1,
  DirectZeroHopOnly = 2,
};

// Ordered sequence of 1-byte MeshCore repeater public-key prefixes defining an explicit RF path
// (up to 64 hops in MeshCore v1 framing).
class MeshCoreSourcePath {
 public:
  constexpr MeshCoreSourcePath() noexcept = default;

  [[nodiscard]] constexpr bool append_hop_hash(std::uint8_t repeater_hash_byte) noexcept {
    if (hop_count_ >= kMaxMeshCorePathHops) {
      return false;
    }
    hop_hashes_[hop_count_++] = repeater_hash_byte;
    return true;
  }

  [[nodiscard]] constexpr bool append_repeater(const NodeIdentity& repeater_identity) noexcept {
    return append_hop_hash(repeater_identity.meshcore_path_hash_byte());
  }

  constexpr void clear() noexcept { hop_count_ = 0U; }

  [[nodiscard]] constexpr std::uint8_t hop_count() const noexcept { return hop_count_; }
  [[nodiscard]] constexpr bool empty() const noexcept { return hop_count_ == 0U; }

  [[nodiscard]] std::span<const std::uint8_t> hop_hashes() const noexcept {
    const std::size_t count =
        (hop_count_ <= kMaxMeshCorePathHops) ? hop_count_ : kMaxMeshCorePathHops;
    return std::span<const std::uint8_t>{hop_hashes_.data(), count};
  }

  [[nodiscard]] constexpr MeshCoreSourcePath reversed() const noexcept {
    MeshCoreSourcePath rev{};
    for (std::uint8_t i = hop_count_; i > 0U; --i) {
      (void)rev.append_hop_hash(hop_hashes_[i - 1U]);
    }
    return rev;
  }

  [[nodiscard]] constexpr bool operator==(const MeshCoreSourcePath& other) const noexcept {
    if (hop_count_ != other.hop_count_) {
      return false;
    }
    for (std::uint8_t i = 0U; i < hop_count_; ++i) {
      if (hop_hashes_[i] != other.hop_hashes_[i]) {
        return false;
      }
    }
    return true;
  }

 private:
  std::array<std::uint8_t, kMaxMeshCorePathHops> hop_hashes_{};
  std::uint8_t hop_count_{0U};
};

// Signed Ed25519 MeshCore self/peer contact advertisement packet.
struct MeshCoreContactAdvertisement {
  NodeIdentity identity{};
  NodeRole advertised_role{NodeRole::Client};
  foundation::StaticString<NodeRecord::kShortNameMaxBytes> short_name{};
  foundation::StaticString<NodeRecord::kLongNameMaxBytes> long_name{};
  foundation::Optional<NodeKnownPosition> position{};
  system::UtcTimestamp advertised_at_utc{};
  std::array<std::uint8_t, kEd25519SignatureBytes> ed25519_signature{};
};

struct RoomSessionIdTag {};
using RoomSessionId = foundation::StrongId<RoomSessionIdTag, std::uint64_t>;

// Bulletin-board message stored on an autonomous MeshCore `RoomServer` repeater node.
struct MeshCoreRoomPost {
  std::uint64_t room_sequence_number{0ULL};
  NodeIdentity room_server{};
  NodeIdentity author{};
  system::UtcTimestamp posted_at_utc{};
  foundation::StaticString<kMaxRoomPostBytes> utf8_text{};
};

// Client exposing MeshCore protocol capabilities: group-channel AES PSK slot configuration,
// deterministic 1-byte path-hash source routing (up to 64 hops), signed Ed25519 contact
// advertisements, and `RoomServer` authentication + offline message sync.
class MeshCoreClient {
 public:
  enum class RpcMethod : ipc::MethodOrdinal {
    ConfigurePeerRouting = 1U,
    QueryLearnedPath = 2U,
    BroadcastContactAdvertisement = 3U,
    AuthenticateRoomServer = 4U,
    SyncRoomMessages = 5U,
    PostRoomMessage = 6U,
    SetChannelConfig = 7U,
    GetChannelConfig = 8U,
  };

  MeshCoreClient() noexcept = default;
  explicit MeshCoreClient(ipc::RpcClient rpc_client) noexcept : rpc_(std::move(rpc_client)) {}

  MeshCoreClient(const MeshCoreClient&) = delete;
  MeshCoreClient& operator=(const MeshCoreClient&) = delete;
  MeshCoreClient(MeshCoreClient&&) noexcept = default;
  MeshCoreClient& operator=(MeshCoreClient&&) noexcept = default;
  ~MeshCoreClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<MeshCoreClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static MeshCoreClient adopt(ipc::RpcClient rpc_client) noexcept {
    return MeshCoreClient{std::move(rpc_client)};
  }

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }

  // --- MeshCore Group-Channel PSK Slot Configuration (Slots 0..7) ---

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

  // --- Deterministic Path-Hash Source Routing vs Flood Discovery ---

  [[nodiscard]] foundation::Status configure_peer_routing(
      const NodeIdentity& peer, MeshCoreRoutingStrategy strategy,
      const MeshCoreSourcePath& pinned_path = {},
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_configure_peer_routing(
      NodeIdentity peer, MeshCoreRoutingStrategy strategy,
      MeshCoreSourcePath pinned_path = {},
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!peer.is_valid()) {
      co_return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    struct RoutingRequestWire {
      NodeIdentity peer_id{};
      MeshCoreRoutingStrategy routing_strategy{MeshCoreRoutingStrategy::FloodRouteDiscovery};
      MeshCoreSourcePath path{};
    };
    const RoutingRequestWire req{peer, strategy, pinned_path};
    const foundation::ConstScatterBuffer send_seg{reinterpret_cast<const std::uint8_t*>(&req),
                                                  sizeof(req)};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::ConfigurePeerRouting),
        std::span<const foundation::ConstScatterBuffer>{&send_seg, 1U}, {}, {}, {}, deadline,
        executor);
    co_return outcome.has_value() ? foundation::Status::ok() : outcome.error();
  }

  [[nodiscard]] foundation::Expected<MeshCoreSourcePath> query_learned_path(
      const NodeIdentity& peer,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<MeshCoreSourcePath>> async_query_learned_path(
      NodeIdentity peer,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!peer.is_valid()) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    MeshCoreSourcePath path{};
    const foundation::ConstScatterBuffer send_seg{reinterpret_cast<const std::uint8_t*>(&peer),
                                                  sizeof(peer)};
    const foundation::ScatterBuffer reply_seg{reinterpret_cast<std::uint8_t*>(&path), sizeof(path)};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::QueryLearnedPath),
        std::span<const foundation::ConstScatterBuffer>{&send_seg, 1U}, {},
        std::span<const foundation::ScatterBuffer>{&reply_seg, 1U}, {}, deadline, executor);
    if (!outcome.has_value()) {
      co_return foundation::unexpected(outcome.error());
    }
    if (outcome.value().reply_bytes_received != sizeof(path)) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    co_return path;
  }

  [[nodiscard]] foundation::Status reset_peer_to_flood_discovery(
      const NodeIdentity& peer,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    return configure_peer_routing(peer, MeshCoreRoutingStrategy::FloodRouteDiscovery, {}, deadline);
  }

  // --- Signed Contact Advertisement ---

  [[nodiscard]] foundation::Expected<PacketId> broadcast_contact_advertisement(
      bool multi_hop_flood = false,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<PacketId>>
  async_broadcast_contact_advertisement(
      bool multi_hop_flood = false, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    const std::uint8_t req_byte = multi_hop_flood ? 1U : 0U;
    std::array<std::uint8_t, 4U> rep_wire{};
    const foundation::ConstScatterBuffer send_seg{&req_byte, sizeof(req_byte)};
    const foundation::ScatterBuffer reply_seg{rep_wire.data(), rep_wire.size()};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::BroadcastContactAdvertisement),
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

  // --- MeshCore `RoomServer` Authentication & Offline Bulletin Sync ---

  // Authenticates to a remote `RoomServer` using a password/token sealed in `credentials_key_slot`.
  [[nodiscard]] foundation::Expected<RoomSessionId> authenticate_room_server(
      const NodeIdentity& room_server_node, security::KeySlotId credentials_key_slot,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<RoomSessionId>>
  async_authenticate_room_server(
      NodeIdentity room_server_node, security::KeySlotId credentials_key_slot,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!room_server_node.is_valid()) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    if (!credentials_key_slot.is_valid()) {
      co_return foundation::unexpected(make_mesh_radio_status(MeshRadioError::KeySlotRequired));
    }
    struct AuthRequestWire {
      NodeIdentity room_node{};
      std::uint32_t key_slot_raw{0U};
    };
    const AuthRequestWire req{room_server_node, credentials_key_slot.raw()};
    std::array<std::uint8_t, 8U> rep_wire{};
    const foundation::ConstScatterBuffer send_seg{reinterpret_cast<const std::uint8_t*>(&req),
                                                  sizeof(req)};
    const foundation::ScatterBuffer reply_seg{rep_wire.data(), rep_wire.size()};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::AuthenticateRoomServer),
        std::span<const foundation::ConstScatterBuffer>{&send_seg, 1U}, {},
        std::span<const foundation::ScatterBuffer>{&reply_seg, 1U}, {}, deadline, executor);
    if (!outcome.has_value()) {
      co_return foundation::unexpected(outcome.error());
    }
    if (outcome.value().reply_bytes_received != rep_wire.size()) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    co_return RoomSessionId{foundation::read_little_endian_u64(rep_wire.data())};
  }

  // Pulls missed offline room posts strictly newer than `since_sequence_number`.
  [[nodiscard]] foundation::Expected<std::size_t> sync_room_messages(
      RoomSessionId room_session, std::uint64_t since_sequence_number,
      std::span<MeshCoreRoomPost> out_posts,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  template <std::size_t Capacity>
  [[nodiscard]] foundation::Expected<std::size_t> sync_room_messages_into(
      RoomSessionId room_session, std::uint64_t since_sequence_number,
      foundation::FixedVector<MeshCoreRoomPost, Capacity>& out_posts,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    out_posts.clear();
    std::array<MeshCoreRoomPost, Capacity> staging{};
    const auto res = sync_room_messages(room_session, since_sequence_number, staging, deadline);
    if (!res.has_value()) {
      return foundation::unexpected(res.error());
    }
    for (std::size_t i = 0U; i < res.value(); ++i) {
      (void)out_posts.push_back(staging[i]);
    }
    return out_posts.size();
  }

  // Non-blocking WaitSet-driven scatter-gather coroutine RoomServer sync (never freezing the
  // EventLoop while multi-hop LoRa room packets stream in over several seconds).
  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_sync_room_messages(
      RoomSessionId room_session, std::uint64_t since_sequence_number,
      std::span<MeshCoreRoomPost> out_posts, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!room_session.is_valid()) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    std::array<std::uint8_t, 20U> req_wire{};
    foundation::write_little_endian_u64(req_wire.data() + 0U, room_session.raw());
    foundation::write_little_endian_u64(req_wire.data() + 8U, since_sequence_number);
    const std::uint32_t cap32 =
        (out_posts.size() > 0xFFFFFFFFULL) ? 0xFFFFFFFFU
                                           : static_cast<std::uint32_t>(out_posts.size());
    foundation::write_little_endian_u32(req_wire.data() + 16U, cap32);

    std::array<std::uint8_t, 4U> count_wire{};
    const foundation::ConstScatterBuffer send_seg{req_wire.data(), req_wire.size()};
    std::array<foundation::ScatterBuffer, 2U> reply_segs{{
        foundation::ScatterBuffer{count_wire.data(), count_wire.size()},
        foundation::ScatterBuffer{reinterpret_cast<std::uint8_t*>(out_posts.data()),
                                  out_posts.size_bytes()},
    }};
    const std::size_t reply_seg_count = out_posts.empty() ? 1U : 2U;

    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::SyncRoomMessages),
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
    if (actual_count > out_posts.size()) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    co_return actual_count;
  }

  [[nodiscard]] foundation::Expected<PacketId> post_room_message(
      RoomSessionId room_session, std::string_view utf8_message,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<PacketId>> async_post_room_message(
      RoomSessionId room_session, foundation::StaticString<kMaxRoomPostBytes> utf8_message,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!room_session.is_valid() || utf8_message.empty()) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    std::array<std::uint8_t, 12U> hdr_wire{};
    foundation::write_little_endian_u64(hdr_wire.data() + 0U, room_session.raw());
    foundation::write_little_endian_u32(hdr_wire.data() + 8U,
                                        static_cast<std::uint32_t>(utf8_message.size()));
    std::array<foundation::ConstScatterBuffer, 2U> send_segs{{
        foundation::ConstScatterBuffer{hdr_wire.data(), hdr_wire.size()},
        foundation::ConstScatterBuffer{
            reinterpret_cast<const std::uint8_t*>(utf8_message.c_str()), utf8_message.size()},
    }};
    std::array<std::uint8_t, 4U> rep_wire{};
    const foundation::ScatterBuffer reply_seg{rep_wire.data(), rep_wire.size()};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::PostRoomMessage), send_segs, {},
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

 private:
  ipc::RpcClient rpc_{};
};

static_assert(kMaxMeshCorePathHops == 64U);

}  // namespace gbx::api::mesh_radio
