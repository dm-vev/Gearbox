/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSystem
 * File:   Event.hpp
 *
 * Layer 2 process, thread, clock, event loop, and shared-memory API header for event.
 * Primary types: EventLoop, EventResetMode, Event.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>
#include <utility>

#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/EventPair.hpp"
#include "gbx/Api/System/WaitSignal.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::system {

class EventLoop;

// Reset behavior when a waiter consumes `WaitSignal::Readable` (`WaitSignal::Signaled`) on an Event.
enum class EventResetMode : std::uint8_t {
  ManualReset = 0,  // Remains signaled waking all waiters until `clear()` is called
  AutoReset = 1,    // Automatically clears `Readable` after releasing a single waiter
};

// Move-only RAII kernel event synchronization object (`ObjectKind::Event`) multiplexable via WaitSet.
//
// Kernel `EventObject` asserts `GBX_SIGNAL_READABLE` (`WaitSignal::Readable == WaitSignal::Signaled`)
// when signaled, and permits user updates strictly within `Readable | User0..User3`.
class Event {
 public:
  Event() noexcept = default;
  explicit Event(DescriptorHandle owned_handle,
                 EventResetMode reset_mode = EventResetMode::ManualReset) noexcept
      : handle_(std::move(owned_handle)), reset_mode_(reset_mode) {}

  Event(const Event&) = delete;
  Event& operator=(const Event&) = delete;
  Event(Event&&) noexcept = default;
  Event& operator=(Event&&) noexcept = default;
  ~Event() noexcept = default;

  [[nodiscard]] static constexpr SignalMask allowed_user_signals() noexcept {
    return SignalMask::allowed_user_event_signals();
  }

  [[nodiscard]] static constexpr bool is_valid_user_signal_mask(SignalMask mask) noexcept {
    return (mask & ~allowed_user_signals()).empty();
  }

  [[nodiscard]] static foundation::Expected<Event> create(
      EventResetMode reset_mode = EventResetMode::ManualReset,
      bool initially_signaled = false) noexcept;

  [[nodiscard]] bool is_valid() const noexcept { return handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_valid(); }
  [[nodiscard]] BorrowedHandle handle() const noexcept { return handle_.borrow(); }
  [[nodiscard]] DescriptorHandle release_handle() noexcept { return std::move(handle_); }
  [[nodiscard]] constexpr EventResetMode reset_mode() const noexcept { return reset_mode_; }

  // Atomically clears `cleared_signals` and asserts `asserted_signals` on the kernel Event.
  // Any bit outside `Readable | User0..User3` fails immediately with `StatusCode::InvalidArgument`.
  [[nodiscard]] foundation::Status update_signals(SignalMask cleared_signals,
                                                  SignalMask asserted_signals) const noexcept;

  // Asserts `WaitSignal::Readable` (`WaitSignal::Signaled`) and any optional `User0..User3` bits.
  [[nodiscard]] foundation::Status signal(
      SignalMask asserted_signals = SignalMask{WaitSignal::Readable}) const noexcept;

  // Deasserts `WaitSignal::Readable` (`WaitSignal::Signaled`) and any specified `User0..User3` bits.
  [[nodiscard]] foundation::Status clear(
      SignalMask cleared_signals = SignalMask{WaitSignal::Readable}) const noexcept;

  [[nodiscard]] foundation::Expected<bool> is_signaled() const noexcept;

  // Blocks until `WaitSignal::Readable` (`Signaled`) is observed or `deadline` expires (`TimedOut`).
  [[nodiscard]] foundation::Status wait(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Non-blocking C++20 coroutine wait registered directly on `event_loop` (`-fno-rtti`).
  [[nodiscard]] coroutines::Task<foundation::Status> async_wait(
      EventLoop& event_loop,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Executor-aware overload resolving the active thread `EventLoop` without RTTI.
  [[nodiscard]] coroutines::Task<foundation::Status> async_wait(
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      coroutines::IAsyncExecutor* executor = nullptr) const noexcept;

 private:
  DescriptorHandle handle_{};
  EventResetMode reset_mode_{EventResetMode::ManualReset};
};

static_assert(Event::is_valid_user_signal_mask(SignalMask{WaitSignal::Readable}));
static_assert(Event::is_valid_user_signal_mask(SignalMask{WaitSignal::Signaled} |
                                               SignalMask{WaitSignal::User3}));
static_assert(!Event::is_valid_user_signal_mask(SignalMask{WaitSignal::RadioPacketReady}));

}  // namespace gbx::api::system
