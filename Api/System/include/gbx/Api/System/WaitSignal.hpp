/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSystem
 * File:   WaitSignal.hpp
 *
 * Layer 2 process, thread, clock, event loop, and shared-memory API header for wait signal.
 * Primary types: WaitSignal, SignalMask, WaitTriggerMode, ReadyEvent.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>
#include <type_traits>

#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::system {

// Unified readiness and lifecycle signal flags observed via WaitSet across heterogeneous
// kernel objects (Channels, Ports, OpenFiles, Timers, Events, EventPairs, Semaphores,
// Processes, Threads, Interrupts, Display VSync/Frame notifications, Radio packets,
// and MemoryPressure monitors).
//
// Bit assignments match frozen `GbxSignalMask` in `Kernel/Abi/Core/WaitSet.h` 1-to-1.
enum class WaitSignal : std::uint32_t {
  None = 0U,
  Readable = (1U << 0),                // GBX_SIGNAL_READABLE (also asserted by Event/Semaphore/Interrupt)
  Writable = (1U << 1),                // GBX_SIGNAL_WRITABLE
  PeerClosed = (1U << 2),              // GBX_SIGNAL_PEER_CLOSED
  Error = (1U << 3),                   // GBX_SIGNAL_ERROR
  TimerExpired = (1U << 4),            // GBX_SIGNAL_EXPIRED
  ChildExited = (1U << 5),             // GBX_SIGNAL_TERMINATED
  SuspendRequested = (1U << 6),        // GBX_SIGNAL_SUSPEND_REQUESTED
  MemoryPressureLow = (1U << 7),       // GBX_SIGNAL_MEMORY_PRESSURE_LOW
  MemoryPressureCritical = (1U << 8),  // GBX_SIGNAL_MEMORY_PRESSURE_CRITICAL
  FrameComplete = (1U << 9),           // GBX_SIGNAL_FRAME_COMPLETE
  RadioPacketReady = (1U << 10),       // GBX_SIGNAL_RADIO_PACKET_READY
  User0 = (1U << 24),                  // GBX_SIGNAL_USER_0
  User1 = (1U << 25),                  // GBX_SIGNAL_USER_1
  User2 = (1U << 26),                  // GBX_SIGNAL_USER_2
  User3 = (1U << 27),                  // GBX_SIGNAL_USER_3

  // Semantic aliases matching frozen Kernel object signaling rules:
  // `EventObject`, `EventPairObject`, `SemaphoreObject`, and `InterruptObject` assert
  // `GBX_SIGNAL_READABLE` (`1U << 0`) when signaled/triggered, and `EventObject::update_user_signals`
  // permits strictly `GBX_SIGNAL_READABLE | GBX_SIGNAL_USER_0..3`.
  Signaled = Readable,
  InterruptPending = Readable,
  Expired = TimerExpired,
  Terminated = ChildExited,
};

using SignalFlag = WaitSignal;

// Typed readiness bitmask supporting both `WaitSignal::Readable` and `SignalMask::Readable`.
class SignalMask : public foundation::Flags<WaitSignal> {
 public:
  using Base = foundation::Flags<WaitSignal>;
  using Base::Base;

  constexpr SignalMask() noexcept = default;
  constexpr SignalMask(Base base_flags) noexcept : Base(base_flags) {}

  static constexpr WaitSignal None = WaitSignal::None;
  static constexpr WaitSignal Readable = WaitSignal::Readable;
  static constexpr WaitSignal Writable = WaitSignal::Writable;
  static constexpr WaitSignal PeerClosed = WaitSignal::PeerClosed;
  static constexpr WaitSignal Error = WaitSignal::Error;
  static constexpr WaitSignal TimerExpired = WaitSignal::TimerExpired;
  static constexpr WaitSignal ChildExited = WaitSignal::ChildExited;
  static constexpr WaitSignal SuspendRequested = WaitSignal::SuspendRequested;
  static constexpr WaitSignal MemoryPressureLow = WaitSignal::MemoryPressureLow;
  static constexpr WaitSignal MemoryPressureCritical = WaitSignal::MemoryPressureCritical;
  static constexpr WaitSignal FrameComplete = WaitSignal::FrameComplete;
  static constexpr WaitSignal RadioPacketReady = WaitSignal::RadioPacketReady;
  static constexpr WaitSignal User0 = WaitSignal::User0;
  static constexpr WaitSignal User1 = WaitSignal::User1;
  static constexpr WaitSignal User2 = WaitSignal::User2;
  static constexpr WaitSignal User3 = WaitSignal::User3;

  static constexpr WaitSignal Signaled = WaitSignal::Signaled;
  static constexpr WaitSignal InterruptPending = WaitSignal::InterruptPending;
  static constexpr WaitSignal Expired = WaitSignal::Expired;
  static constexpr WaitSignal Terminated = WaitSignal::Terminated;

  [[nodiscard]] static constexpr SignalMask channel_readable_or_closed() noexcept {
    return SignalMask{WaitSignal::Readable} | SignalMask{WaitSignal::PeerClosed} |
           SignalMask{WaitSignal::Error};
  }

  [[nodiscard]] static constexpr SignalMask memory_pressure_any() noexcept {
    return SignalMask{WaitSignal::MemoryPressureLow} |
           SignalMask{WaitSignal::MemoryPressureCritical};
  }

  // Exact bitmask permitted by `EventObject::update_user_signals` / `GBX_SYSCALL_OBJECT_SIGNAL`.
  [[nodiscard]] static constexpr SignalMask allowed_user_event_signals() noexcept {
    return SignalMask{WaitSignal::Readable} | SignalMask{WaitSignal::User0} |
           SignalMask{WaitSignal::User1} | SignalMask{WaitSignal::User2} |
           SignalMask{WaitSignal::User3};
  }

