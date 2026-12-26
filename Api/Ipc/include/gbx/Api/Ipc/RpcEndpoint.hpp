/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiIpc
 * File:   RpcEndpoint.hpp
 *
 * Layer 2 inter-process messaging, RPC, pulse, and event-bus API header for rpc endpoint.
 * Primary types: ClientUnblockReason, ReplyTokenId, ReplyToken, RpcEndpointFlag.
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

#include "gbx/Api/Ipc/CallerCredentials.hpp"
#include "gbx/Api/Ipc/MessageHeader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/Ipc/Pulse.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/WaitSet.hpp"
#include "gbx/Api/System/WaitSignal.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/Hash.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/ScatterBuffer.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Foundation/Variant.hpp"

namespace gbx::api::ipc {

enum class ClientUnblockReason : std::uint8_t {
  None = 0,
  DeadlineExpired = 1,
  ThreadCanceled = 2,
  ProcessTerminated = 3,
  EndpointClosed = 4,
};

// 64-bit generation-tagged reply capability identifier:
//   bits [15:0]  : ReplySlot index
//   bits [47:16] : 32-bit monotonic generation counter (catches double-reply or stale tokens)
//   bits [63:48] : 16-bit endpoint instance tag
class ReplyTokenId {
 public:
  constexpr ReplyTokenId() noexcept = default;
  constexpr explicit ReplyTokenId(std::uint64_t raw_value) noexcept : raw_(raw_value) {}

  [[nodiscard]] static constexpr ReplyTokenId compose(
      std::uint16_t endpoint_tag, std::uint32_t generation, std::uint16_t slot_index) noexcept {
    return ReplyTokenId{(static_cast<std::uint64_t>(endpoint_tag) << 48U) |
                        (static_cast<std::uint64_t>(generation) << 16U) |
                        static_cast<std::uint64_t>(slot_index)};
  }

  [[nodiscard]] constexpr bool is_valid() const noexcept { return raw_ != 0ULL; }
  [[nodiscard]] constexpr explicit operator bool() const noexcept { return is_valid(); }
  [[nodiscard]] constexpr std::uint64_t raw() const noexcept { return raw_; }

  [[nodiscard]] constexpr std::uint16_t slot_index() const noexcept {
    return static_cast<std::uint16_t>(raw_ & 0xFFFFULL);
  }

  [[nodiscard]] constexpr std::uint32_t generation() const noexcept {
    return static_cast<std::uint32_t>((raw_ >> 16U) & 0xFFFF'FFFFULL);
  }

  [[nodiscard]] constexpr std::uint16_t endpoint_tag() const noexcept {
    return static_cast<std::uint16_t>((raw_ >> 48U) & 0xFFFFULL);
  }

  [[nodiscard]] constexpr auto operator<=>(const ReplyTokenId&) const noexcept = default;

 private:
  std::uint64_t raw_{0ULL};
};

// Move-only RAII single-use reply capability issued to an `RpcEndpoint` server thread.
// If destroyed while still pending, automatically issues an error reply (`StatusCode::Canceled`)
// so a client blocked in `BlockedMessagingReply` can never deadlock on an early handler bailout.
class ReplyToken {
 public:
  ReplyToken() noexcept = default;

  ReplyToken(ReplyTokenId token_id, system::BorrowedHandle endpoint_handle) noexcept
      : id_(token_id), endpoint_handle_(endpoint_handle) {}

  ReplyToken(const ReplyToken&) = delete;
  ReplyToken& operator=(const ReplyToken&) = delete;

  ReplyToken(ReplyToken&& other) noexcept
      : id_(std::exchange(other.id_, ReplyTokenId{})),
        endpoint_handle_(std::exchange(other.endpoint_handle_, system::BorrowedHandle::invalid())) {
  }

  ReplyToken& operator=(ReplyToken&& other) noexcept {
    if (this != &other) {
      abort_if_unreplied();
      id_ = std::exchange(other.id_, ReplyTokenId{});
      endpoint_handle_ = std::exchange(other.endpoint_handle_, system::BorrowedHandle::invalid());
    }
    return *this;
  }

  ~ReplyToken() noexcept { abort_if_unreplied(); }

  [[nodiscard]] bool is_pending() const noexcept {
    return id_.is_valid() && endpoint_handle_.is_valid();
  }
  [[nodiscard]] explicit operator bool() const noexcept { return is_pending(); }

  [[nodiscard]] ReplyTokenId id() const noexcept { return id_; }
  [[nodiscard]] system::BorrowedHandle endpoint_handle() const noexcept { return endpoint_handle_; }

