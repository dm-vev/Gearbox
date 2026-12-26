/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiIpc
 * File:   Channel.hpp
 *
 * Layer 2 inter-process messaging, RPC, pulse, and event-bus API header for channel.
 * Primary types: ChannelOptions, ChannelStats, ChannelReadMode, ReceivedChannelPacket.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

#include "gbx/Api/Ipc/MessageHeader.hpp"
#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Api/System/WaitSet.hpp"
#include "gbx/Api/System/WaitSignal.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/ScatterBuffer.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::ipc {

// Fluent configuration builder bounding per-direction quotas on a bidirectional `Channel` pair.
class ChannelOptions {
 public:
  constexpr ChannelOptions() noexcept = default;

  constexpr ChannelOptions& set_max_queued_messages(std::uint32_t max_messages) noexcept {
    max_queued_messages_ = max_messages;
    return *this;
  }

  constexpr ChannelOptions& set_max_queued_bytes(std::uint32_t max_bytes) noexcept {
    max_queued_bytes_ = max_bytes;
    return *this;
  }

  constexpr ChannelOptions& set_max_queued_handles(std::uint32_t max_handles) noexcept {
    max_queued_handles_ = max_handles;
    return *this;
  }

  [[nodiscard]] constexpr std::uint32_t max_queued_messages() const noexcept {
    return max_queued_messages_;
  }
  [[nodiscard]] constexpr std::uint32_t max_queued_bytes() const noexcept {
    return max_queued_bytes_;
  }
  [[nodiscard]] constexpr std::uint32_t max_queued_handles() const noexcept {
    return max_queued_handles_;
  }

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    if (max_queued_messages_ == 0U || max_queued_bytes_ == 0U) {
      return foundation::StatusCode::InvalidArgument;
    }
    return foundation::Status::ok();
  }

 private:
  std::uint32_t max_queued_messages_{kDefaultChannelMaxMessages};
  std::uint32_t max_queued_bytes_{kDefaultChannelMaxBytes};
  std::uint32_t max_queued_handles_{kDefaultChannelMaxHandles};
};

// Telemetry and quota accounting snapshot for a `Channel` endpoint.
struct ChannelStats {
  bool peer_closed{false};
  std::uint32_t queued_messages{0};
  std::uint32_t queued_bytes{0};
  std::uint32_t queued_handles{0};
  std::uint32_t max_queued_messages{0};
  std::uint32_t max_queued_bytes{0};
  std::uint32_t max_queued_handles{0};
  std::uint64_t total_messages_sent{0};
  std::uint64_t total_messages_received{0};
  std::uint64_t quota_rejections{0};

  [[nodiscard]] constexpr std::uint32_t byte_utilization_permille() const noexcept {
    if (max_queued_bytes == 0U) {
      return 0U;
    }
    return static_cast<std::uint32_t>(
        (static_cast<std::uint64_t>(queued_bytes) * 1000ULL) / max_queued_bytes);
  }
};

enum class ChannelReadMode : std::uint8_t {
  ExactDequeue = 0,       // Returns BufferTooSmall without dequeuing if buffers are undersized
  MayDiscardExcess = 1,   // Dequeues and truncates excess bytes / closes excess handles
  PeekWithoutDequeue = 2  // Inspects front MessageHeader and required byte/handle counts
};

// Delivery metadata produced by `Channel::receive` or `Channel::async_receive`.
struct ReceivedChannelPacket {
  MessageHeader header{};
  std::uint32_t actual_payload_bytes{0};
  std::uint32_t copied_payload_bytes{0};
  std::uint16_t actual_handle_count{0};
  std::uint16_t copied_handle_count{0};
  std::uint32_t remaining_queued_messages{0};
  system::ProcessId sender_process_id{};
  foundation::MonotonicTime timestamp{};

  [[nodiscard]] constexpr bool is_truncated() const noexcept {
    return copied_payload_bytes < actual_payload_bytes ||
           copied_handle_count < actual_handle_count ||
           header.flag_set().has(MessageFlag::Truncated);
  }
};

// Bidirectional asynchronous buffered IPC `Channel` endpoint with peer-closed signaling,
// handle transfer attenuation, scatter-gather writes, and bounded queue quotas.
class Channel {
 public:
  struct ConnectedPair;

  Channel() noexcept = default;
  explicit Channel(system::DescriptorHandle endpoint_handle) noexcept
      : handle_(std::move(endpoint_handle)) {}

  Channel(const Channel&) = delete;
  Channel& operator=(const Channel&) = delete;
  Channel(Channel&&) noexcept = default;
  Channel& operator=(Channel&&) noexcept = default;
  ~Channel() noexcept = default;

