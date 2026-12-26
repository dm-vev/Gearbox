/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiCompanion
 * File:   BridgeSession.hpp
 *
 * Layer 2 companion bridge protocol, sync, mail, RSS, and AI API header for bridge session.
 * Primary types: BridgeFeatureBit, BridgeNegotiatedCapabilities, BridgeDomainStream, BridgeSession.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Companion/BridgeEndpointConfig.hpp"
#include "gbx/Api/Companion/BridgeFrameHeader.hpp"
#include "gbx/Api/Companion/SyncDeltaCursor.hpp"
#include "gbx/Api/Ipc/Channel.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::companion {

enum class BridgeFeatureBit : std::uint32_t {
  None = 0U,
  TelegramMtprotoProxy = (1U << 0),
  MailImapSmtpRelay = (1U << 1),
  RssReadabilityExtractor = (1U << 2),
  Rgb565ThumbnailTranscoder = (1U << 3),
  MultiProviderAiGateway = (1U << 4),
  ContentAddressedBackupVault = (1U << 5),
  ZstdSharedDictionaries = (1U << 6),
};

using BridgeFeatureMask = foundation::Flags<BridgeFeatureBit>;

[[nodiscard]] constexpr BridgeFeatureMask operator|(BridgeFeatureBit lhs,
                                                    BridgeFeatureBit rhs) noexcept {
  return BridgeFeatureMask{lhs} | BridgeFeatureMask{rhs};
}

struct BridgeNegotiatedCapabilities {
  std::uint16_t server_major_version{1U};
  std::uint16_t server_minor_version{0U};
  BridgeFeatureMask enabled_features{};
  std::uint32_t max_frame_payload_bytes{BridgeFrameHeader::kMaxFramePayloadBytes};
  SyncDeltaCursor remote_head_cursors{};
  foundation::StaticString<63> bridge_instance_label{};
};

// Move-only RAII multiplexed logical sub-stream (`Telegram`, `Mail`, `Rss`, `AiAssistant`, `Backup`)
// opened inside an active `BridgeSession`.
class BridgeDomainStream {
 public:
  BridgeDomainStream() noexcept = default;

  BridgeDomainStream(StreamDomain stream_domain, std::uint32_t logical_stream_id,
                     std::uint64_t initial_cursor, ipc::Channel frame_pipe) noexcept
      : domain_(stream_domain),
        stream_id_(logical_stream_id),
        resume_cursor_(initial_cursor),
        pipe_(std::move(frame_pipe)) {}

  BridgeDomainStream(const BridgeDomainStream&) = delete;
  BridgeDomainStream& operator=(const BridgeDomainStream&) = delete;
  BridgeDomainStream(BridgeDomainStream&&) noexcept = default;
  BridgeDomainStream& operator=(BridgeDomainStream&&) noexcept = default;
  ~BridgeDomainStream() noexcept = default;

