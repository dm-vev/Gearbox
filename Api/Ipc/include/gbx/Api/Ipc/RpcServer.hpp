/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiIpc
 * File:   RpcServer.hpp
 *
 * Layer 2 inter-process messaging, RPC, pulse, and event-bus API header for rpc server.
 * Primary types: DeferredRpcReply, RpcRequestContext, RpcServerTelemetry, RpcServer.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

#include "gbx/Api/Ipc/CallerCredentials.hpp"
#include "gbx/Api/Ipc/MessageHeader.hpp"
#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/Ipc/Pulse.hpp"
#include "gbx/Api/Ipc/RpcEndpoint.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/EventLoop.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/FixedHashMap.hpp"
#include "gbx/Foundation/Function.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::ipc {

// Move-only RAII deferred-reply ticket extracted via `RpcRequestContext::defer_reply()` so
// asynchronous server operations (LoRa TX, Wi-Fi DNS, DMA playback, Companion sync) can complete
// out-of-line on `EventLoop` callbacks and cancel cleanly when `SystemPulseCode::ClientUnblock`
// reports that the client timed out or aborted.
class DeferredRpcReply {
 public:
  DeferredRpcReply() noexcept = default;

  DeferredRpcReply(ReplyToken&& active_token, const MessageHeader& original_request_header,
                   bool compute_reply_crc32 = false) noexcept
      : token_(std::move(active_token)),
        request_header_(original_request_header),
        compute_crc32_(compute_reply_crc32) {}

  DeferredRpcReply(const DeferredRpcReply&) = delete;
  DeferredRpcReply& operator=(const DeferredRpcReply&) = delete;
  DeferredRpcReply(DeferredRpcReply&&) noexcept = default;
  DeferredRpcReply& operator=(DeferredRpcReply&&) noexcept = default;
  ~DeferredRpcReply() noexcept = default;

  [[nodiscard]] bool is_pending() const noexcept { return token_.is_pending(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_pending(); }
  [[nodiscard]] ReplyTokenId token_id() const noexcept { return token_.id(); }
  [[nodiscard]] const ReplyToken& token() const noexcept { return token_; }
  [[nodiscard]] ReplyToken release_token() noexcept { return std::move(token_); }
  [[nodiscard]] const MessageHeader& request_header() const noexcept { return request_header_; }
  [[nodiscard]] bool compute_crc32() const noexcept { return compute_crc32_; }

  [[nodiscard]] foundation::Status complete(
      const RpcEndpoint& endpoint, MessageWriter& writer,
      foundation::Status operation_status = foundation::Status::ok()) noexcept {
    if (!token_.is_pending()) {
      return foundation::StatusCode::InvalidState;
    }
    return endpoint.reply_writer(std::move(token_), request_header_, writer, operation_status,
                                 compute_crc32_);
  }

  [[nodiscard]] foundation::Status complete_empty(
      const RpcEndpoint& endpoint,
      foundation::Status operation_status = foundation::Status::ok()) noexcept {
    if (!token_.is_pending()) {
      return foundation::StatusCode::InvalidState;
    }
    InlineMessageWriter<16U> empty_writer{};
    return endpoint.reply_writer(std::move(token_), request_header_, empty_writer,
                                 operation_status, compute_crc32_);
  }

  [[nodiscard]] foundation::Status fail(
      const RpcEndpoint& endpoint, foundation::Status error_status) noexcept {
    if (!token_.is_pending()) {
      return foundation::StatusCode::InvalidState;
    }
    return endpoint.reply_error(std::move(token_), request_header_, error_status, compute_crc32_);
  }

  // Discards the local token after acknowledging a kernel `ClientUnblock` pulse without sending
  // a redundant abort reply over a retired slot.
  void discard_after_client_unblock() noexcept { (void)token_.consume(); }

 private:
  ReplyToken token_{};
  MessageHeader request_header_{};
  bool compute_crc32_{false};
};

// Per-call context passed to registered `RpcServer` method handlers.
// Supports both fast zero-allocation synchronous replies on handler return and deferred
// asynchronous completion via `take_reply_token()` / `defer_reply()`.
class RpcRequestContext {
 public:
  RpcRequestContext(const RpcEndpoint& server_endpoint, const MessageHeader& request_hdr,
                    const CallerCredentials& caller_creds, ReplyToken& active_token,
                    std::uint32_t total_req_bytes, std::uint32_t client_max_reply,
                    bool compute_reply_crc32 = false) noexcept
      : endpoint_(server_endpoint),
        request_header_(request_hdr),
        caller_(caller_creds),
        reply_token_(active_token),
        token_id_(active_token.id()),
        total_request_bytes_(total_req_bytes),
        max_reply_bytes_(client_max_reply),
        compute_reply_crc32_(compute_reply_crc32) {}

