/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiApplication
 * File:   InvocationHandler.hpp
 *
 * Layer 2 application lifecycle, manifest, settings, and runtime API header for invocation handler.
 * Primary types: IncomingInvocation, InvocationHandler, InvocationReplyToken.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>
#include <string_view>
#include <utility>

#include "gbx/Api/Application/Intent.hpp"
#include "gbx/Api/Application/InvocationClient.hpp"
#include "gbx/Api/Ipc/Channel.hpp"
#include "gbx/Api/Ipc/MessageHeader.hpp"
#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/EventLoop.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Api/System/WaitSet.hpp"
#include "gbx/Api/System/WaitSignal.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Function.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::application {

// Incoming cross-application invocation envelope delivered to a target `.gbx` application.
struct IncomingInvocation {
  InvocationRequestId request_id{};
  foundation::StaticString<31U> caller_app_id{};
  system::ProcessId caller_process_id{};
  bool expects_result{false};
  Intent request_intent{};

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    (void)writer.write_u64(request_id.raw());
    (void)writer.write_string(caller_app_id.view());
    (void)writer.write_u32(caller_process_id.raw());
    (void)writer.write_bool(expects_result);
    return request_intent.encode(writer);
  }

  [[nodiscard]] static foundation::Expected<IncomingInvocation> decode(
      ipc::MessageReader& reader) noexcept {
    const auto raw_req = reader.read_u64();
    const auto caller_sv = reader.read_string(31U);
    const auto raw_pid = reader.read_u32();
    const auto exp_res = reader.read_bool();
    if (!raw_req.has_value() || !caller_sv.has_value() || !raw_pid.has_value() ||
        !exp_res.has_value()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    auto parsed_intent = Intent::decode(reader);
    if (!parsed_intent.has_value()) {
      return foundation::unexpected(parsed_intent.error());
    }
    IncomingInvocation out{};
    out.request_id = InvocationRequestId{raw_req.value()};
    (void)out.caller_app_id.assign(caller_sv.value());
    out.caller_process_id = system::ProcessId{raw_pid.value()};
    out.expects_result = exp_res.value();
    out.request_intent = std::move(parsed_intent).value();
    return out;
  }
};

class InvocationHandler;

// Move-only RAII reply obligation for `expects_result == true` modal invocations.
// If destroyed without calling `complete(...)`, automatically transmits `CanceledByUser` so the
// awaiting caller application never deadlocks if a modal screen is dismissed early!
class InvocationReplyToken {
 public:
  InvocationReplyToken() noexcept = default;

  InvocationReplyToken(InvocationHandler* owner_handler, InvocationRequestId pending_id,
                       bool requires_reply) noexcept
      : handler_(owner_handler),
        request_id_(pending_id),
        pending_(requires_reply && owner_handler != nullptr && pending_id.is_valid()) {}

  InvocationReplyToken(const InvocationReplyToken&) = delete;
  InvocationReplyToken& operator=(const InvocationReplyToken&) = delete;

  InvocationReplyToken(InvocationReplyToken&& other) noexcept
      : handler_(std::exchange(other.handler_, nullptr)),
        request_id_(std::exchange(other.request_id_, InvocationRequestId::invalid())),
        pending_(std::exchange(other.pending_, false)) {}

  InvocationReplyToken& operator=(InvocationReplyToken&& other) noexcept {
    if (this != &other) {
      cancel_if_pending();
      handler_ = std::exchange(other.handler_, nullptr);
      request_id_ = std::exchange(other.request_id_, InvocationRequestId::invalid());
      pending_ = std::exchange(other.pending_, false);
    }
    return *this;
  }

  ~InvocationReplyToken() noexcept { cancel_if_pending(); }

  [[nodiscard]] bool expects_reply() const noexcept { return pending_; }
  [[nodiscard]] InvocationRequestId request_id() const noexcept { return request_id_; }

  [[nodiscard]] foundation::Status complete(InvocationResult&& result_payload) noexcept;