  // Consumes the token when `RpcEndpoint::reply` or `reply_error` takes responsibility for sending.
  [[nodiscard]] ReplyTokenId consume() noexcept {
    endpoint_handle_ = system::BorrowedHandle::invalid();
    return std::exchange(id_, ReplyTokenId{});
  }

 private:
  void abort_if_unreplied() noexcept;

  ReplyTokenId id_{};
  system::BorrowedHandle endpoint_handle_{};
};

enum class RpcEndpointFlag : std::uint32_t {
  None = 0U,
  DeliverClientUnblockPulses = (1U << 0),
  PriorityInheritance = (1U << 1),
  IsolateSecurityDomain = (1U << 2),
};

using RpcEndpointFlags = foundation::Flags<RpcEndpointFlag>;

[[nodiscard]] constexpr RpcEndpointFlags operator|(RpcEndpointFlag lhs,
                                                   RpcEndpointFlag rhs) noexcept {
  return RpcEndpointFlags{lhs} | RpcEndpointFlag{rhs};
}

// Fluent builder configuring a QNX-style synchronous `Send-Receive-Reply` `RpcEndpoint`.
class RpcEndpointOptions {
 public:
  static constexpr std::uint32_t kDefaultMaxConcurrentReplies = 16U;
  static constexpr std::uint32_t kDefaultPulseQueueCapacity = 64U;

  constexpr RpcEndpointOptions() noexcept
      : endpoint_flags_(RpcEndpointFlag::DeliverClientUnblockPulses |
                        RpcEndpointFlag::PriorityInheritance) {}

  constexpr RpcEndpointOptions& enable_priority_inheritance(bool enabled = true) noexcept {
    if (enabled) {
      endpoint_flags_.set(RpcEndpointFlag::PriorityInheritance);
    } else {
      endpoint_flags_.clear(RpcEndpointFlag::PriorityInheritance);
    }
    return *this;
  }

  constexpr RpcEndpointOptions& enable_client_unblock_pulses(bool enabled = true) noexcept {
    if (enabled) {
      endpoint_flags_.set(RpcEndpointFlag::DeliverClientUnblockPulses);
    } else {
      endpoint_flags_.clear(RpcEndpointFlag::DeliverClientUnblockPulses);
    }
    return *this;
  }

  constexpr RpcEndpointOptions& enforce_security_domain_isolation(bool enabled = true) noexcept {
    if (enabled) {
      endpoint_flags_.set(RpcEndpointFlag::IsolateSecurityDomain);
    } else {
      endpoint_flags_.clear(RpcEndpointFlag::IsolateSecurityDomain);
    }
    return *this;
  }

  constexpr RpcEndpointOptions& set_max_concurrent_replies(std::uint32_t max_replies) noexcept {
    max_concurrent_replies_ = max_replies;
    return *this;
  }

  constexpr RpcEndpointOptions& set_pulse_queue_capacity(std::uint32_t capacity) noexcept {
    pulse_queue_capacity_ = capacity;
    return *this;
  }

  [[nodiscard]] constexpr RpcEndpointFlags endpoint_flags() const noexcept {
    return endpoint_flags_;
  }
  [[nodiscard]] constexpr std::uint32_t max_concurrent_replies() const noexcept {
    return max_concurrent_replies_;
  }
  [[nodiscard]] constexpr std::uint32_t pulse_queue_capacity() const noexcept {
    return pulse_queue_capacity_;
  }

 private:
  RpcEndpointFlags endpoint_flags_{};
  std::uint32_t max_concurrent_replies_{kDefaultMaxConcurrentReplies};
  std::uint32_t pulse_queue_capacity_{kDefaultPulseQueueCapacity};
};

struct ClientUnblockStatus {
  ReplyTokenId reply_token_id{};
  ClientUnblockReason reason{ClientUnblockReason::None};
  bool is_unblocked{false};
  system::ProcessId client_process_id{};
  system::ThreadId client_thread_id{};
};

// Synchronous RPC client request envelope delivered by `RpcEndpoint::receive_request`.
struct IncomingRpcRequest {
  MessageHeader header{};
  CallerCredentials caller{};
  ReplyToken reply_token{};
  std::uint32_t total_request_bytes{0};
  std::uint32_t inline_copied_bytes{0};
  std::uint32_t max_reply_bytes{0};
  std::uint16_t transferred_handle_count{0};
  bool has_unread_stream_bytes{false};
  bool client_unblock_pulse_armed{false};
  bool priority_boost_applied{false};
};

// Tagged union returned by `RpcEndpoint::receive_request`: either a synchronous RPC request
// holding a live `ReplyToken` or an out-of-band 16-byte `Pulse` (including `ClientUnblock`).
class ReceivedRpcEvent {
 public:
  using StorageVariant = foundation::Variant<IncomingRpcRequest, Pulse>;