  // Creates an entangled bidirectional asynchronous Channel endpoint pair.
  [[nodiscard]] static foundation::Expected<ConnectedPair> create_pair(
      const ChannelOptions& options = {}) noexcept;

  [[nodiscard]] static Channel adopt(system::DescriptorHandle endpoint_handle) noexcept {
    return Channel{std::move(endpoint_handle)};
  }

  [[nodiscard]] bool is_valid() const noexcept { return handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_valid(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return handle_.borrow(); }
  [[nodiscard]] system::DescriptorHandle release_handle() noexcept { return std::move(handle_); }

  // Non-blocking enqueue of a packet onto the peer's receive queue (`QueueFull` / `PeerClosed`).
  [[nodiscard]] foundation::Status send(
      const MessageHeader& header,
      std::span<const std::uint8_t> payload = {},
      std::span<const TransferredHandleDescriptor> handles = {}) const noexcept;

  // RAII handle-batch overload releasing moved handles strictly upon successful kernel enqueue.
  [[nodiscard]] foundation::Status send(
      const MessageHeader& header,
      std::span<const std::uint8_t> payload,
      OutboundHandleBatch& handle_batch) const noexcept {
    const foundation::Status st = send(header, payload, handle_batch.descriptors());
    if (st.is_ok()) {
      handle_batch.release_transferred_move_handles();
    }
    return st;
  }

  [[nodiscard]] foundation::Status send_vectored(
      const MessageHeader& header,
      std::span<const foundation::ConstScatterBuffer> segments,
      std::span<const TransferredHandleDescriptor> handles = {}) const noexcept;

  [[nodiscard]] foundation::Status send_vectored(
      const MessageHeader& header,
      std::span<const foundation::ConstScatterBuffer> segments,
      OutboundHandleBatch& handle_batch) const noexcept {
    const foundation::Status st = send_vectored(header, segments, handle_batch.descriptors());
    if (st.is_ok()) {
      handle_batch.release_transferred_move_handles();
    }
    return st;
  }

  [[nodiscard]] foundation::Status send_writer(
      const MessageHeader& template_header, MessageWriter& writer,
      bool compute_crc32 = false) const noexcept {
    const auto finalized = writer.finalize_header(template_header, compute_crc32);
    if (!finalized.has_value()) {
      return finalized.error();
    }
    const foundation::Status st =
        send(finalized.value(), writer.written_span(), writer.attached_handles());
    if (st.is_ok()) {
      writer.release_transferred_move_handles();
    }
    return st;
  }

  [[nodiscard]] foundation::Status send_writer(
      const MessageHeader& template_header, const MessageWriter& writer,
      bool compute_crc32 = false) const noexcept {
    if (writer.has_owned_move_handles()) {
      return foundation::StatusCode::InvalidState;
    }
    const auto finalized = writer.finalize_header(template_header, compute_crc32);
    if (!finalized.has_value()) {
      return finalized.error();
    }
    return send(finalized.value(), writer.written_span(), writer.attached_handles());
  }

  // Non-blocking dequeue from this endpoint's incoming packet queue (`QueueEmpty` / `PeerClosed`).
  [[nodiscard]] foundation::Expected<ReceivedChannelPacket> receive(
      std::span<std::uint8_t> out_payload,
      std::span<system::DescriptorHandle> out_handles = {},
      ChannelReadMode read_mode = ChannelReadMode::ExactDequeue) const noexcept;

  // Non-blocking receive directly binding `out_reader`'s writable arena.
  [[nodiscard]] foundation::Expected<ReceivedChannelPacket> receive_into_reader(
      MessageReader& out_reader,
      ChannelReadMode read_mode = ChannelReadMode::ExactDequeue) const noexcept {
    const auto pkt = receive(out_reader.writable_receive_arena(),
                             out_reader.writable_handle_slots(), read_mode);
    if (!pkt.has_value()) {
      return foundation::unexpected(pkt.error());
    }
    const foundation::Status commit_st = out_reader.commit_received_into_arena(
        pkt.value().copied_payload_bytes, pkt.value().copied_handle_count);
    if (!commit_st.is_ok()) {
      return foundation::unexpected(commit_st);
    }
    return pkt;
  }

  // Inspects the front packet's header and required byte/handle sizes without dequeuing it.
  [[nodiscard]] foundation::Expected<ReceivedChannelPacket> peek_front() const noexcept {
    return receive({}, {}, ChannelReadMode::PeekWithoutDequeue);
  }

  // C++20 coroutine send waiting on `WaitSignal::Writable | PeerClosed` when backpressured.
  [[nodiscard]] coroutines::Task<foundation::Status> async_send(
      const MessageHeader& header,
      std::span<const std::uint8_t> payload = {},
      std::span<const TransferredHandleDescriptor> handles = {},
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      coroutines::IAsyncExecutor* executor = nullptr) const noexcept {
    if (!is_valid()) {
      co_return foundation::Status{foundation::StatusCode::InvalidHandle};
    }

    for (;;) {
      const foundation::Status st = send(header, payload, handles);
      if (st.code() != foundation::StatusCode::QueueFull &&
          st.code() != foundation::StatusCode::WouldBlock) {
        co_return st;
      }

      const system::SignalMask wait_mask =
          system::WaitSignal::Writable | system::WaitSignal::PeerClosed | system::WaitSignal::Error;
      const auto ready =
          co_await system::async_wait_handle_once(handle_.borrow(), wait_mask, deadline, executor);
      if (!ready.has_value()) {
        co_return ready.error();
      }
      if (ready.value().is_peer_closed()) {
        co_return foundation::Status{foundation::StatusCode::PeerClosed};
      }
    }
  }

  // C++20 coroutine send for `MessageWriter`, keeping attached `Move` handles owned across
  // `QueueFull` backpressure retries and releasing them strictly when the kernel enqueue succeeds.
  [[nodiscard]] coroutines::Task<foundation::Status> async_send_writer(
      const MessageHeader& template_header,
      MessageWriter& writer,
      bool compute_crc32 = false,
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      coroutines::IAsyncExecutor* executor = nullptr) const noexcept {
    if (!is_valid()) {
      co_return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    const auto finalized = writer.finalize_header(template_header, compute_crc32);
    if (!finalized.has_value()) {
      co_return finalized.error();
    }

    for (;;) {
      const foundation::Status st =
          send(finalized.value(), writer.written_span(), writer.attached_handles());
      if (st.is_ok()) {
        writer.release_transferred_move_handles();
        co_return st;
      }
      if (st.code() != foundation::StatusCode::QueueFull &&
          st.code() != foundation::StatusCode::WouldBlock) {
        co_return st;
      }

      const system::SignalMask wait_mask =
          system::WaitSignal::Writable | system::WaitSignal::PeerClosed | system::WaitSignal::Error;
      const auto ready =
          co_await system::async_wait_handle_once(handle_.borrow(), wait_mask, deadline, executor);
      if (!ready.has_value()) {
        co_return ready.error();
      }
      if (ready.value().is_peer_closed()) {
        co_return foundation::Status{foundation::StatusCode::PeerClosed};
      }
    }
  }

  // C++20 coroutine receive waiting on `WaitSignal::Readable | PeerClosed` when empty.
  [[nodiscard]] coroutines::Task<foundation::Expected<ReceivedChannelPacket>> async_receive(
      std::span<std::uint8_t> out_payload,
      std::span<system::DescriptorHandle> out_handles = {},
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      coroutines::IAsyncExecutor* executor = nullptr,
      ChannelReadMode read_mode = ChannelReadMode::ExactDequeue) const noexcept {
    if (!is_valid()) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }

    for (;;) {
      const auto pkt = receive(out_payload, out_handles, read_mode);
      if (pkt.has_value()) {
        co_return pkt.value();
      }
      if (pkt.error().code() != foundation::StatusCode::QueueEmpty &&
          pkt.error().code() != foundation::StatusCode::WouldBlock) {
        co_return foundation::unexpected(pkt.error());
      }

      const auto ready = co_await system::async_wait_handle_once(
          handle_.borrow(), system::SignalMask::channel_readable_or_closed(), deadline, executor);
      if (!ready.has_value()) {
        co_return foundation::unexpected(ready.error());
      }
      if (ready.value().is_peer_closed() && !ready.value().is_readable()) {
        const auto drain_attempt = receive(out_payload, out_handles, read_mode);
        if (drain_attempt.has_value()) {
          co_return drain_attempt.value();
        }
        co_return foundation::unexpected(foundation::Status{foundation::StatusCode::PeerClosed});
      }
    }
  }

  [[nodiscard]] bool is_peer_closed() const noexcept {
    const auto st = query_stats();
    return st.has_value() && st.value().peer_closed;
  }

  [[nodiscard]] foundation::Expected<ChannelStats> query_stats() const noexcept;

  // Asserts or clears user readiness signal bits (`User0..User3`) on the peer endpoint.
  [[nodiscard]] foundation::Status signal_peer(system::SignalMask clear_mask,
                                               system::SignalMask set_mask) const noexcept;

 private:
  system::DescriptorHandle handle_{};
};

struct Channel::ConnectedPair {
  Channel first{};
  Channel second{};
};

using ChannelPair = Channel::ConnectedPair;

}  // namespace gbx::api::ipc