  [[nodiscard]] foundation::Status cancel() noexcept {
    return complete(InvocationResult::canceled());
  }

 private:
  void cancel_if_pending() noexcept {
    if (pending_) {
      (void)complete(InvocationResult::canceled());
    }
  }

  InvocationHandler* handler_{nullptr};
  InvocationRequestId request_id_{};
  bool pending_{false};
};

// Incoming invocation listener integrating seamlessly into an application's `system::EventLoop`
// (`attach_to_event_loop`) as well as supporting non-blocking C++20 coroutine
// `async_next_invocation()`.
class InvocationHandler {
 public:
  static constexpr std::uint64_t kDefaultEventLoopWatchKey = 0x4742585F'494E564BULL;  // "GBX_INVK"
  static constexpr ipc::MethodOrdinal kMethodDeliverReply = 10U;

  using InvocationDispatchCallback =
      foundation::InlineFunction<void(IncomingInvocation&&, InvocationReplyToken&&), 32U>;

  InvocationHandler() noexcept = default;
  explicit InvocationHandler(ipc::Channel receiver_channel) noexcept
      : channel_(std::move(receiver_channel)) {}

  InvocationHandler(const InvocationHandler&) = delete;
  InvocationHandler& operator=(const InvocationHandler&) = delete;

  InvocationHandler(InvocationHandler&& other) noexcept
      : channel_(std::move(other.channel_)),
        callback_(std::move(other.callback_)),
        attached_loop_(std::exchange(other.attached_loop_, nullptr)),
        watch_key_(other.watch_key_) {
    rebind_event_loop_watch_after_move();
  }

  InvocationHandler& operator=(InvocationHandler&& other) noexcept {
    if (this != &other) {
      detach_from_event_loop();
      channel_ = std::move(other.channel_);
      callback_ = std::move(other.callback_);
      attached_loop_ = std::exchange(other.attached_loop_, nullptr);
      watch_key_ = other.watch_key_;
      rebind_event_loop_watch_after_move();
    }
    return *this;
  }

  ~InvocationHandler() noexcept { detach_from_event_loop(); }

  [[nodiscard]] static foundation::Expected<InvocationHandler> bind_for_current_app() noexcept;

  [[nodiscard]] static InvocationHandler adopt(ipc::Channel receiver_channel) noexcept {
    return InvocationHandler{std::move(receiver_channel)};
  }

  [[nodiscard]] bool is_bound() const noexcept { return channel_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_bound(); }
  [[nodiscard]] system::BorrowedHandle channel_handle() const noexcept {
    return channel_.handle();
  }

  // Registers `channel_` on `target_loop` so incoming `Intent` invocations drain automatically
  // whenever the kernel `WaitSet` signals `WaitSignal::Readable`.
  [[nodiscard]] foundation::Status attach_to_event_loop(
      system::EventLoop& target_loop, InvocationDispatchCallback on_invocation,
      std::uint64_t registration_key = kDefaultEventLoopWatchKey) noexcept {
    if (!is_bound() || !on_invocation) {
      return foundation::StatusCode::InvalidArgument;
    }
    detach_from_event_loop();
    callback_ = std::move(on_invocation);
    watch_key_ = registration_key;
    InvocationHandler* self_ptr = this;
    const foundation::Status watch_st = target_loop.watch_handle(
        channel_.handle(), watch_key_, system::SignalMask::channel_readable_or_closed(),
        [self_ptr](const system::ReadyEvent&) noexcept { self_ptr->drain_pending_to_callback(); });
    if (!watch_st.is_ok()) {
      callback_.reset();
      return watch_st;
    }
    attached_loop_ = &target_loop;
    return foundation::Status::ok();
  }

  void detach_from_event_loop() noexcept {
    if (attached_loop_ != nullptr) {
      (void)attached_loop_->unwatch_handle(watch_key_);
      attached_loop_ = nullptr;
    }
    callback_.reset();
  }

  [[nodiscard]] foundation::Expected<foundation::Optional<IncomingInvocation>>
  poll_invocation() noexcept;

