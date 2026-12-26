/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMeshRadio
 * File:   TracerouteSession.hpp
 *
 * Layer 2 mesh radio protocol, routing, node directory, and packet API header for traceroute session.
 * Primary types: TracerouteHop, TracerouteReport, TracerouteSession, RpcMethod.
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
#include <utility>

#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/MeshRadio/MeshProtocol.hpp"
#include "gbx/Api/MeshRadio/NodeIdentity.hpp"
#include "gbx/Api/MeshRadio/PacketEnvelope.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/ScatterBuffer.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::mesh_radio {

inline constexpr std::size_t kMaxTracerouteHops = kMeshCoreMaxHopLimit;
inline constexpr std::uint8_t kProtocolDefaultMaxHops = 0U;
inline constexpr std::int8_t kUnknownHopSnrQuarterDb = -128;

[[nodiscard]] constexpr foundation::Expected<std::uint8_t> resolve_traceroute_hop_limit(
    MeshProtocolKind protocol, std::uint8_t requested_max_hops) noexcept {
  const std::uint8_t proto_max = protocol_descriptor_for(protocol).max_hop_count;
  if (requested_max_hops == kProtocolDefaultMaxHops) {
    return proto_max;
  }
  if (requested_max_hops > proto_max) {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
  }
  return requested_max_hops;
}

// Single relay hop recorded along an outbound or return LoRa traceroute probe.
struct TracerouteHop {
  NodeIdentity relay_node{};
  std::int8_t snr_quarter_db{kUnknownHopSnrQuarterDb};  // 0.25 dB increments

  [[nodiscard]] constexpr bool has_snr_measurement() const noexcept {
    return snr_quarter_db != kUnknownHopSnrQuarterDb;
  }

  // SNR in tenths of a decibel (`-35` = -3.5 dB, `105` = +10.5 dB).
  [[nodiscard]] constexpr std::int16_t snr_tenths_db() const noexcept {
    if (!has_snr_measurement()) {
      return 0;
    }
    return static_cast<std::int16_t>((static_cast<std::int32_t>(snr_quarter_db) * 10) / 4);
  }
};

// Complete asymmetric multi-hop RF route report between `origin_node` and `target_node`.
// Enforces protocol-specific hop limits (`7` for Meshtastic, `64` for MeshCore).
class TracerouteReport {
 public:
  PacketId probe_packet_id{};
  MeshProtocolKind protocol{MeshProtocolKind::Meshtastic};
  NodeIdentity origin_node{};
  NodeIdentity target_node{};
  std::uint32_t round_trip_time_ms{0U};
  std::int8_t destination_rx_snr_quarter_db{kUnknownHopSnrQuarterDb};
  std::int8_t origin_rx_snr_quarter_db{kUnknownHopSnrQuarterDb};
  bool destination_reached{false};

  [[nodiscard]] constexpr std::uint8_t max_hops_for_protocol() const noexcept {
    const std::uint8_t proto_cap = protocol_descriptor_for(protocol).max_hop_count;
    return (proto_cap <= kMaxTracerouteHops) ? proto_cap
                                             : static_cast<std::uint8_t>(kMaxTracerouteHops);
  }

  [[nodiscard]] constexpr bool append_outbound_hop(const TracerouteHop& hop) noexcept {
    if (outbound_count_ >= max_hops_for_protocol()) {
      return false;
    }
    outbound_hops_[outbound_count_++] = hop;
    return true;
  }

  [[nodiscard]] constexpr bool append_return_hop(const TracerouteHop& hop) noexcept {
    if (return_count_ >= max_hops_for_protocol()) {
      return false;
    }
    return_hops_[return_count_++] = hop;
    return true;
  }

  [[nodiscard]] std::span<const TracerouteHop> outbound_hops() const noexcept {
    const std::size_t cap = max_hops_for_protocol();
    const std::size_t n = (outbound_count_ <= cap) ? outbound_count_ : cap;
    return std::span<const TracerouteHop>{outbound_hops_.data(), n};
  }

  [[nodiscard]] std::span<const TracerouteHop> return_hops() const noexcept {
    const std::size_t cap = max_hops_for_protocol();
    const std::size_t n = (return_count_ <= cap) ? return_count_ : cap;
    return std::span<const TracerouteHop>{return_hops_.data(), n};
  }

  [[nodiscard]] constexpr std::uint8_t outbound_hop_count() const noexcept {
    return outbound_count_;
  }
  [[nodiscard]] constexpr std::uint8_t return_hop_count() const noexcept { return return_count_; }
  [[nodiscard]] constexpr bool is_direct_zero_hop() const noexcept {
    return destination_reached && outbound_count_ == 0U && return_count_ == 0U;
  }

 private:
  std::array<TracerouteHop, kMaxTracerouteHops> outbound_hops_{};
  std::array<TracerouteHop, kMaxTracerouteHops> return_hops_{};
  std::uint8_t outbound_count_{0U};
  std::uint8_t return_count_{0U};
};

// Move-only RAII client session driving multi-hop RF traceroute probes across MeshCore (up to 64
// hops) or Meshtastic (up to 7 hops) repeaters.
class TracerouteSession {
 public:
  enum class RpcMethod : ipc::MethodOrdinal {
    StartTraceroute = 1U,
    CancelActiveProbe = 2U,
  };

