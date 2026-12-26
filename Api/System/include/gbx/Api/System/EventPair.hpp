/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSystem
 * File:   EventPair.hpp
 *
 * Layer 2 process, thread, clock, event loop, and shared-memory API header for event pair.
 * Primary types: EventLoop, EventPairEndpoint, EventPair.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>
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

// Move-only RAII half of a bidirectional linked kernel EventPair (`ObjectKind::EventPair`).
// Closing one endpoint automatically and unforgeably asserts `WaitSignal::PeerClosed` on its peer,
// making EventPairEndpoints ideal for cross-process session lifetime, audio ring wakeups, and
// lease cancellation tokens.
//
// User-modifiable signal bits are strictly `WaitSignal::Readable` (`WaitSignal::Signaled`, bit 0)
// and `WaitSignal::User0..User3` (bits 24..27).
class EventPairEndpoint {
 public:
  EventPairEndpoint() noexcept = default;
  explicit EventPairEndpoint(DescriptorHandle owned_handle) noexcept
      : handle_(std::move(owned_handle)) {}

  EventPairEndpoint(const EventPairEndpoint&) = delete;
  EventPairEndpoint& operator=(const EventPairEndpoint&) = delete;
  EventPairEndpoint(EventPairEndpoint&&) noexcept = default;
  EventPairEndpoint& operator=(EventPairEndpoint&&) noexcept = default;
  ~EventPairEndpoint() noexcept = default;

  [[nodiscard]] static constexpr SignalMask allowed_user_signals() noexcept {
    return SignalMask::allowed_user_event_signals();
  }

  [[nodiscard]] static constexpr bool is_valid_user_signal_mask(SignalMask mask) noexcept {
    return (mask & ~allowed_user_signals()).empty();
  }

  [[nodiscard]] bool is_valid() const noexcept { return handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_valid(); }
  [[nodiscard]] BorrowedHandle handle() const noexcept { return handle_.borrow(); }
  [[nodiscard]] DescriptorHandle release_handle() noexcept { return std::move(handle_); }

  // Signals the opposite linked peer endpoint via `GBX_SYSCALL_OBJECT_SIGNAL_PEER`.
  // Rejects bits outside `Readable | User0..User3` with `StatusCode::InvalidArgument` and returns
  // `StatusCode::PeerClosed` if the peer endpoint has already been destroyed.
  [[nodiscard]] foundation::Status signal_peer(
      SignalMask asserted_on_peer = SignalMask{WaitSignal::Readable},
      SignalMask cleared_on_peer = {}) const noexcept;

  // Modifies user-controllable signal bits (`Readable | User0..User3`) on this local endpoint.
  [[nodiscard]] foundation::Status update_local_signals(
      SignalMask cleared_locally, SignalMask asserted_locally) const noexcept;

  [[nodiscard]] foundation::Status signal_local(
      SignalMask asserted_locally = SignalMask{WaitSignal::Readable}) const noexcept {
    return update_local_signals(SignalMask{}, asserted_locally);
  }

  [[nodiscard]] foundation::Status clear_local(
      SignalMask cleared_locally = SignalMask{WaitSignal::Readable}) const noexcept {
    return update_local_signals(cleared_locally, SignalMask{});
  }

  // Non-blocking check returning `true` when the opposite peer endpoint has been closed.
  [[nodiscard]] foundation::Expected<bool> is_peer_closed() const noexcept;

  // Waits until any bit in `watched_signals` (by default `Readable | PeerClosed`) becomes active.
  [[nodiscard]] foundation::Expected<SignalMask> wait(
      SignalMask watched_signals =
          SignalMask{WaitSignal::Readable} | SignalMask{WaitSignal::PeerClosed},
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Non-blocking C++20 coroutine readiness wait registered directly on `event_loop` (`-fno-rtti`).
  [[nodiscard]] coroutines::Task<foundation::Expected<SignalMask>> async_wait(
      EventLoop& event_loop,
      SignalMask watched_signals =
          SignalMask{WaitSignal::Readable} | SignalMask{WaitSignal::PeerClosed},
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Executor-aware overload resolving the active thread `EventLoop` without RTTI.
  [[nodiscard]] coroutines::Task<foundation::Expected<SignalMask>> async_wait(
      SignalMask watched_signals =
          SignalMask{WaitSignal::Readable} | SignalMask{WaitSignal::PeerClosed},
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      coroutines::IAsyncExecutor* executor = nullptr) const noexcept;

 private:
  DescriptorHandle handle_{};
};

// Linked pair of EventPairEndpoints (`first` and `second`).
// Supports C++20 structured bindings (`auto [local_ep, remote_ep] = std::move(pair);`) so one half
// can be retained locally while the peer half is transferred over an IPC Channel.
struct EventPair {
  EventPairEndpoint first{};
  EventPairEndpoint second{};

  [[nodiscard]] static foundation::Expected<EventPair> create() noexcept;

  [[nodiscard]] bool is_valid() const noexcept { return first.is_valid() && second.is_valid(); }

  // Signals `second` from `first` (convenience wrapper when both endpoints are still held).
  [[nodiscard]] foundation::Status signal_peer(
      SignalMask asserted_signals = SignalMask{WaitSignal::Readable},
      SignalMask cleared_signals = {}) const noexcept {
    return first.signal_peer(asserted_signals, cleared_signals);
  }
};

static_assert(EventPairEndpoint::is_valid_user_signal_mask(SignalMask{WaitSignal::Readable}));
static_assert(EventPairEndpoint::is_valid_user_signal_mask(SignalMask{WaitSignal::Signaled} |
                                                           SignalMask{WaitSignal::User0}));
static_assert(!EventPairEndpoint::is_valid_user_signal_mask(SignalMask{WaitSignal::FrameComplete}));

}  // namespace gbx::api::system