  [[nodiscard]] static constexpr SignalMask user_signals_only() noexcept {
    return SignalMask{WaitSignal::User0} | SignalMask{WaitSignal::User1} |
           SignalMask{WaitSignal::User2} | SignalMask{WaitSignal::User3};
  }

  [[nodiscard]] constexpr SignalMask operator|(SignalMask rhs) const noexcept {
    return SignalMask{static_cast<Base>(*this) | static_cast<Base>(rhs)};
  }

  [[nodiscard]] constexpr SignalMask operator&(SignalMask rhs) const noexcept {
    return SignalMask{static_cast<Base>(*this) & static_cast<Base>(rhs)};
  }

  [[nodiscard]] constexpr SignalMask operator~() const noexcept {
    return SignalMask{~static_cast<Base>(*this)};
  }

  constexpr SignalMask& operator|=(SignalMask rhs) noexcept {
    static_cast<Base&>(*this) |= static_cast<Base>(rhs);
    return *this;
  }

  constexpr SignalMask& operator&=(SignalMask rhs) noexcept {
    static_cast<Base&>(*this) &= static_cast<Base>(rhs);
    return *this;
  }

  [[nodiscard]] constexpr bool operator==(const SignalMask&) const noexcept = default;
};

[[nodiscard]] constexpr SignalMask operator|(WaitSignal lhs, WaitSignal rhs) noexcept {
  return SignalMask{lhs} | SignalMask{rhs};
}

[[nodiscard]] constexpr SignalMask operator|(SignalMask lhs, WaitSignal rhs) noexcept {
  return lhs | SignalMask{rhs};
}

[[nodiscard]] constexpr SignalMask operator|(WaitSignal lhs, SignalMask rhs) noexcept {
  return SignalMask{lhs} | rhs;
}

// Determines how a registered WaitSet observer fires when watched signals become asserted.
// Encodings match `GbxWaitFlags` (`GBX_WAIT_FLAG_ONESHOT = 1<<0`, `GBX_WAIT_FLAG_EDGE_TRIGGERED = 1<<1`).
enum class WaitTriggerMode : std::uint8_t {
  Level = 0U,                        // Fires continuously while any watched signal bit remains asserted
  OneShot = (1U << 0),               // Disarms registration after delivering a single ReadyEvent
  Edge = (1U << 1),                  // Fires only on 0 -> 1 transitions of watched signal bits
  EdgeOneShot = (1U << 0) | (1U << 1),  // Edge-triggered single delivery for lock-free continuations
};

// Fixed 32-byte readiness or non-blocking pulse delivery packet dequeued from a WaitSet.
// Layout matches frozen `GbxWaitEvent` (`Kernel/Abi/Core/WaitSet.h`) across 32-bit Xtensa & 64-bit Host.
struct ReadyEvent {
  BorrowedHandle handle{};
  SignalMask observed_signals{};
  ObjectKind source_kind{ObjectKind::None};
  std::uint16_t pulse_code{0};
  std::uint32_t pulse_value{0};
  std::uint64_t registration_key{0};
  foundation::MonotonicTime observed_at{};

  [[nodiscard]] constexpr bool is_pulse() const noexcept { return pulse_code != 0U; }

  [[nodiscard]] constexpr bool is_readable() const noexcept {
    return observed_signals.has(WaitSignal::Readable);
  }

  [[nodiscard]] constexpr bool is_writable() const noexcept {
    return observed_signals.has(WaitSignal::Writable);
  }

  [[nodiscard]] constexpr bool is_peer_closed() const noexcept {
    return observed_signals.has(WaitSignal::PeerClosed);
  }

  [[nodiscard]] constexpr bool is_signaled() const noexcept {
    return observed_signals.has(WaitSignal::Readable);
  }

  [[nodiscard]] constexpr bool is_timer_expired() const noexcept {
    return observed_signals.has(WaitSignal::TimerExpired);
  }

  [[nodiscard]] constexpr bool is_child_exited() const noexcept {
    return observed_signals.has(WaitSignal::ChildExited);
  }

  [[nodiscard]] constexpr bool is_suspend_requested() const noexcept {
    return observed_signals.has(WaitSignal::SuspendRequested);
  }

  [[nodiscard]] constexpr bool is_memory_pressure() const noexcept {
    return observed_signals.has_any(SignalMask::memory_pressure_any());
  }

  [[nodiscard]] constexpr bool is_frame_complete() const noexcept {
    return observed_signals.has(WaitSignal::FrameComplete);
  }

  [[nodiscard]] constexpr bool is_radio_packet_ready() const noexcept {
    return observed_signals.has(WaitSignal::RadioPacketReady);
  }

  [[nodiscard]] constexpr bool has_error() const noexcept {
    return observed_signals.has(WaitSignal::Error);
  }
};

static_assert(static_cast<std::uint32_t>(WaitSignal::Readable) == (1U << 0));
static_assert(static_cast<std::uint32_t>(WaitSignal::Signaled) == (1U << 0));
static_assert(static_cast<std::uint32_t>(WaitSignal::InterruptPending) == (1U << 0));
static_assert(static_cast<std::uint32_t>(WaitSignal::FrameComplete) == (1U << 9));
static_assert(static_cast<std::uint32_t>(WaitSignal::RadioPacketReady) == (1U << 10));
static_assert(SignalMask::allowed_user_event_signals().bits() == 0x0F000001U);
static_assert(sizeof(ReadyEvent) == 32U);
static_assert(std::is_trivially_copyable_v<ReadyEvent>);

}  // namespace gbx::api::system
