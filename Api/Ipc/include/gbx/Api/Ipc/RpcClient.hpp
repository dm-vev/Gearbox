/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiIpc
 * File:   RpcClient.hpp
 *
 * Layer 2 inter-process messaging, RPC, pulse, and event-bus API header for rpc client.
 * Primary types: RpcCallOutcome, PendingRpcTicket, RpcClient, ScopedPendingRpcGuard.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <utility>

#include "gbx/Api/Ipc/MessageHeader.hpp"
#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/Ipc/Pulse.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/WaitSet.hpp"
#include "gbx/Api/System/WaitSignal.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/CheckedMath.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/ScatterBuffer.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::ipc {

// Outcome metadata returned by vectored / bulk RPC invocations.
struct RpcCallOutcome {
  MessageHeader reply_header{};
  std::size_t reply_bytes_received{0};
  std::size_t reply_handles_received{0};
};

// Kernel generation-tagged transaction ticket returned by Phase 1 of non-blocking `async_call`
// (`SynchronousEndpoint::begin_send`), enabling stackless coroutine suspension on `WaitSet` /
// `EventLoop` without blocking the cooperative executor thread.
struct PendingRpcTicket {
  std::uint16_t slot_index{0U};
  std::uint16_t reserved_flags{0U};
  std::uint32_t generation{0U};
  system::BorrowedHandle completion_wait_handle{};

  [[nodiscard]] constexpr bool is_valid() const noexcept { return generation != 0U; }
};

// Base client proxy over a connected synchronous `RpcEndpoint` or service connection handle.
// Supports zero-copy `Send-Receive-Reply` transactions, scatter-gather bulk calls, WaitSet-driven
// non-blocking C++20 coroutine async calls, and non-blocking one-way priority pulses.
class RpcClient {
 public:
  RpcClient() noexcept = default;

  RpcClient(system::DescriptorHandle connected_endpoint, ProtocolId target_protocol,
            SchemaVersion version = MessageHeader::kDefaultSchemaVersion) noexcept
      : endpoint_(std::move(connected_endpoint)),
        protocol_id_(target_protocol),
        schema_version_(version) {}

  RpcClient(const RpcClient&) = delete;
  RpcClient& operator=(const RpcClient&) = delete;

  RpcClient(RpcClient&& other) noexcept
      : endpoint_(std::move(other.endpoint_)),
        protocol_id_(other.protocol_id_),
        schema_version_(other.schema_version_),
        verify_reply_crc32_(other.verify_reply_crc32_),
        next_tx_counter_(other.next_tx_counter_.load(std::memory_order_relaxed)) {}

  RpcClient& operator=(RpcClient&& other) noexcept {
    if (this != &other) {
      endpoint_ = std::move(other.endpoint_);
      protocol_id_ = other.protocol_id_;
      schema_version_ = other.schema_version_;
      verify_reply_crc32_ = other.verify_reply_crc32_;
      next_tx_counter_.store(other.next_tx_counter_.load(std::memory_order_relaxed),
                             std::memory_order_relaxed);
    }
    return *this;
  }

  ~RpcClient() noexcept = default;

  [[nodiscard]] bool is_connected() const noexcept { return endpoint_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return endpoint_.borrow(); }
  [[nodiscard]] system::DescriptorHandle release_handle() noexcept { return std::move(endpoint_); }

  [[nodiscard]] ProtocolId protocol_id() const noexcept { return protocol_id_; }
  [[nodiscard]] SchemaVersion schema_version() const noexcept { return schema_version_; }

  void set_crc32_verification(bool enabled) noexcept { verify_reply_crc32_ = enabled; }
  [[nodiscard]] bool crc32_verification_enabled() const noexcept { return verify_reply_crc32_; }

  // Allocates a monotonically increasing non-zero 32-bit correlation TransactionId.
  [[nodiscard]] TransactionId allocate_transaction_id() const noexcept {
    for (;;) {
      const std::uint32_t candidate =
          next_tx_counter_.fetch_add(1U, std::memory_order_relaxed);
      if (candidate != 0U) {
        return TransactionId{candidate};
      }
    }
  }