  [[nodiscard]] bool is_open() const noexcept { return stream_id_ != 0U && pipe_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_open(); }
  [[nodiscard]] StreamDomain domain() const noexcept { return domain_; }
  [[nodiscard]] std::uint32_t stream_id() const noexcept { return stream_id_; }
  [[nodiscard]] std::uint64_t resume_cursor() const noexcept { return resume_cursor_; }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return pipe_.handle(); }

  [[nodiscard]] foundation::Status send_frame(
      FrameOpcode opcode, std::span<const std::uint8_t> payload,
      CompressionFlags flags = {}) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_send_frame(
      FrameOpcode opcode, std::span<const std::uint8_t> payload,
      CompressionFlags flags = {},
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<BridgeFrameHeader> receive_frame(
      std::span<std::uint8_t> out_payload) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<BridgeFrameHeader>> async_receive_frame(
      std::span<std::uint8_t> out_payload,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  foundation::Status close() noexcept {
    stream_id_ = 0U;
    return pipe_.release_handle().reset();
  }

 private:
  StreamDomain domain_{StreamDomain::Control};
  std::uint32_t stream_id_{0U};
  std::uint64_t resume_cursor_{0ULL};
  ipc::Channel pipe_{};
};

// Move-only RAII authenticated `gearbox-bridge` multiplexed session acquiring a time-bounded
// Wi-Fi 2.4 GHz radio burst, verifying the pinned SPKI SHA-256 certificate, negotiating capabilities,
// resuming monotonic `SyncDeltaCursor` watermarks, and tearing down Wi-Fi cleanly on close.
class BridgeSession {
 public:
  static constexpr std::string_view kServiceName = "gbx.companion.bridge_mux";

  BridgeSession() noexcept = default;

  BridgeSession(ipc::RpcClient session_rpc, const BridgeEndpointConfig& endpoint_cfg,
                const BridgeNegotiatedCapabilities& negotiated) noexcept
      : rpc_(std::move(session_rpc)),
        endpoint_config_(endpoint_cfg),
        negotiated_(negotiated) {}

  BridgeSession(const BridgeSession&) = delete;
  BridgeSession& operator=(const BridgeSession&) = delete;
  BridgeSession(BridgeSession&&) noexcept = default;
  BridgeSession& operator=(BridgeSession&&) noexcept = default;
  ~BridgeSession() noexcept = default;

  // Wakes Wi-Fi 2.4 GHz (unless active Nokia profile is `Airplane`), establishes mTLS + SPKI-pinned
  // connection to `config`, and performs the initial `ClientHello` / cursor exchange.
  [[nodiscard]] static foundation::Expected<BridgeSession> connect_with_wifi_burst(
      const BridgeEndpointConfig& config,
      const SyncDeltaCursor& local_cursors = {},
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  // Non-blocking WaitSet-backed C++20 coroutine session establishment awaiting Wi-Fi association,
  // TLS 1.3 handshake, and `ServerHello` negotiation over IPC handle readiness without blocking
  // the caller's `EventLoop` thread.
  [[nodiscard]] static coroutines::Task<foundation::Expected<BridgeSession>>
  async_connect_with_wifi_burst(
      BridgeEndpointConfig config,
      SyncDeltaCursor local_cursors = {},
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return rpc_.handle(); }

  [[nodiscard]] const BridgeEndpointConfig& endpoint_config() const noexcept {
    return endpoint_config_;
  }
  [[nodiscard]] const BridgeNegotiatedCapabilities& capabilities() const noexcept {
    return negotiated_;
  }

  [[nodiscard]] foundation::Expected<foundation::Duration> ping_rtt(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<foundation::Duration>> async_ping_rtt(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<BridgeNegotiatedCapabilities> negotiate_capabilities(
      BridgeFeatureMask requested_features,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<BridgeNegotiatedCapabilities>>
  async_negotiate_capabilities(
      BridgeFeatureMask requested_features,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  // Opens a multiplexed domain stream resuming delta delivery strictly after `resume_from_cursor`.
  [[nodiscard]] foundation::Expected<BridgeDomainStream> open_domain_stream(
      StreamDomain domain, std::uint64_t resume_from_cursor = 0ULL,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<BridgeDomainStream>>
  async_open_domain_stream(
      StreamDomain domain, std::uint64_t resume_from_cursor = 0ULL,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Re-establishes transport after transient Wi-Fi drop and resumes from `latest_local_cursors`.
  [[nodiscard]] foundation::Status reconnect_with_cursor_resume(
      const SyncDeltaCursor& latest_local_cursors,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_reconnect_with_cursor_resume(
      SyncDeltaCursor latest_local_cursors,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  // Flushes pending acknowledgments and releases the Wi-Fi burst lease immediately to save LiPo power.
  foundation::Status close_and_release_wifi_burst() noexcept {
    return rpc_.release_handle().reset();
  }

 private:
  ipc::RpcClient rpc_{};
  BridgeEndpointConfig endpoint_config_{};
  BridgeNegotiatedCapabilities negotiated_{};
};

}  // namespace gbx::api::companion
