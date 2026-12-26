/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiPower
 * File:   SleepObserver.hpp
 *
 * Layer 2 battery, charger, communication profile, and wake-lock API header for sleep observer.
 * Primary types: SleepAckTokenTag, SleepTransitionPhase, SleepTransitionEvent, SleepObserverConfig.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

#include "gbx/Api/Ipc/Channel.hpp"
#include "gbx/Api/Ipc/MessageHeader.hpp"
#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/Power/SleepState.hpp"
#include "gbx/Api/Power/WakeReasonReport.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/EventLoop.hpp"
#include "gbx/Api/System/WaitSet.hpp"
#include "gbx/Api/System/WaitSignal.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Function.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::power {

inline constexpr std::string_view kSleepCoordinatorServiceName = "gbx.power.sleep_coordinator";
inline constexpr ipc::ProtocolId kSleepCoordinatorProtocol =
    ipc::protocol_id_from_name(kSleepCoordinatorServiceName);

struct SleepAckTokenTag {};
using SleepAckToken = foundation::StrongId<SleepAckTokenTag, std::uint64_t>;

enum class SleepTransitionPhase : std::uint8_t {
  PrepareForSleep = 0U,   // System is entering sleep; flush dirty buffers before `ack_deadline`
  SleepAborted = 1U,      // Pending sleep entry canceled due to late interrupt or new WakeLock
  ResumedFromSleep = 2U,  // System woke up; `wake_report` carries attribution and sleep duration
};

// Event sample delivered to registered `SleepObserver` clients before and after hardware sleep.
struct SleepTransitionEvent {
  SleepTransitionPhase phase{SleepTransitionPhase::PrepareForSleep};
  SystemPowerState target_or_prior_state{SystemPowerState::LightSleepPsramRetained};
  SleepAckToken prepare_ack_token{};
  foundation::Deadline ack_deadline{foundation::Deadline::immediate()};
  WakeReasonReport wake_report{};
  foundation::MonotonicTime timestamp{};

  [[nodiscard]] constexpr bool requires_acknowledgment() const noexcept {
    return phase == SleepTransitionPhase::PrepareForSleep && prepare_ack_token.is_valid();
  }
};

// Fluent configuration builder for `SleepObserver::subscribe`.
// Bounds pre-sleep flush acknowledgment windows to `[10 ms, 1000 ms]` so misbehaving daemons or
// apps can never stall Light/Deep Sleep indefinitely.
class SleepObserverConfig {
 public:
  static constexpr std::size_t kMaxObserverNameBytes = 31U;
  static constexpr foundation::Duration kMinAckBudget =
      foundation::Duration::from_milliseconds(10);
  static constexpr foundation::Duration kDefaultAckBudget =
      foundation::Duration::from_milliseconds(150);
  static constexpr foundation::Duration kMaxAckBudget =
      foundation::Duration::from_milliseconds(1000);

  constexpr SleepObserverConfig() noexcept = default;

  SleepObserverConfig& with_observer_name(std::string_view label) noexcept {
    name_fits_ = observer_name_.assign(label);
    return *this;
  }

  constexpr SleepObserverConfig& with_prepare_ack_window(
      bool require_ack, foundation::Duration requested_budget = kDefaultAckBudget) noexcept {
    requires_prepare_ack_ = require_ack;
    ack_budget_ = requested_budget;
    return *this;
  }

  constexpr SleepObserverConfig& with_light_sleep_notifications(bool enabled) noexcept {
    observe_light_sleep_ = enabled;
    return *this;
  }

  constexpr SleepObserverConfig& with_deep_sleep_notifications(bool enabled) noexcept {
    observe_deep_sleep_ = enabled;
    return *this;
  }

  [[nodiscard]] std::string_view observer_name() const noexcept { return observer_name_.view(); }
  [[nodiscard]] constexpr bool requires_prepare_ack() const noexcept {
    return requires_prepare_ack_;
  }
  [[nodiscard]] constexpr foundation::Duration ack_budget() const noexcept { return ack_budget_; }
  [[nodiscard]] constexpr bool observe_light_sleep() const noexcept { return observe_light_sleep_; }
  [[nodiscard]] constexpr bool observe_deep_sleep() const noexcept { return observe_deep_sleep_; }

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (!name_fits_) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (!observe_light_sleep_ && !observe_deep_sleep_) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (requires_prepare_ack_ &&
        (ack_budget_.is_infinite() || ack_budget_ < kMinAckBudget || ack_budget_ > kMaxAckBudget)) {
      return foundation::StatusCode::OutOfRange;
    }
    return foundation::Status::ok();
  }

 private:
  foundation::StaticString<kMaxObserverNameBytes> observer_name_{};
  bool name_fits_{true};
  bool requires_prepare_ack_{false};
  foundation::Duration ack_budget_{kDefaultAckBudget};
  bool observe_light_sleep_{true};
  bool observe_deep_sleep_{true};
};

class SleepObserver;