  // Synchronous QNX-style priority-inheriting RPC call depositing the reply into `reply_reader`'s
  // bound writable receive arena (created via `InlineMessageReceiveBuffer::prepare_reader()`).
  [[nodiscard]] foundation::Status call(
      MethodOrdinal method_ordinal,
      MessageWriter& request_writer,
      MessageReader& reply_reader,
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      MessageFlags extra_flags = MessageFlags{MessageFlag::Cancellable}) const noexcept {
    if (!is_connected()) {
      return foundation::StatusCode::InvalidHandle;
    }
    if (!protocol_id_.is_valid()) {
      return foundation::StatusCode::InvalidState;
    }
    if (!request_writer.is_ok()) {
      return request_writer.status();
    }

    const std::span<std::uint8_t> reply_arena = reply_reader.writable_receive_arena();
    if (reply_arena.size() > std::numeric_limits<std::uint32_t>::max()) {
      return foundation::StatusCode::OutOfRange;
    }

    const TransactionId tx_id = allocate_transaction_id();
    MessageHeader base_req = MessageHeader::make_request(
        protocol_id_, method_ordinal, tx_id, schema_version_, extra_flags);
    base_req.reply_capacity_bytes = static_cast<std::uint32_t>(reply_arena.size());

    const auto finalized_req = request_writer.finalize_header(base_req, verify_reply_crc32_);
    if (!finalized_req.has_value()) {
      return finalized_req.error();
    }

    const foundation::ConstScatterBuffer send_seg{request_writer.written_span().data(),
                                                  request_writer.written_span().size()};
    const std::size_t send_seg_count = request_writer.written_bytes() > 0U ? 1U : 0U;

    const foundation::ScatterBuffer reply_seg{reply_arena.data(), reply_arena.size()};
    const std::size_t reply_seg_count = reply_arena.empty() ? 0U : 1U;

    const std::span<system::DescriptorHandle> reply_handle_slots =
        reply_reader.writable_handle_slots();
    const auto outcome = call_vectored_raw(
        endpoint_.borrow(), finalized_req.value(),
        std::span<const foundation::ConstScatterBuffer>{&send_seg, send_seg_count},
        request_writer.attached_handles(),
        std::span<const foundation::ScatterBuffer>{&reply_seg, reply_seg_count},
        reply_handle_slots, deadline);
    if (!outcome.has_value()) {
      return outcome.error();
    }

    request_writer.release_transferred_move_handles();
    return finalize_reader_from_outcome(tx_id, outcome.value(), reply_reader);
  }

  // Scatter-gather zero-copy bulk RPC invocation (e.g. streaming VFS blocks, audio frames, images).
  [[nodiscard]] foundation::Expected<RpcCallOutcome> call_vectored(
      MethodOrdinal method_ordinal,
      std::span<const foundation::ConstScatterBuffer> send_segments,
      std::span<const TransferredHandleDescriptor> send_handles,
      std::span<const foundation::ScatterBuffer> reply_segments,
      std::span<system::DescriptorHandle> out_reply_handles = {},
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      MessageFlags extra_flags = MessageFlags{MessageFlag::Cancellable}) const noexcept {
    const auto prepared_hdr = prepare_vectored_header(
        method_ordinal, send_segments, send_handles, reply_segments, extra_flags);
    if (!prepared_hdr.has_value()) {
      return foundation::unexpected(prepared_hdr.error());
    }
    const TransactionId tx_id = prepared_hdr.value().transaction();

    auto outcome = call_vectored_raw(endpoint_.borrow(), prepared_hdr.value(), send_segments,
                                     send_handles, reply_segments, out_reply_handles, deadline);
    if (!outcome.has_value()) {
      return outcome;
    }

    const foundation::Status verify_st =
        verify_reply_envelope(tx_id, outcome.value(), out_reply_handles);
    if (!verify_st.is_ok()) {
      return foundation::unexpected(verify_st);
    }
    return outcome;
  }

