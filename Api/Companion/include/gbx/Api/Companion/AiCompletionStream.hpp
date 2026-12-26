/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiCompanion
 * File:   AiCompletionStream.hpp
 *
 * Layer 2 companion bridge protocol, sync, mail, RSS, and AI API header for ai completion stream.
 * Primary types: AiDeltaKind, AiCompletionUsageReport, AiStreamDelta, AiCompletionStream.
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
#include <string_view>
#include <utility>

#include "gbx/Api/Companion/AiConversation.hpp"
#include "gbx/Api/Companion/BridgeEndpointConfig.hpp"
#include "gbx/Api/Ipc/Channel.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::companion {

enum class AiDeltaKind : std::uint8_t {
  AssistantContentToken = 0,
  ReasoningThoughtToken = 1,
  StreamCompleted = 2,
  StreamAbortedOrFailed = 3,
};

struct AiCompletionUsageReport {
  std::uint32_t prompt_tokens{0U};
  std::uint32_t reasoning_tokens{0U};
  std::uint32_t completion_tokens{0U};
  std::uint32_t time_to_first_token_ms{0U};
  std::uint32_t total_latency_ms{0U};
  bool persisted_to_markdown_on_sd{false};

  [[nodiscard]] constexpr std::uint32_t total_tokens() const noexcept {
    return prompt_tokens + reasoning_tokens + completion_tokens;
  }
};

// Incremental UTF-8 token delta delivered during live LLM streaming onto the 320x240 display.
struct AiStreamDelta {
  static constexpr std::size_t kMaxChunkBytes = 255U;

  AiDeltaKind kind{AiDeltaKind::AssistantContentToken};
  std::uint32_t sequence_index{0U};
  foundation::StaticString<kMaxChunkBytes> utf8_chunk{};
  AiCompletionUsageReport final_usage{};
  foundation::Status terminal_status{foundation::Status::ok()};

  [[nodiscard]] constexpr bool is_terminal() const noexcept {
    return kind == AiDeltaKind::StreamCompleted || kind == AiDeltaKind::StreamAbortedOrFailed;
  }
};

// Move-only RAII live token-streaming session streaming `AiStreamDelta` chunks from either
// `gearbox-bridge` or direct provider SSE while simultaneously appending to `/sd/notes/ai_chats/*.md`.
class AiCompletionStream {
 public:
  static constexpr std::uint16_t kPulseCodeAbortGeneration = 0x0601U;

  AiCompletionStream() noexcept = default;

  AiCompletionStream(AiConversationId conversation_id, std::uint64_t request_id,
                     ipc::Channel delta_channel, ipc::RpcClient abort_control_rpc) noexcept
      : conversation_id_(conversation_id),
        request_id_(request_id),
        delta_channel_(std::move(delta_channel)),
        abort_rpc_(std::move(abort_control_rpc)) {}

  AiCompletionStream(const AiCompletionStream&) = delete;
  AiCompletionStream& operator=(const AiCompletionStream&) = delete;

  AiCompletionStream(AiCompletionStream&& other) noexcept
      : conversation_id_(other.conversation_id_),
        request_id_(std::exchange(other.request_id_, 0ULL)),
        delta_channel_(std::move(other.delta_channel_)),
        abort_rpc_(std::move(other.abort_rpc_)),
        finished_(std::exchange(other.finished_, true)),
        final_report_(other.final_report_) {}

  AiCompletionStream& operator=(AiCompletionStream&& other) noexcept {
    if (this != &other) {
      if (!finished_ && is_active()) {
        (void)abort_generation();
      }
      conversation_id_ = other.conversation_id_;
      request_id_ = std::exchange(other.request_id_, 0ULL);
      delta_channel_ = std::move(other.delta_channel_);
      abort_rpc_ = std::move(other.abort_rpc_);
      finished_ = std::exchange(other.finished_, true);
      final_report_ = other.final_report_;
    }
    return *this;
  }

  ~AiCompletionStream() noexcept {
    if (!finished_ && is_active()) {
      (void)abort_generation();
    }
  }

  [[nodiscard]] bool is_active() const noexcept {
    return request_id_ != 0ULL && delta_channel_.is_valid();
  }
  [[nodiscard]] explicit operator bool() const noexcept { return is_active(); }
  [[nodiscard]] bool is_finished() const noexcept { return finished_; }
  [[nodiscard]] AiConversationId conversation_id() const noexcept { return conversation_id_; }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return delta_channel_.handle(); }

  [[nodiscard]] const foundation::Optional<AiCompletionUsageReport>& final_usage_report()
      const noexcept {
    return final_report_;
  }

  [[nodiscard]] foundation::Expected<AiStreamDelta> try_next_chunk() noexcept {
    if (!is_active()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    AiStreamDelta delta{};
    auto raw_span = std::span<std::uint8_t>{reinterpret_cast<std::uint8_t*>(&delta), sizeof(delta)};
    const auto pkt = delta_channel_.receive(raw_span);
    if (!pkt.has_value()) {
      return foundation::unexpected(pkt.error());
    }
    if (pkt.value().copied_payload_bytes != sizeof(AiStreamDelta)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    if (delta.is_terminal()) {
      finished_ = true;
      final_report_ = delta.final_usage;
    }
    return delta;
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<AiStreamDelta>> async_next_chunk(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    if (!is_active()) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    AiStreamDelta delta{};
    auto raw_span = std::span<std::uint8_t>{reinterpret_cast<std::uint8_t*>(&delta), sizeof(delta)};
    const auto pkt = co_await delta_channel_.async_receive(raw_span, {}, deadline, executor);
    if (!pkt.has_value()) {
      co_return foundation::unexpected(pkt.error());
    }
    if (pkt.value().copied_payload_bytes != sizeof(AiStreamDelta)) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    if (delta.is_terminal()) {
      finished_ = true;
      final_report_ = delta.final_usage;
    }
    co_return delta;
  }

  // Immediately cancels remote token generation (saving API tokens & Wi-Fi radio uptime).
  [[nodiscard]] foundation::Status abort_generation() noexcept {
    finished_ = true;
    if (!abort_rpc_.is_connected() || request_id_ == 0ULL) {
      return foundation::Status::ok();
    }
    return abort_rpc_.send_user_pulse(kPulseCodeAbortGeneration, request_id_);
  }

 private:
  AiConversationId conversation_id_{};
  std::uint64_t request_id_{0ULL};
  ipc::Channel delta_channel_{};
  ipc::RpcClient abort_rpc_{};
  bool finished_{false};
  foundation::Optional<AiCompletionUsageReport> final_report_{foundation::kNullOpt};
};

}  // namespace gbx::api::companion