// Move-only RAII scope guard guaranteeing `acknowledge_sleep_ready(token)` is transmitted as soon
// as the subscriber finishes flushing its dirty microSD/radio buffers on scope exit.
class ScopedSleepPrepareAck {
 public:
  ScopedSleepPrepareAck() noexcept = default;

  ScopedSleepPrepareAck(SleepObserver* owner_observer, SleepAckToken pending_token) noexcept
      : observer_(owner_observer), token_(pending_token) {}

  ScopedSleepPrepareAck(const ScopedSleepPrepareAck&) = delete;
  ScopedSleepPrepareAck& operator=(const ScopedSleepPrepareAck&) = delete;

  ScopedSleepPrepareAck(ScopedSleepPrepareAck&& other) noexcept
      : observer_(std::exchange(other.observer_, nullptr)),
        token_(std::exchange(other.token_, SleepAckToken::invalid())) {}

  ScopedSleepPrepareAck& operator=(ScopedSleepPrepareAck&& other) noexcept {
    if (this != &other) {
      (void)complete_now();
      observer_ = std::exchange(other.observer_, nullptr);
      token_ = std::exchange(other.token_, SleepAckToken::invalid());
    }
    return *this;
  }

  ~ScopedSleepPrepareAck() noexcept { (void)complete_now(); }

  [[nodiscard]] bool is_pending() const noexcept {
    return observer_ != nullptr && token_.is_valid();
  }

  [[nodiscard]] SleepAckToken token() const noexcept { return token_; }

  foundation::Status complete_now() noexcept;

 private:
  SleepObserver* observer_{nullptr};
  SleepAckToken token_{};
};

// Move-only RAII pre-sleep prepare / post-wake resume subscription and power-state inspector.
// Supports both non-blocking `EventLoop` watch attachment (`attach_to_event_loop`) and WaitSet-
// suspended C++20 coroutine awaiting (`async_next_transition`).
class SleepObserver {
 public:
  static constexpr std::uint64_t kDefaultEventLoopWatchKey = 0x4742585F'534C504FULL;  // "GBX_SLPO"
  static constexpr ipc::MethodOrdinal kMethodSubscribeObserver = 1U;
  static constexpr ipc::MethodOrdinal kMethodAckSleepReady = 2U;

  using SleepTransitionCallback =
      foundation::InlineFunction<void(const SleepTransitionEvent&, ScopedSleepPrepareAck&&), 32U>;

  SleepObserver() noexcept = default;
  explicit SleepObserver(ipc::Channel event_channel) noexcept
      : channel_(std::move(event_channel)) {}

  SleepObserver(const SleepObserver&) = delete;
  SleepObserver& operator=(const SleepObserver&) = delete;

  SleepObserver(SleepObserver&& other) noexcept
      : channel_(std::move(other.channel_)),
        callback_(std::move(other.callback_)),
        attached_loop_(std::exchange(other.attached_loop_, nullptr)),
        watch_key_(other.watch_key_) {
    rebind_event_loop_watch_after_move();
  }