  explicit ReceivedRpcEvent(IncomingRpcRequest&& request) noexcept
      : data_(foundation::kInPlaceType<IncomingRpcRequest>, std::move(request)) {}

  explicit ReceivedRpcEvent(const Pulse& incoming_pulse) noexcept
      : data_(foundation::kInPlaceType<Pulse>, incoming_pulse) {}

  ReceivedRpcEvent(const ReceivedRpcEvent&) = delete;
  ReceivedRpcEvent& operator=(const ReceivedRpcEvent&) = delete;
  ReceivedRpcEvent(ReceivedRpcEvent&&) noexcept = default;
  ReceivedRpcEvent& operator=(ReceivedRpcEvent&&) noexcept = default;
  ~ReceivedRpcEvent() noexcept = default;

  [[nodiscard]] bool is_request() const noexcept {
    return data_.holds_alternative<IncomingRpcRequest>();
  }

  [[nodiscard]] bool is_pulse() const noexcept {
    return data_.holds_alternative<Pulse>();
  }

  [[nodiscard]] IncomingRpcRequest* request_if() noexcept {
    return data_.get_if<IncomingRpcRequest>();
  }

  [[nodiscard]] const IncomingRpcRequest* request_if() const noexcept {
    return data_.get_if<IncomingRpcRequest>();
  }

  [[nodiscard]] const Pulse* pulse_if() const noexcept {
    return data_.get_if<Pulse>();
  }

  // Returns the canceled `ReplyTokenId` if this event is a kernel `SystemPulseCode::ClientUnblock`.
  [[nodiscard]] foundation::Optional<ReplyTokenId> as_client_unblock_token() const noexcept {
    const Pulse* p = pulse_if();
    if (p == nullptr) {
      return foundation::kNullOpt;
    }
    const auto sys = p->system_code();
    if (sys.has_value() && sys.value() == SystemPulseCode::ClientUnblock) {
      return ReplyTokenId{p->value64};
    }
    return foundation::kNullOpt;
  }

 private:
  StorageVariant data_;
};

// QNX-style zero-copy synchronous priority-inheriting `Send-Receive-Reply` server endpoint.
class RpcEndpoint {
 public:
  RpcEndpoint() noexcept = default;
  explicit RpcEndpoint(system::DescriptorHandle owned_handle) noexcept
      : handle_(std::move(owned_handle)) {}

  RpcEndpoint(const RpcEndpoint&) = delete;
  RpcEndpoint& operator=(const RpcEndpoint&) = delete;
  RpcEndpoint(RpcEndpoint&&) noexcept = default;
  RpcEndpoint& operator=(RpcEndpoint&&) noexcept = default;
  ~RpcEndpoint() noexcept = default;

  [[nodiscard]] static foundation::Expected<RpcEndpoint> create(
      const RpcEndpointOptions& options = {}) noexcept;

  [[nodiscard]] static RpcEndpoint adopt(system::DescriptorHandle endpoint_handle) noexcept {
    return RpcEndpoint{std::move(endpoint_handle)};
  }

