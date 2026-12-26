/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSystem
 * File:   WaitSet.hpp
 *
 * Layer 2 process, thread, clock, event loop, and shared-memory API header for wait set.
 * Primary types: EventLoop, WaitRegistration, WaitSet.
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

#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/WaitSignal.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::system {

class EventLoop;

// Registration specification for batch or fluent attachment to a WaitSet.
struct WaitRegistration {
  BorrowedHandle target_handle{};
  std::uint64_t registration_key{0};
  SignalMask watched_signals{};
  WaitTriggerMode trigger_mode{WaitTriggerMode::Level};
};

// Move-only RAII kernel event multiplexer unifying Channels, Ports, Timers, Events, EventPairs,
// Semaphores, OpenFiles, Processes, Interrupts, MemoryPressure notifications, and non-blocking
// 32-bit user/kernel wake pulses.
class WaitSet {
 public:
  WaitSet() noexcept = default;
  explicit WaitSet(DescriptorHandle owned_handle) noexcept
      : handle_(std::move(owned_handle)) {}

  WaitSet(const WaitSet&) = delete;
  WaitSet& operator=(const WaitSet&) = delete;
  WaitSet(WaitSet&&) noexcept = default;
  WaitSet& operator=(WaitSet&&) noexcept = default;
  ~WaitSet() noexcept = default;

  [[nodiscard]] static foundation::Expected<WaitSet> create() noexcept;

  [[nodiscard]] bool is_valid() const noexcept { return handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_valid(); }
  [[nodiscard]] BorrowedHandle handle() const noexcept { return handle_.borrow(); }
  [[nodiscard]] DescriptorHandle release_handle() noexcept { return std::move(handle_); }

  // Registers or updates observation of `target` under `registration_key` (`GBX_SYSCALL_WAITSET_ADD`).
  [[nodiscard]] foundation::Status attach(
      BorrowedHandle target, std::uint64_t registration_key, SignalMask watched_signals,
      WaitTriggerMode trigger_mode = WaitTriggerMode::Level) const noexcept;

  [[nodiscard]] foundation::Status attach(const WaitRegistration& registration) const noexcept {
    return attach(registration.target_handle, registration.registration_key,
                  registration.watched_signals, registration.trigger_mode);
  }

  // Removes an active watch by target kernel handle (`GBX_SYSCALL_WAITSET_REMOVE` /
  // `WaitSetObject::remove_watch(GbxHandle)`).
  [[nodiscard]] foundation::Status detach(BorrowedHandle target) const noexcept;

  [[nodiscard]] foundation::Status detach_handle(BorrowedHandle target) const noexcept {
    return detach(target);
  }

  // Removes an active registration identified by `registration_key`.
  [[nodiscard]] foundation::Status detach_by_key(std::uint64_t registration_key) const noexcept;

  [[nodiscard]] foundation::Status detach(std::uint64_t registration_key) const noexcept {
    return detach_by_key(registration_key);
  }

  // Posts a zero-allocation non-blocking 32-bit pulse directly into this WaitSet
  // (`GBX_SYSCALL_WAITSET_POST_PULSE`, matching `WaitSetObject::post_pulse` & `GbxWaitEvent::pulse_value`).
  [[nodiscard]] foundation::Status post_pulse(std::uint64_t registration_key,
                                              std::uint16_t pulse_code,
                                              std::uint32_t pulse_value = 0U) const noexcept;

  // Blocks until at least one ReadyEvent is available or `deadline` expires.
  // Returns the number of events written into `out_events` (`1 .. out_events.size()`),
  // or `StatusCode::TimedOut` if `deadline` expired with zero ready events.
  [[nodiscard]] foundation::Expected<std::size_t> wait(
      std::span<ReadyEvent> out_events,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Non-blocking readiness poll (`Deadline::immediate()`).
  [[nodiscard]] foundation::Expected<std::size_t> poll(
      std::span<ReadyEvent> out_events) const noexcept {
    return wait(out_events, foundation::Deadline::immediate());
  }

  // Convenience single-event synchronous wait.
  [[nodiscard]] foundation::Expected<ReadyEvent> wait_one(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    ReadyEvent single_event{};
    const auto count_res = wait(std::span<ReadyEvent>{&single_event, 1}, deadline);
    if (!count_res.has_value()) {
      return foundation::unexpected(count_res.error());
    }
    if (count_res.value() == 0U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::TimedOut});
    }
    return single_event;
  }

  // Non-blocking C++20 coroutine single-shot readiness wait registered directly on `event_loop`
  // without RTTI or blocking the `EventLoop` thread.
  [[nodiscard]] coroutines::Task<foundation::Expected<ReadyEvent>> async_wait_one(
      EventLoop& event_loop, BorrowedHandle target, SignalMask watched_signals,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<ReadyEvent>> async_wait_one(
      BorrowedHandle target, SignalMask watched_signals, EventLoop& event_loop,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    return async_wait_one(event_loop, target, watched_signals, deadline);
  }

  // Executor-aware overload resolving the active thread `EventLoop` via pointer identity (`-fno-rtti`).
  [[nodiscard]] coroutines::Task<foundation::Expected<ReadyEvent>> async_wait_one(
      BorrowedHandle target, SignalMask watched_signals,
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      coroutines::IAsyncExecutor* executor = nullptr) const noexcept;

 private:
  DescriptorHandle handle_{};
};

// Primary non-blocking C++20 coroutine helper awaiting `watched_signals` on `target` via `event_loop`
// (`WaitTriggerMode::OneShot` + min-heap `deadline` cancellation, zero RTTI, zero thread blocking).
[[nodiscard]] coroutines::Task<foundation::Expected<ReadyEvent>> async_wait_handle_once(
    EventLoop& event_loop, BorrowedHandle target, SignalMask watched_signals,
    foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

[[nodiscard]] inline coroutines::Task<foundation::Expected<ReadyEvent>> async_wait_handle_once(
    BorrowedHandle target, SignalMask watched_signals, EventLoop& event_loop,
    foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
  return async_wait_handle_once(event_loop, target, watched_signals, deadline);
}

[[nodiscard]] inline coroutines::Task<foundation::Expected<ReadyEvent>> async_wait_handle_once(
    BorrowedHandle target, SignalMask watched_signals, foundation::Deadline deadline,
    EventLoop& event_loop) noexcept {
  return async_wait_handle_once(event_loop, target, watched_signals, deadline);
}

[[nodiscard]] coroutines::Task<foundation::Expected<ReadyEvent>> async_wait_handle_once(
    BorrowedHandle target, SignalMask watched_signals, foundation::Deadline deadline,
    EventLoop* event_loop) noexcept;

// Executor-aware overload resolving the active thread `EventLoop` via pointer identity (`-fno-rtti`).
[[nodiscard]] coroutines::Task<foundation::Expected<ReadyEvent>> async_wait_handle_once(
    BorrowedHandle target, SignalMask watched_signals,
    foundation::Deadline deadline = foundation::Deadline::infinite(),
    coroutines::IAsyncExecutor* executor = nullptr) noexcept;

}  // namespace gbx::api::system