  SleepObserver& operator=(SleepObserver&& other) noexcept {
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

  ~SleepObserver() noexcept { detach_from_event_loop(); }

  [[nodiscard]] static foundation::Expected<SleepObserver> subscribe(
      const SleepObserverConfig& config = SleepObserverConfig{}) noexcept;

  // Non-blocking WaitSet-driven C++20 coroutine subscription to the OS Sleep Coordinator.
  [[nodiscard]] static coroutines::Task<foundation::Expected<SleepObserver>> async_subscribe(
      SleepObserverConfig config = SleepObserverConfig{},
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    const foundation::Status valid_st = config.validate();
    if (!valid_st.is_ok()) {
      co_return foundation::unexpected(valid_st);
    }

    auto dir = ipc::ServiceDirectory::connect(foundation::Deadline::immediate());
    if (!dir.has_value()) {
      co_return foundation::unexpected(dir.error());
    }
    auto endpoint_res = co_await dir.value().async_connect_service(
        kSleepCoordinatorServiceName, ipc::ServiceVersion{1U, 0U}, deadline, executor);
    if (!endpoint_res.has_value()) {
      co_return foundation::unexpected(endpoint_res.error());
    }

    ipc::RpcClient rpc{std::move(endpoint_res).value(), kSleepCoordinatorProtocol};
    ipc::InlineMessageWriter<96U> req{};
    (void)req.write_string(config.observer_name());
    (void)req.write_bool(config.requires_prepare_ack());
    (void)req.write_duration(config.ack_budget());
    (void)req.write_bool(config.observe_light_sleep());
    (void)req.write_bool(config.observe_deep_sleep());

    ipc::InlineMessageReceiveBuffer<64U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    const foundation::Status call_st =
        co_await rpc.async_call(kMethodSubscribeObserver, req, rep, deadline, executor);
    if (!call_st.is_ok()) {
      co_return foundation::unexpected(call_st);
    }

    const auto slot_idx = rep.read_u16();
    if (!slot_idx.has_value()) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    auto stream_h = rep.take_handle(slot_idx.value(), system::ObjectKind::Channel);
    if (!stream_h.has_value()) {
      co_return foundation::unexpected(stream_h.error());
    }
    co_return SleepObserver{ipc::Channel::adopt(std::move(stream_h).value())};
  }

  [[nodiscard]] static SleepObserver adopt(ipc::Channel event_channel) noexcept {
    return SleepObserver{std::move(event_channel)};
  }

  [[nodiscard]] bool is_subscribed() const noexcept { return channel_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_subscribed(); }
  [[nodiscard]] system::BorrowedHandle channel_handle() const noexcept {
    return channel_.handle();
  }
  [[nodiscard]] bool is_attached_to_event_loop() const noexcept {
    return attached_loop_ != nullptr;
  }

  // Registers `channel_` on `target_loop` so incoming `PrepareForSleep` / `ResumedFromSleep`
  // events drain automatically on `WaitSignal::Readable` and deliver an RAII `ScopedSleepPrepareAck`
  // guard to `on_transition`.
  [[nodiscard]] foundation::Status attach_to_event_loop(
      system::EventLoop& target_loop, SleepTransitionCallback on_transition,
      std::uint64_t registration_key = kDefaultEventLoopWatchKey) noexcept {
    if (!is_subscribed() || !on_transition) {
      return foundation::StatusCode::InvalidArgument;
    }
    detach_from_event_loop();
    callback_ = std::move(on_transition);
    watch_key_ = registration_key;
    SleepObserver* self_ptr = this;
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

  // Queries current system power tier, active wake locks by domain, and top sleep inhibitors.
  [[nodiscard]] static foundation::Expected<SleepInhibitorSummary> query_power_state() noexcept;

  // Queries hardware/timer wakeup attribution from the most recent Light or Deep Sleep cycle.
  [[nodiscard]] static foundation::Expected<WakeReasonReport> query_last_wake_report() noexcept;

  // Non-blocking poll for a queued `PrepareForSleep` / `ResumedFromSleep` event.
  [[nodiscard]] foundation::Expected<foundation::Optional<SleepTransitionEvent>>
  poll_transition() noexcept;

  // Non-blocking WaitSet-driven C++20 coroutine awaiting the next pre-sleep or post-wake event.
  [[nodiscard]] coroutines::Task<foundation::Expected<SleepTransitionEvent>> async_next_transition(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    if (!is_subscribed()) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    for (;;) {
      const auto polled = poll_transition();
      if (!polled.has_value()) {
        co_return foundation::unexpected(polled.error());
      }
      if (polled.value().has_value()) {
        co_return polled.value().value();
      }

      const auto ready = co_await system::async_wait_handle_once(
          channel_.handle(), system::SignalMask::channel_readable_or_closed(), deadline, executor);
      if (!ready.has_value()) {
        co_return foundation::unexpected(ready.error());
      }
      if (ready.value().is_peer_closed() && !ready.value().is_readable()) {
        const auto final_drain = poll_transition();
        if (final_drain.has_value() && final_drain.value().has_value()) {
          co_return final_drain.value().value();
        }
        co_return foundation::unexpected(foundation::Status{foundation::StatusCode::PeerClosed});
      }
    }
  }

  // Signals that this subscriber has flushed its buffers and is ready for hardware sleep entry.
  [[nodiscard]] foundation::Status acknowledge_sleep_ready(SleepAckToken token) noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_acknowledge_sleep_ready(
      SleepAckToken token, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    if (!is_subscribed()) {
      co_return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    if (!token.is_valid()) {
      co_return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    ipc::InlineMessageWriter<32U> writer{};
    (void)writer.write_u64(token.raw());
    const ipc::MessageHeader hdr =
        ipc::MessageHeader::make_one_way(kSleepCoordinatorProtocol, kMethodAckSleepReady);
    co_return co_await channel_.async_send_writer(hdr, writer, true, deadline, executor);
  }

  [[nodiscard]] ScopedSleepPrepareAck make_scoped_ack(const SleepTransitionEvent& event) noexcept {
    if (!event.requires_acknowledgment()) {
      return ScopedSleepPrepareAck{};
    }
    return ScopedSleepPrepareAck{this, event.prepare_ack_token};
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
    SleepObserver* self_ptr = this;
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
      auto next_res = poll_transition();
      if (!next_res.has_value() || !next_res.value().has_value()) {
        break;
      }
      const SleepTransitionEvent ev = next_res.value().value();
      ScopedSleepPrepareAck scoped_ack = make_scoped_ack(ev);
      callback_(ev, std::move(scoped_ack));
    }
  }

  ipc::Channel channel_{};
  SleepTransitionCallback callback_{};
  system::EventLoop* attached_loop_{nullptr};
  std::uint64_t watch_key_{kDefaultEventLoopWatchKey};
};

inline foundation::Status ScopedSleepPrepareAck::complete_now() noexcept {
  if (!is_pending()) {
    return foundation::Status::ok();
  }
  SleepObserver* target_observer = std::exchange(observer_, nullptr);
  const SleepAckToken target_token = std::exchange(token_, SleepAckToken::invalid());
  return target_observer->acknowledge_sleep_ready(target_token);
}

}  // namespace gbx::api::power