  [[nodiscard]] foundation::Expected<RpcCallOutcome> call_vectored(
      MethodOrdinal method_ordinal,
      std::span<const foundation::ConstScatterBuffer> send_segments,
      OutboundHandleBatch& send_handle_batch,
      std::span<const foundation::ScatterBuffer> reply_segments,
      std::span<system::DescriptorHandle> out_reply_handles = {},
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      MessageFlags extra_flags = MessageFlags{MessageFlag::Cancellable}) const noexcept {
    const auto prepared_hdr = prepare_vectored_header(
        method_ordinal, send_segments, send_handle_batch.descriptors(), reply_segments,
        extra_flags);
    if (!prepared_hdr.has_value()) {
      return foundation::unexpected(prepared_hdr.error());
    }
    const TransactionId tx_id = prepared_hdr.value().transaction();

    auto outcome = call_vectored_raw(endpoint_.borrow(), prepared_hdr.value(), send_segments,
                                     send_handle_batch.descriptors(), reply_segments,
                                     out_reply_handles, deadline);
    if (!outcome.has_value()) {
      return outcome;
    }
    send_handle_batch.release_transferred_move_handles();

    const foundation::Status verify_st =
        verify_reply_envelope(tx_id, outcome.value(), out_reply_handles);
    if (!verify_st.is_ok()) {
      return foundation::unexpected(verify_st);
    }
    return outcome;
  }