  [[nodiscard]] const RpcEndpoint& endpoint() const noexcept { return endpoint_; }
  [[nodiscard]] const MessageHeader& request_header() const noexcept { return request_header_; }
  [[nodiscard]] const CallerCredentials& caller() const noexcept { return caller_; }
  [[nodiscard]] const ReplyToken& reply_token() const noexcept { return reply_token_; }
  [[nodiscard]] ReplyTokenId reply_token_id() const noexcept { return token_id_; }
  [[nodiscard]] std::uint32_t total_request_bytes() const noexcept { return total_request_bytes_; }
  [[nodiscard]] std::uint32_t client_max_reply_bytes() const noexcept { return max_reply_bytes_; }
  [[nodiscard]] bool is_reply_deferred() const noexcept { return reply_deferred_; }
  [[nodiscard]] bool reply_crc32_enabled() const noexcept { return compute_reply_crc32_; }

  // Transfers move-only ownership of the live `ReplyToken` out of `RpcServer::dispatch_event`
  // so the handler can complete the RPC asynchronously later (and cancel in-flight work if
  // `RpcServer::set_client_unblock_handler` fires with `reply_token_id()`).
  [[nodiscard]] ReplyToken take_reply_token() noexcept {
    reply_deferred_ = true;
    return std::move(reply_token_);
  }

  // Convenience wrapper returning a `DeferredRpcReply` bundling the moved `ReplyToken`,
  // original `MessageHeader`, and CRC32 policy for out-of-line completion.
  [[nodiscard]] DeferredRpcReply defer_reply() noexcept {
    return DeferredRpcReply{take_reply_token(), request_header_, compute_reply_crc32_};
  }

  // Zero-copy streaming read of bulk client request data beyond the initial inline receive buffer.
  [[nodiscard]] foundation::Expected<std::size_t> read_request_chunk(
      std::size_t source_offset_bytes, std::span<std::uint8_t> destination) const noexcept {
    return endpoint_.read_request_chunk(token_id_, source_offset_bytes, destination);
  }

  // Zero-copy streaming write directly into the blocked client's reply buffers.
  [[nodiscard]] foundation::Expected<std::size_t> write_reply_chunk(
      std::size_t destination_offset_bytes,
      std::span<const std::uint8_t> source) const noexcept {
    return endpoint_.write_reply_chunk(token_id_, destination_offset_bytes, source);
  }

 private:
  const RpcEndpoint& endpoint_;
  MessageHeader request_header_;
  CallerCredentials caller_;
  ReplyToken& reply_token_;
  ReplyTokenId token_id_{};
  std::uint32_t total_request_bytes_{0};
  std::uint32_t max_reply_bytes_{0};
  bool reply_deferred_{false};
  bool compute_reply_crc32_{false};
};

struct RpcServerTelemetry {
  std::uint64_t requests_dispatched{0};
  std::uint64_t deferred_replies_issued{0};
  std::uint64_t capability_rejections{0};
  std::uint64_t unknown_method_rejections{0};
  std::uint64_t pulses_processed{0};
  std::uint64_t client_unblocks_observed{0};
};

// Deterministic zero-heap method-dispatching RPC server over a synchronous `RpcEndpoint`.
// Enforces protocol ID (`interface_ordinal`), schema version compatibility, CRC32 integrity,
// and caller capability masks before invoking registered handlers.
template <std::size_t MaxMethodSlots = 32U, std::size_t InlineBufferBytes = 1024U>
class RpcServer {
  static_assert(MaxMethodSlots >= 4U && ((MaxMethodSlots & (MaxMethodSlots - 1U)) == 0U),
                "RpcServer MaxMethodSlots must be a power of two >= 4");
  static_assert(InlineBufferBytes >= 64U, "RpcServer InlineBufferBytes must be >= 64");