  struct ProbeRequestWire {
    NodeIdentity target_node{};
    std::uint8_t max_hops{kProtocolDefaultMaxHops};
    std::uint8_t has_protocol_override{0U};
    MeshProtocolKind protocol_override{MeshProtocolKind::Meshtastic};
    std::uint8_t reserved{0U};
  };

  TracerouteSession() noexcept = default;
  explicit TracerouteSession(ipc::RpcClient rpc_client) noexcept : rpc_(std::move(rpc_client)) {}

  TracerouteSession(const TracerouteSession&) = delete;
  TracerouteSession& operator=(const TracerouteSession&) = delete;

  TracerouteSession(TracerouteSession&& other) noexcept
      : rpc_(std::move(other.rpc_)),
        active_probe_id_(std::exchange(other.active_probe_id_, PacketId::invalid())) {}

  TracerouteSession& operator=(TracerouteSession&& other) noexcept {
    if (this != &other) {
      if (active_probe_id_.is_valid()) {
        (void)cancel_active_probe();
      }
      rpc_ = std::move(other.rpc_);
      active_probe_id_ = std::exchange(other.active_probe_id_, PacketId::invalid());
    }
    return *this;
  }

  ~TracerouteSession() noexcept {
    if (active_probe_id_.is_valid()) {
      (void)cancel_active_probe();
    }
  }

  [[nodiscard]] static foundation::Expected<TracerouteSession> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static TracerouteSession adopt(ipc::RpcClient rpc_client) noexcept {
    return TracerouteSession{std::move(rpc_client)};
  }

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] PacketId active_probe_id() const noexcept { return active_probe_id_; }

  [[nodiscard]] foundation::Expected<TracerouteReport> start_traceroute(
      const NodeIdentity& target_node, foundation::Deadline deadline,
      std::uint8_t max_hops = kProtocolDefaultMaxHops) noexcept;

  [[nodiscard]] foundation::Expected<TracerouteReport> start_traceroute_for_protocol(
      const NodeIdentity& target_node, MeshProtocolKind protocol, foundation::Deadline deadline,
      std::uint8_t max_hops = kProtocolDefaultMaxHops) noexcept;

  // Non-blocking WaitSet-driven coroutine traceroute depositing the result directly into
  // `out_report` (compact `< 256`-byte coroutine frame suitable for fixed `CoroutineFramePool`s).
  [[nodiscard]] coroutines::Task<foundation::Status> async_start_traceroute_into(
      NodeIdentity target_node, TracerouteReport& out_report, foundation::Deadline deadline,
      std::uint8_t max_hops = kProtocolDefaultMaxHops,
      coroutines::IAsyncExecutor* executor = nullptr) noexcept {
    if (!target_node.is_valid()) {
      co_return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    if (max_hops > kMaxHopLimit) {
      co_return foundation::Status{foundation::StatusCode::OutOfRange};
    }
    const ProbeRequestWire req{target_node, max_hops, 0U, MeshProtocolKind::Meshtastic, 0U};
    const foundation::ConstScatterBuffer send_seg{reinterpret_cast<const std::uint8_t*>(&req),
                                                  sizeof(req)};
    const foundation::ScatterBuffer reply_seg{reinterpret_cast<std::uint8_t*>(&out_report),
                                              sizeof(out_report)};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::StartTraceroute),
        std::span<const foundation::ConstScatterBuffer>{&send_seg, 1U}, {},
        std::span<const foundation::ScatterBuffer>{&reply_seg, 1U}, {}, deadline, executor);
    if (!outcome.has_value()) {
      co_return outcome.error();
    }
    if (outcome.value().reply_bytes_received != sizeof(out_report)) {
      co_return foundation::Status{foundation::StatusCode::MalformedPayload};
    }
    active_probe_id_ = PacketId::invalid();
    co_return foundation::Status::ok();
  }

  // Non-blocking WaitSet-driven coroutine traceroute (never blocking the cooperative EventLoop
  // during 15..30s multi-hop LoRa probes; auto-cancels via `RpcClient` RAII guard on timeout).
  [[nodiscard]] coroutines::Task<foundation::Expected<TracerouteReport>> async_start_traceroute(
      NodeIdentity target_node, foundation::Deadline deadline,
      std::uint8_t max_hops = kProtocolDefaultMaxHops,
      coroutines::IAsyncExecutor* executor = nullptr) noexcept {
    TracerouteReport report{};
    const foundation::Status st =
        co_await async_start_traceroute_into(target_node, report, deadline, max_hops, executor);
    if (!st.is_ok()) {
      co_return foundation::unexpected(st);
    }
    co_return report;
  }

  [[nodiscard]] foundation::Status cancel_active_probe() noexcept;

 private:
  ipc::RpcClient rpc_{};
  PacketId active_probe_id_{};
};

static_assert([]() constexpr {
  TracerouteReport mt_rep{};
  mt_rep.protocol = MeshProtocolKind::Meshtastic;
  for (std::uint8_t i = 0U; i < 7U; ++i) {
    if (!mt_rep.append_outbound_hop(TracerouteHop{})) return false;
  }
  if (mt_rep.append_outbound_hop(TracerouteHop{})) return false;

  TracerouteReport mc_rep{};
  mc_rep.protocol = MeshProtocolKind::MeshCore;
  for (std::uint8_t i = 0U; i < 16U; ++i) {
    if (!mc_rep.append_outbound_hop(TracerouteHop{})) return false;
  }
  return mc_rep.outbound_hop_count() == 16U && mc_rep.max_hops_for_protocol() == 64U;
}());

}  // namespace gbx::api::mesh_radio