  // Non-blocking WaitSet-driven C++20 coroutine RPC call:
  //   1. Submits the request non-blockingly via `begin_async_call_raw` (`SynchronousEndpoint::begin_send`),
  //      suspending on `WaitSignal::Writable` via `system::async_wait_handle_once` if the endpoint
  //      send queue is momentarily full.
  //   2. Suspends the stackless coroutine on `system::async_wait_handle_once` while the remote
  //      server processes the transaction — never stalling the single-threaded `EventLoop`!
  //   3. Automatically cancels the kernel `PendingSendSlot` / `ReplySlot` via RAII
  //      `ScopedPendingRpcGuard` (`cancel_async_call_raw` -> `SystemPulseCode::ClientUnblock`) if
  //      `deadline` expires or the awaiting `Task` is destroyed before completion.
  [[nodiscard]] coroutines::Task<foundation::Status> async_call(
      MethodOrdinal method_ordinal,
      MessageWriter& request_writer,
      MessageReader& reply_reader,
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      coroutines::IAsyncExecutor* executor = nullptr,
      MessageFlags extra_flags = MessageFlags{MessageFlag::Cancellable}) const noexcept {
    if (!is_connected()) {
      co_return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    if (!protocol_id_.is_valid()) {
      co_return foundation::Status{foundation::StatusCode::InvalidState};
    }
    if (!request_writer.is_ok()) {
      co_return request_writer.status();
    }

    const std::span<std::uint8_t> reply_arena = reply_reader.writable_receive_arena();
    if (reply_arena.size() > std::numeric_limits<std::uint32_t>::max()) {
      co_return foundation::Status{foundation::StatusCode::OutOfRange};
    }

    const TransactionId tx_id = allocate_transaction_id();
    MessageHeader base_req = MessageHeader::make_request(
        protocol_id_, method_ordinal, tx_id, schema_version_, extra_flags);
    base_req.reply_capacity_bytes = static_cast<std::uint32_t>(reply_arena.size());

    const auto finalized_req = request_writer.finalize_header(base_req, verify_reply_crc32_);
    if (!finalized_req.has_value()) {
      co_return finalized_req.error();
    }

    const foundation::ConstScatterBuffer send_seg{request_writer.written_span().data(),
                                                  request_writer.written_span().size()};
    const std::size_t send_seg_count = request_writer.written_bytes() > 0U ? 1U : 0U;
    const foundation::ScatterBuffer reply_seg{reply_arena.data(), reply_arena.size()};
    const std::size_t reply_seg_count = reply_arena.empty() ? 0U : 1U;

    PendingRpcTicket ticket{};
    for (;;) {
      const auto begin_res = begin_async_call_raw(
          endpoint_.borrow(), finalized_req.value(),
          std::span<const foundation::ConstScatterBuffer>{&send_seg, send_seg_count},
          request_writer.attached_handles(),
          std::span<const foundation::ScatterBuffer>{&reply_seg, reply_seg_count});
      if (begin_res.has_value()) {
        ticket = begin_res.value();
        request_writer.release_transferred_move_handles();
        break;
      }
      if (begin_res.error().code() != foundation::StatusCode::QueueFull &&
          begin_res.error().code() != foundation::StatusCode::WouldBlock) {
        co_return begin_res.error();
      }

      const system::SignalMask writable_mask =
          system::WaitSignal::Writable | system::WaitSignal::PeerClosed | system::WaitSignal::Error;
      const auto ready = co_await system::async_wait_handle_once(
          endpoint_.borrow(), writable_mask, deadline, executor);
      if (!ready.has_value()) {
        co_return ready.error();
      }
      if (ready.value().is_peer_closed()) {
        co_return foundation::Status{foundation::StatusCode::PeerClosed};
      }
    }

    ScopedPendingRpcGuard pending_guard{endpoint_.borrow(), ticket};
    const std::span<system::DescriptorHandle> reply_handle_slots =
        reply_reader.writable_handle_slots();
    const system::BorrowedHandle wait_target =
        ticket.completion_wait_handle.is_valid() ? ticket.completion_wait_handle
                                                 : endpoint_.borrow();
    const system::SignalMask completion_mask =
        system::SignalMask::channel_readable_or_closed() | system::WaitSignal::User0;

    for (;;) {
      const auto outcome =
          try_collect_async_reply_raw(endpoint_.borrow(), ticket, reply_handle_slots);
      if (outcome.has_value()) {
        pending_guard.disarm();
        co_return finalize_reader_from_outcome(tx_id, outcome.value(), reply_reader);
      }
      if (outcome.error().code() != foundation::StatusCode::WouldBlock &&
          outcome.error().code() != foundation::StatusCode::QueueEmpty) {
        pending_guard.disarm();
        co_return outcome.error();
      }

      const auto ready =
          co_await system::async_wait_handle_once(wait_target, completion_mask, deadline, executor);
      if (!ready.has_value()) {
        pending_guard.mark_timed_out(ready.error().code() == foundation::StatusCode::TimedOut);
        co_return ready.error();
      }
      if (ready.value().is_peer_closed() && !ready.value().is_readable() &&
          !ready.value().observed_signals.has(system::WaitSignal::User0)) {
        const auto final_drain =
            try_collect_async_reply_raw(endpoint_.borrow(), ticket, reply_handle_slots);
        if (final_drain.has_value()) {
          pending_guard.disarm();
          co_return finalize_reader_from_outcome(tx_id, final_drain.value(), reply_reader);
        }
        co_return foundation::Status{foundation::StatusCode::PeerClosed};
      }
    }
  }

  // Non-blocking WaitSet-driven scatter-gather coroutine RPC invocation.
  [[nodiscard]] coroutines::Task<foundation::Expected<RpcCallOutcome>> async_call_vectored(
      MethodOrdinal method_ordinal,
      std::span<const foundation::ConstScatterBuffer> send_segments,
      std::span<const TransferredHandleDescriptor> send_handles,
      std::span<const foundation::ScatterBuffer> reply_segments,
      std::span<system::DescriptorHandle> out_reply_handles = {},
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      coroutines::IAsyncExecutor* executor = nullptr,
      MessageFlags extra_flags = MessageFlags{MessageFlag::Cancellable}) const noexcept {
    const auto prepared_hdr = prepare_vectored_header(
        method_ordinal, send_segments, send_handles, reply_segments, extra_flags);
    if (!prepared_hdr.has_value()) {
      co_return foundation::unexpected(prepared_hdr.error());
    }
    const TransactionId tx_id = prepared_hdr.value().transaction();

    PendingRpcTicket ticket{};
    for (;;) {
      const auto begin_res = begin_async_call_raw(
          endpoint_.borrow(), prepared_hdr.value(), send_segments, send_handles, reply_segments);
      if (begin_res.has_value()) {
        ticket = begin_res.value();
        break;
      }
      if (begin_res.error().code() != foundation::StatusCode::QueueFull &&
          begin_res.error().code() != foundation::StatusCode::WouldBlock) {
        co_return foundation::unexpected(begin_res.error());
      }

      const system::SignalMask writable_mask =
          system::WaitSignal::Writable | system::WaitSignal::PeerClosed | system::WaitSignal::Error;
      const auto ready = co_await system::async_wait_handle_once(
          endpoint_.borrow(), writable_mask, deadline, executor);
      if (!ready.has_value()) {
        co_return foundation::unexpected(ready.error());
      }
      if (ready.value().is_peer_closed()) {
        co_return foundation::unexpected(foundation::Status{foundation::StatusCode::PeerClosed});
      }
    }

    ScopedPendingRpcGuard pending_guard{endpoint_.borrow(), ticket};
    const system::BorrowedHandle wait_target =
        ticket.completion_wait_handle.is_valid() ? ticket.completion_wait_handle
                                                 : endpoint_.borrow();
    const system::SignalMask completion_mask =
        system::SignalMask::channel_readable_or_closed() | system::WaitSignal::User0;

    for (;;) {
      auto outcome = try_collect_async_reply_raw(endpoint_.borrow(), ticket, out_reply_handles);
      if (outcome.has_value()) {
        pending_guard.disarm();
        const foundation::Status verify_st =
            verify_reply_envelope(tx_id, outcome.value(), out_reply_handles);
        if (!verify_st.is_ok()) {
          co_return foundation::unexpected(verify_st);
        }
        co_return outcome;
      }
      if (outcome.error().code() != foundation::StatusCode::WouldBlock &&
          outcome.error().code() != foundation::StatusCode::QueueEmpty) {
        pending_guard.disarm();
        co_return foundation::unexpected(outcome.error());
      }

      const auto ready =
          co_await system::async_wait_handle_once(wait_target, completion_mask, deadline, executor);
      if (!ready.has_value()) {
        pending_guard.mark_timed_out(ready.error().code() == foundation::StatusCode::TimedOut);
        co_return foundation::unexpected(ready.error());
      }
      if (ready.value().is_peer_closed() && !ready.value().is_readable() &&
          !ready.value().observed_signals.has(system::WaitSignal::User0)) {
        auto final_drain =
            try_collect_async_reply_raw(endpoint_.borrow(), ticket, out_reply_handles);
        if (final_drain.has_value()) {
          pending_guard.disarm();
          const foundation::Status verify_st =
              verify_reply_envelope(tx_id, final_drain.value(), out_reply_handles);
          if (!verify_st.is_ok()) {
            co_return foundation::unexpected(verify_st);
          }
          co_return final_drain;
        }
        co_return foundation::unexpected(foundation::Status{foundation::StatusCode::PeerClosed});
      }
    }
  }

  // Non-blocking one-way priority out-of-band pulse delivery to the connected server endpoint.
  [[nodiscard]] foundation::Status send_pulse(const Pulse& pulse) const noexcept;

  [[nodiscard]] foundation::Status send_user_pulse(
      std::uint16_t user_code, std::uint64_t value64 = 0ULL,
      std::uint8_t pulse_priority = Pulse::kInheritCallerPriority,
      PulseFlags pulse_flags = {}) const noexcept {
    const auto built = Pulse::make_user(user_code, value64, pulse_priority, pulse_flags);
    if (!built.has_value()) {
      return built.error();
    }
    return send_pulse(built.value());
  }

 private:
  // RAII cancellation guard detaching client reply buffers in World0 whenever a suspended
  // `async_call` times out or its owning coroutine `Task` is destroyed early.
  class ScopedPendingRpcGuard {
   public:
    ScopedPendingRpcGuard(system::BorrowedHandle endpoint_handle,
                          PendingRpcTicket active_ticket) noexcept
        : endpoint_(endpoint_handle), ticket_(active_ticket), armed_(active_ticket.is_valid()) {}

    ScopedPendingRpcGuard(const ScopedPendingRpcGuard&) = delete;
    ScopedPendingRpcGuard& operator=(const ScopedPendingRpcGuard&) = delete;

    ~ScopedPendingRpcGuard() noexcept {
      if (armed_ && endpoint_.is_valid() && ticket_.is_valid()) {
        (void)RpcClient::cancel_async_call_raw(endpoint_, ticket_, timed_out_);
      }
    }

    void mark_timed_out(bool expired) noexcept { timed_out_ = expired; }
    void disarm() noexcept { armed_ = false; }

   private:
    system::BorrowedHandle endpoint_{};
    PendingRpcTicket ticket_{};
    bool timed_out_{false};
    bool armed_{false};
  };

  static void close_received_handles(
      std::span<system::DescriptorHandle> handle_slots, std::size_t count) noexcept {
    const std::size_t bound = (count <= handle_slots.size()) ? count : handle_slots.size();
    for (std::size_t idx = 0U; idx < bound; ++idx) {
      (void)handle_slots[idx].reset();
    }
  }

  [[nodiscard]] foundation::Expected<MessageHeader> prepare_vectored_header(
      MethodOrdinal method_ordinal,
      std::span<const foundation::ConstScatterBuffer> send_segments,
      std::span<const TransferredHandleDescriptor> send_handles,
      std::span<const foundation::ScatterBuffer> reply_segments,
      MessageFlags extra_flags) const noexcept {
    if (!is_connected()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    if (!protocol_id_.is_valid()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    if (send_segments.size() > kMaxScatterBuffers || reply_segments.size() > kMaxScatterBuffers) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }
    if (send_handles.size() > kMaxTransferredHandles) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::TooManyHandles});
    }