  [[nodiscard]] bool is_valid() const noexcept { return handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_valid(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return handle_.borrow(); }
  [[nodiscard]] system::DescriptorHandle release_handle() noexcept { return std::move(handle_); }

  // Mints an attenuated client connection handle (`Write | Signal | Wait | Transfer | Duplicate`)
  // unable to invoke server-side `receive_request` on this endpoint.
  [[nodiscard]] foundation::Expected<system::DescriptorHandle> mint_client_handle(
      bool allow_duplicate = true) const noexcept {
    system::HandleRights client_rights =
        system::HandleRight::Write | system::HandleRight::Signal | system::HandleRight::Wait |
        system::HandleRight::Transfer;
    if (allow_duplicate) {
      client_rights |= system::HandleRight::Duplicate;
    }
    return handle_.duplicate(client_rights);
  }

  // Dequeues the next priority-sorted `Pulse` or synchronous `IncomingRpcRequest`.
  // Copies up to `inline_request_buffer.size()` initial request bytes directly on transition;
  // larger streaming payloads are read on-demand via `read_request_chunk` without staging copies.
  [[nodiscard]] foundation::Expected<ReceivedRpcEvent> receive_request(
      std::span<std::uint8_t> inline_request_buffer,
      std::span<system::DescriptorHandle> out_handles = {},
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // C++20 coroutine wrapper awaiting `WaitSignal::Readable` on an `IAsyncExecutor` / `EventLoop`
  // before issuing a non-blocking `receive_request(..., Deadline::immediate())`.
  [[nodiscard]] coroutines::Task<foundation::Expected<ReceivedRpcEvent>> async_receive_request(
      std::span<std::uint8_t> inline_request_buffer,
      std::span<system::DescriptorHandle> out_handles = {},
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      coroutines::IAsyncExecutor* executor = nullptr) const noexcept {
    if (!is_valid()) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }

    for (;;) {
      auto immediate =
          receive_request(inline_request_buffer, out_handles, foundation::Deadline::immediate());
      if (immediate.has_value()) {
        co_return std::move(immediate.value());
      }
      if (immediate.error().code() != foundation::StatusCode::TimedOut &&
          immediate.error().code() != foundation::StatusCode::QueueEmpty &&
          immediate.error().code() != foundation::StatusCode::WouldBlock) {
        co_return foundation::unexpected(immediate.error());
      }

      const auto ready = co_await system::async_wait_handle_once(
          handle_.borrow(), system::SignalMask::channel_readable_or_closed(), deadline, executor);
      if (!ready.has_value()) {
        co_return foundation::unexpected(ready.error());
      }
    }
  }

  // Zero-copy arbitrary-offset streaming read from the blocked client's send scatter buffers.
  [[nodiscard]] foundation::Expected<std::size_t> read_request_chunk(
      const ReplyToken& token, std::size_t source_offset_bytes,
      std::span<std::uint8_t> destination) const noexcept {
    return read_request_chunk(token.id(), source_offset_bytes, destination);
  }

  [[nodiscard]] foundation::Expected<std::size_t> read_request_chunk(
      ReplyTokenId token_id, std::size_t source_offset_bytes,
      std::span<std::uint8_t> destination) const noexcept {
    const foundation::ScatterBuffer seg{destination.data(), destination.size()};
    return read_request_vectored(token_id, source_offset_bytes,
                                 std::span<const foundation::ScatterBuffer>{&seg, 1U});
  }

  [[nodiscard]] foundation::Expected<std::size_t> read_request_vectored(
      ReplyTokenId token_id, std::size_t source_offset_bytes,
      std::span<const foundation::ScatterBuffer> destination_segments) const noexcept;

  // Zero-copy arbitrary-offset streaming write directly into the blocked client's reply buffers
  // prior to completing the transaction with `reply()`.
  [[nodiscard]] foundation::Expected<std::size_t> write_reply_chunk(
      const ReplyToken& token, std::size_t destination_offset_bytes,
      std::span<const std::uint8_t> source) const noexcept {
    return write_reply_chunk(token.id(), destination_offset_bytes, source);
  }

  [[nodiscard]] foundation::Expected<std::size_t> write_reply_chunk(
      ReplyTokenId token_id, std::size_t destination_offset_bytes,
      std::span<const std::uint8_t> source) const noexcept {
    const foundation::ConstScatterBuffer seg{source.data(), source.size()};
    return write_reply_vectored(token_id, destination_offset_bytes,
                                std::span<const foundation::ConstScatterBuffer>{&seg, 1U});
  }

  [[nodiscard]] foundation::Expected<std::size_t> write_reply_vectored(
      ReplyTokenId token_id, std::size_t destination_offset_bytes,
      std::span<const foundation::ConstScatterBuffer> source_segments) const noexcept;

  // Completes the synchronous transaction, transferring `reply_payload` + `reply_handles`,
  // restoring any inherited priority boost, and unblocking the waiting client thread.
  [[nodiscard]] foundation::Status reply(
      ReplyToken&& token, const MessageHeader& reply_header,
      std::span<const std::uint8_t> reply_payload = {},
      std::span<const TransferredHandleDescriptor> reply_handles = {}) const noexcept {
    const foundation::ConstScatterBuffer seg{reply_payload.data(), reply_payload.size()};
    const std::size_t seg_count = reply_payload.empty() ? 0U : 1U;
    return reply_raw(handle_.borrow(), token.consume(), reply_header,
                     std::span<const foundation::ConstScatterBuffer>{&seg, seg_count},
                     reply_handles);
  }

  [[nodiscard]] foundation::Status reply(
      ReplyToken&& token, const MessageHeader& reply_header,
      std::span<const std::uint8_t> reply_payload,
      OutboundHandleBatch& reply_handle_batch) const noexcept {
    const foundation::Status st =
        reply(std::move(token), reply_header, reply_payload, reply_handle_batch.descriptors());
    if (st.is_ok()) {
      reply_handle_batch.release_transferred_move_handles();
    }
    return st;
  }

  [[nodiscard]] foundation::Status reply_writer(
      ReplyToken&& token, const MessageHeader& request_header, MessageWriter& writer,
      foundation::Status operation_status = foundation::Status::ok(),
      bool compute_crc32 = false) const noexcept {
    const bool emit_crc =
        compute_crc32 || request_header.flag_set().has(MessageFlag::HasPayloadCrc32);
    const MessageHeader base_reply = MessageHeader::make_reply(
        request_header, static_cast<std::uint32_t>(writer.written_bytes()), operation_status);
    const auto finalized = writer.finalize_header(base_reply, emit_crc);
    if (!finalized.has_value()) {
      return reply_error(std::move(token), request_header, finalized.error(), emit_crc);
    }
    const foundation::Status st = reply(std::move(token), finalized.value(), writer.written_span(),
                                        writer.attached_handles());
    if (st.is_ok()) {
      writer.release_transferred_move_handles();
    }
    return st;
  }

  [[nodiscard]] foundation::Status reply_writer(
      ReplyToken&& token, const MessageHeader& request_header, const MessageWriter& writer,
      foundation::Status operation_status = foundation::Status::ok(),
      bool compute_crc32 = false) const noexcept {
    const bool emit_crc =
        compute_crc32 || request_header.flag_set().has(MessageFlag::HasPayloadCrc32);
    if (writer.has_owned_move_handles()) {
      return reply_error(std::move(token), request_header,
                         foundation::Status{foundation::StatusCode::InvalidState}, emit_crc);
    }
    const MessageHeader base_reply = MessageHeader::make_reply(
        request_header, static_cast<std::uint32_t>(writer.written_bytes()), operation_status);
    const auto finalized = writer.finalize_header(base_reply, emit_crc);
    if (!finalized.has_value()) {
      return reply_error(std::move(token), request_header, finalized.error(), emit_crc);
    }
    return reply(std::move(token), finalized.value(), writer.written_span(),
                 writer.attached_handles());
  }

  [[nodiscard]] foundation::Status reply_error(
      ReplyToken&& token, const MessageHeader& request_header,
      foundation::Status error_status,
      bool compute_crc32 = false) const noexcept {
    const foundation::Status effective_err =
        error_status.is_ok() ? foundation::Status{foundation::StatusCode::InternalError}
                             : error_status;
    const bool emit_crc =
        compute_crc32 || request_header.flag_set().has(MessageFlag::HasPayloadCrc32);
    const MessageFlags extra =
        emit_crc ? MessageFlags{MessageFlag::HasPayloadCrc32} : MessageFlags{};
    MessageHeader err_hdr = MessageHeader::make_reply(request_header, 0U, effective_err, extra);
    if (emit_crc) {
      err_hdr.payload_crc32 = foundation::crc32_ieee(nullptr, 0U);
    }
    return reply(std::move(token), err_hdr);
  }

  // Queries or acknowledges a `SystemPulseCode::ClientUnblock` event, releasing the reply slot.
  [[nodiscard]] foundation::Expected<ClientUnblockStatus> query_client_unblock(
      ReplyTokenId token_id) const noexcept;

  [[nodiscard]] static foundation::Status reply_raw(
      system::BorrowedHandle endpoint_handle, ReplyTokenId token_id,
      const MessageHeader& reply_header,
      std::span<const foundation::ConstScatterBuffer> reply_segments,
      std::span<const TransferredHandleDescriptor> reply_handles) noexcept;

 private:
  system::DescriptorHandle handle_{};
};

inline void ReplyToken::abort_if_unreplied() noexcept {
  if (is_pending()) {
    MessageHeader abort_hdr{};
    abort_hdr.struct_size = static_cast<std::uint32_t>(MessageHeader::kWireSizeBytes);
    abort_hdr.set_flag_set(MessageFlag::IsReply | MessageFlag::IsErrorReply);
    abort_hdr.status_code = static_cast<std::int32_t>(foundation::StatusCode::Canceled);
    const system::BorrowedHandle ep = endpoint_handle_;
    const ReplyTokenId tok = consume();
    (void)RpcEndpoint::reply_raw(ep, tok, abort_hdr, {}, {});
  }
}

static_assert(ReplyTokenId::compose(0x1234U, 0x89ABCDEFU, 0x0042U).slot_index() == 0x0042U);
static_assert(ReplyTokenId::compose(0x1234U, 0x89ABCDEFU, 0x0042U).generation() == 0x89ABCDEFU);
static_assert(ReplyTokenId::compose(0x1234U, 0x89ABCDEFU, 0x0042U).endpoint_tag() == 0x1234U);

}  // namespace gbx::api::ipc