  // Non-blocking WaitSet-driven C++20 coroutine awaiting the next incoming cross-app invocation.
  [[nodiscard]] coroutines::Task<foundation::Expected<IncomingInvocation>> async_next_invocation(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    if (!is_bound()) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    for (;;) {
      auto polled = poll_invocation();
      if (!polled.has_value()) {
        co_return foundation::unexpected(polled.error());
      }
      if (polled.value().has_value()) {
        co_return std::move(polled.value()).value();
      }

      const auto ready = co_await system::async_wait_handle_once(
          channel_.handle(), system::SignalMask::channel_readable_or_closed(), deadline, executor);
      if (!ready.has_value()) {
        co_return foundation::unexpected(ready.error());
      }
      if (ready.value().is_peer_closed() && !ready.value().is_readable()) {
        auto final_drain = poll_invocation();
        if (final_drain.has_value() && final_drain.value().has_value()) {
          co_return std::move(final_drain.value()).value();
        }
        co_return foundation::unexpected(foundation::Status{foundation::StatusCode::PeerClosed});
      }
    }
  }

  [[nodiscard]] InvocationReplyToken make_reply_token(
      const IncomingInvocation& incoming) noexcept {
    return InvocationReplyToken{this, incoming.request_id, incoming.expects_result};
  }

  [[nodiscard]] foundation::Status send_reply(InvocationRequestId request_id,
                                              const InvocationResult& outcome) noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_send_reply(
      InvocationRequestId request_id, InvocationResult outcome,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    if (!is_bound()) {
      co_return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    if (!request_id.is_valid()) {
      co_return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    ipc::InlineMessageWriter<1024U> writer{};
    (void)writer.write_u64(request_id.raw());
    const foundation::Status enc_st = outcome.encode(writer);
    if (!enc_st.is_ok()) {
      co_return enc_st;
    }
    const ipc::MessageHeader hdr =
        ipc::MessageHeader::make_one_way(kInvocationProtocol, kMethodDeliverReply);
    co_return co_await channel_.async_send_writer(hdr, writer, true, deadline, executor);
  }

 private:
  void rebind_event_loop_watch_after_move() noexcept {
    if (attached_loop_ == nullptr) {
      return;
    }
    if (!channel_.is_valid() || !callback_) {
      (void)attached_loop_->unwatch_handle(watch_key_);
      attached_loop_ = nullptr;
      callback_.reset();
      return;
    }
    InvocationHandler* self_ptr = this;
    const foundation::Status st = attached_loop_->watch_handle(
        channel_.handle(), watch_key_, system::SignalMask::channel_readable_or_closed(),
        [self_ptr](const system::ReadyEvent&) noexcept { self_ptr->drain_pending_to_callback(); });
    if (!st.is_ok()) {
      attached_loop_ = nullptr;
      callback_.reset();
    }
  }

  void drain_pending_to_callback() noexcept {
    while (callback_) {
      auto next_res = poll_invocation();
      if (!next_res.has_value() || !next_res.value().has_value()) {
        break;
      }
      IncomingInvocation incoming = std::move(next_res.value()).value();
      InvocationReplyToken reply_tok = make_reply_token(incoming);
      callback_(std::move(incoming), std::move(reply_tok));
    }
  }

  ipc::Channel channel_{};
  InvocationDispatchCallback callback_{};
  system::EventLoop* attached_loop_{nullptr};
  std::uint64_t watch_key_{kDefaultEventLoopWatchKey};
};

inline foundation::Status InvocationReplyToken::complete(
    InvocationResult&& result_payload) noexcept {
  if (!pending_ || handler_ == nullptr || !request_id_.is_valid()) {
    return foundation::StatusCode::InvalidState;
  }
  InvocationHandler* target_handler = std::exchange(handler_, nullptr);
  const InvocationRequestId target_id =
      std::exchange(request_id_, InvocationRequestId::invalid());
  pending_ = false;
  return target_handler->send_reply(target_id, result_payload);
}

}  // namespace gbx::api::application