 public:
  using MethodHandler = foundation::InlineFunction<
      foundation::Status(RpcRequestContext&, MessageReader&, MessageWriter&), 32U>;
  using PulseCallback = foundation::InlineFunction<void(const Pulse&), 32U>;
  using ClientUnblockCallback = foundation::InlineFunction<void(ReplyTokenId), 32U>;

  RpcServer(RpcEndpoint bound_endpoint, ProtocolId served_protocol,
            SchemaVersion min_supported_schema = 1U,
            SchemaVersion current_schema = 1U) noexcept
      : endpoint_(std::move(bound_endpoint)),
        protocol_id_(served_protocol),
        min_schema_version_(min_supported_schema),
        current_schema_version_(current_schema) {}

  RpcServer(const RpcServer&) = delete;
  RpcServer& operator=(const RpcServer&) = delete;

  ~RpcServer() noexcept = default;

  [[nodiscard]] const RpcEndpoint& endpoint() const noexcept { return endpoint_; }
  [[nodiscard]] RpcEndpoint& endpoint() noexcept { return endpoint_; }
  [[nodiscard]] ProtocolId protocol_id() const noexcept { return protocol_id_; }

  // Controls whether IEEE CRC-32 checksums are stamped on all outgoing replies even when the
  // client request did not set `MessageFlag::HasPayloadCrc32` (defaults to `true` so clients
  // enabling `RpcClient::set_crc32_verification(true)` always receive verified replies).
  void set_always_compute_reply_crc32(bool enabled) noexcept {
    always_compute_reply_crc32_ = enabled;
  }
  [[nodiscard]] bool always_compute_reply_crc32() const noexcept {
    return always_compute_reply_crc32_;
  }