    std::size_t total_send_bytes = 0U;
    for (const auto& seg : send_segments) {
      if (seg.length > 0U && seg.data == nullptr) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
      }
      const auto sum = foundation::checked_add<std::size_t>(total_send_bytes, seg.length);
      if (!sum.has_value() || sum.value() > std::numeric_limits<std::uint32_t>::max()) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MessageTooLarge});
      }
      total_send_bytes = sum.value();
    }

    std::size_t total_reply_cap = 0U;
    for (const auto& seg : reply_segments) {
      if (seg.length > 0U && seg.data == nullptr) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
      }
      const auto sum = foundation::checked_add<std::size_t>(total_reply_cap, seg.length);
      if (!sum.has_value() || sum.value() > std::numeric_limits<std::uint32_t>::max()) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MessageTooLarge});
      }
      total_reply_cap = sum.value();
    }

    MessageFlags req_flags = extra_flags;
    if (!send_handles.empty()) {
      req_flags.set(MessageFlag::HasHandles);
    } else {
      req_flags.clear(MessageFlag::HasHandles);
    }
    const TransactionId tx_id = allocate_transaction_id();
    MessageHeader req_hdr = MessageHeader::make_request(
        protocol_id_, method_ordinal, tx_id, schema_version_, req_flags);
    req_hdr.payload_bytes = static_cast<std::uint32_t>(total_send_bytes);
    req_hdr.reply_capacity_bytes = static_cast<std::uint32_t>(total_reply_cap);
    req_hdr.handle_count = static_cast<std::uint16_t>(send_handles.size());
    return req_hdr;
  }

  [[nodiscard]] foundation::Status verify_reply_envelope(
      TransactionId expected_tx_id, const RpcCallOutcome& outcome,
      std::span<system::DescriptorHandle> received_handles) const noexcept {
    const MessageHeader& rep_hdr = outcome.reply_header;
    if (rep_hdr.struct_size != MessageHeader::kWireSizeBytes ||
        rep_hdr.transaction_id != expected_tx_id.raw() ||
        rep_hdr.interface_ordinal != protocol_id_.raw() || !rep_hdr.is_reply()) {
      close_received_handles(received_handles, outcome.reply_handles_received);
      return foundation::StatusCode::ProtocolError;
    }
    if (!rep_hdr.status().is_ok()) {
      close_received_handles(received_handles, outcome.reply_handles_received);
      return rep_hdr.status();
    }
    if (verify_reply_crc32_ && !rep_hdr.flag_set().has(MessageFlag::HasPayloadCrc32)) {
      close_received_handles(received_handles, outcome.reply_handles_received);
      return foundation::StatusCode::IntegrityCheckFailed;
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status finalize_reader_from_outcome(
      TransactionId expected_tx_id, const RpcCallOutcome& outcome,
      MessageReader& reply_reader) const noexcept {
    const std::span<system::DescriptorHandle> handle_slots = reply_reader.writable_handle_slots();
    const foundation::Status env_st = verify_reply_envelope(expected_tx_id, outcome, handle_slots);
    if (!env_st.is_ok()) {
      return env_st;
    }
    const foundation::Status commit_st = reply_reader.commit_received_into_arena(
        outcome.reply_bytes_received, outcome.reply_handles_received);
    if (!commit_st.is_ok()) {
      close_received_handles(handle_slots, outcome.reply_handles_received);
      return commit_st;
    }
    if (verify_reply_crc32_ || outcome.reply_header.flag_set().has(MessageFlag::HasPayloadCrc32)) {
      const foundation::Status crc_st =
          reply_reader.verify_payload_integrity(outcome.reply_header, verify_reply_crc32_);
      if (!crc_st.is_ok()) {
        close_received_handles(handle_slots, outcome.reply_handles_received);
        return crc_st;
      }
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] static foundation::Expected<RpcCallOutcome> call_vectored_raw(
      system::BorrowedHandle endpoint_handle,
      const MessageHeader& request_header,
      std::span<const foundation::ConstScatterBuffer> send_segments,
      std::span<const TransferredHandleDescriptor> send_handles,
      std::span<const foundation::ScatterBuffer> reply_segments,
      std::span<system::DescriptorHandle> out_reply_handles,
      foundation::Deadline deadline) noexcept;

  [[nodiscard]] static foundation::Expected<PendingRpcTicket> begin_async_call_raw(
      system::BorrowedHandle endpoint_handle,
      const MessageHeader& request_header,
      std::span<const foundation::ConstScatterBuffer> send_segments,
      std::span<const TransferredHandleDescriptor> send_handles,
      std::span<const foundation::ScatterBuffer> reply_segments) noexcept;

  [[nodiscard]] static foundation::Expected<RpcCallOutcome> try_collect_async_reply_raw(
      system::BorrowedHandle endpoint_handle,
      PendingRpcTicket ticket,
      std::span<system::DescriptorHandle> out_reply_handles) noexcept;

  [[nodiscard]] static foundation::Status cancel_async_call_raw(
      system::BorrowedHandle endpoint_handle,
      PendingRpcTicket ticket,
      bool timed_out) noexcept;

  system::DescriptorHandle endpoint_{};
  ProtocolId protocol_id_{};
  SchemaVersion schema_version_{MessageHeader::kDefaultSchemaVersion};
  bool verify_reply_crc32_{false};
  mutable std::atomic<std::uint32_t> next_tx_counter_{1U};
};

}  // namespace gbx::api::ipc