  // Registers a method handler protected by `required_capabilities` (checked automatically against
  // kernel-stamped `CallerCredentials::effective_capability_mask` prior to handler execution).
  [[nodiscard]] foundation::Status register_handler(
      MethodOrdinal method_ordinal,
      system::ProcessCapabilityMask required_capabilities,
      MethodHandler handler_fn,
      CallerTrustTier min_trust = CallerTrustTier::UntrustedPackage) noexcept {
    if (!handler_fn) {
      return foundation::StatusCode::InvalidArgument;
    }
    RouteEntry route{};
    route.required_capabilities = required_capabilities;
    route.minimum_trust = min_trust;
    route.handler = std::move(handler_fn);
    if (!routes_.insert_or_assign(static_cast<std::uint32_t>(method_ordinal), std::move(route))) {
      return foundation::StatusCode::OutOfMemory;
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status register_handler(
      MethodOrdinal method_ordinal,
      system::ProcessCapability single_capability,
      MethodHandler handler_fn) noexcept {
    return register_handler(method_ordinal, system::ProcessCapabilityMask{single_capability},
                            std::move(handler_fn));
  }

  bool unregister_handler(MethodOrdinal method_ordinal) noexcept {
    return routes_.erase(static_cast<std::uint32_t>(method_ordinal));
  }

  void set_pulse_handler(PulseCallback callback) noexcept {
    pulse_handler_ = std::move(callback);
  }

  void set_client_unblock_handler(ClientUnblockCallback callback) noexcept {
    unblock_handler_ = std::move(callback);
  }

  void request_stop() noexcept { stop_requested_.store(true, std::memory_order_release); }
  [[nodiscard]] bool is_stop_requested() const noexcept {
    return stop_requested_.load(std::memory_order_acquire);
  }

  [[nodiscard]] RpcServerTelemetry telemetry() const noexcept { return telemetry_; }

  // Processes at most one pending RPC request or pulse up to `deadline`.
  // Returns `true` if an event was handled, `false` if `deadline` expired with no traffic.
  [[nodiscard]] foundation::Expected<bool> pump_once(
      foundation::Deadline deadline = foundation::Deadline::immediate()) noexcept {
    if (!endpoint_.is_valid()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }

    reset_scratch_handles();
    auto recv_res = endpoint_.receive_request(request_arena_, request_handles_, deadline);
    if (!recv_res.has_value()) {
      const foundation::StatusCode code = recv_res.error().code();
      if (code == foundation::StatusCode::TimedOut || code == foundation::StatusCode::QueueEmpty ||
          code == foundation::StatusCode::WouldBlock) {
        return false;
      }
      return foundation::unexpected(recv_res.error());
    }

    dispatch_event(std::move(recv_res.value()));
    return true;
  }

  // Runs the RPC dispatch loop as a C++20 stackless coroutine integrated with `event_loop`
  // until `request_stop()` or `event_loop.request_stop()` is signaled.
  [[nodiscard]] coroutines::Task<foundation::Status> run_forever(
      system::EventLoop& event_loop) noexcept {
    if (!endpoint_.is_valid()) {
      co_return foundation::Status{foundation::StatusCode::InvalidHandle};
    }

    while (!is_stop_requested() && !event_loop.is_stop_requested()) {
      reset_scratch_handles();
      auto recv_res = co_await endpoint_.async_receive_request(
          request_arena_, request_handles_, foundation::Deadline::infinite(), &event_loop);
      if (!recv_res.has_value()) {
        if (recv_res.error().code() == foundation::StatusCode::Interrupted ||
            recv_res.error().code() == foundation::StatusCode::Canceled) {
          if (is_stop_requested() || event_loop.is_stop_requested()) {
            break;
          }
          continue;
        }
        co_return recv_res.error();
      }
      dispatch_event(std::move(recv_res.value()));
    }
    co_return foundation::Status::ok();
  }

 private:
  struct RouteEntry {
    system::ProcessCapabilityMask required_capabilities{};
    CallerTrustTier minimum_trust{CallerTrustTier::UntrustedPackage};
    MethodHandler handler{};
  };

  void reset_scratch_handles() noexcept {
    for (auto& h : request_handles_) {
      (void)h.reset();
    }
  }

  void dispatch_event(ReceivedRpcEvent&& event) noexcept {
    if (const auto unblock_tok = event.as_client_unblock_token(); unblock_tok.has_value()) {
      ++telemetry_.pulses_processed;
      ++telemetry_.client_unblocks_observed;
      if (unblock_handler_) {
        unblock_handler_(unblock_tok.value());
      }
      (void)endpoint_.query_client_unblock(unblock_tok.value());
      return;
    }

    if (const Pulse* p = event.pulse_if(); p != nullptr) {
      ++telemetry_.pulses_processed;
      if (pulse_handler_) {
        pulse_handler_(*p);
      }
      return;
    }

    IncomingRpcRequest* req = event.request_if();
    if (req == nullptr) {
      return;
    }

    const bool compute_reply_crc =
        always_compute_reply_crc32_ || req->header.flag_set().has(MessageFlag::HasPayloadCrc32);

    if (req->header.struct_size != MessageHeader::kWireSizeBytes ||
        req->header.interface_ordinal != protocol_id_.raw()) {
      (void)endpoint_.reply_error(std::move(req->reply_token), req->header,
                                  foundation::StatusCode::ProtocolError, compute_reply_crc);
      return;
    }

    const SchemaVersion req_schema = req->header.schema_version();
    if (req_schema < min_schema_version_ || req_schema > current_schema_version_) {
      (void)endpoint_.reply_error(std::move(req->reply_token), req->header,
                                  foundation::StatusCode::SchemaVersionMismatch,
                                  compute_reply_crc);
      return;
    }

    RouteEntry* route = routes_.find(static_cast<std::uint32_t>(req->header.method_ordinal));
    if (route == nullptr || !route->handler) {
      ++telemetry_.unknown_method_rejections;
      (void)endpoint_.reply_error(std::move(req->reply_token), req->header,
                                  foundation::StatusCode::NotSupported, compute_reply_crc);
      return;
    }

    const foundation::Status auth_st =
        req->caller.authorize(route->required_capabilities, foundation::kNullOpt,
                              route->minimum_trust);
    if (!auth_st.is_ok()) {
      ++telemetry_.capability_rejections;
      (void)endpoint_.reply_error(std::move(req->reply_token), req->header, auth_st,
                                  compute_reply_crc);
      return;
    }

    const std::size_t copied_bytes =
        (req->inline_copied_bytes <= request_arena_.size())
            ? static_cast<std::size_t>(req->inline_copied_bytes)
            : request_arena_.size();
    const std::size_t handle_cnt =
        (req->transferred_handle_count <= request_handles_.size())
            ? static_cast<std::size_t>(req->transferred_handle_count)
            : request_handles_.size();

    MessageReader reader{
        std::span<const std::uint8_t>{request_arena_.data(), copied_bytes},
        std::span<system::DescriptorHandle>{request_handles_.data(), handle_cnt},
    };
    if (!req->has_unread_stream_bytes && req->header.flag_set().has(MessageFlag::HasPayloadCrc32)) {
      const foundation::Status crc_st = reader.verify_payload_integrity(req->header, true);
      if (!crc_st.is_ok()) {
        (void)endpoint_.reply_error(std::move(req->reply_token), req->header, crc_st,
                                    compute_reply_crc);
        return;
      }
    }

    const std::size_t effective_reply_cap =
        (req->max_reply_bytes < reply_arena_.size())
            ? static_cast<std::size_t>(req->max_reply_bytes)
            : reply_arena_.size();
    MessageWriter writer{std::span<std::uint8_t>{reply_arena_.data(), effective_reply_cap}};
    RpcRequestContext ctx{endpoint_,        req->header,             req->caller,
                          req->reply_token, req->total_request_bytes, req->max_reply_bytes,
                          compute_reply_crc};

    ++telemetry_.requests_dispatched;
    const foundation::Status handler_st = route->handler(ctx, reader, writer);
    if (!handler_st.is_ok()) {
      if (req->reply_token.is_pending()) {
        (void)endpoint_.reply_error(std::move(req->reply_token), req->header, handler_st,
                                    compute_reply_crc);
      }
      return;
    }

    if (ctx.is_reply_deferred() || !req->reply_token.is_pending()) {
      ++telemetry_.deferred_replies_issued;
      return;
    }

    if (!writer.is_ok()) {
      (void)endpoint_.reply_error(std::move(req->reply_token), req->header, writer.status(),
                                  compute_reply_crc);
      return;
    }
    (void)endpoint_.reply_writer(std::move(req->reply_token), req->header, writer,
                                 foundation::Status::ok(), compute_reply_crc);
  }

  RpcEndpoint endpoint_{};
  ProtocolId protocol_id_{};
  SchemaVersion min_schema_version_{1U};
  SchemaVersion current_schema_version_{1U};
  bool always_compute_reply_crc32_{true};
  foundation::FixedHashMap<std::uint32_t, RouteEntry, MaxMethodSlots> routes_{};
  PulseCallback pulse_handler_{};
  ClientUnblockCallback unblock_handler_{};
  alignas(8) std::array<std::uint8_t, InlineBufferBytes> request_arena_{};
  alignas(8) std::array<std::uint8_t, InlineBufferBytes> reply_arena_{};
  std::array<system::DescriptorHandle, kMaxTransferredHandles> request_handles_{};
  RpcServerTelemetry telemetry_{};
  std::atomic<bool> stop_requested_{false};
};

}  // namespace gbx::api::ipc
