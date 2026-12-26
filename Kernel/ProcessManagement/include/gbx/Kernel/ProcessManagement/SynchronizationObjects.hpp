/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Process Management)
 * Module: GbxKernelProcess
 * File:   SynchronizationObjects.hpp
 *
 * WaitSet-compatible kernel synchronization primitives: EventObject, linked
 * EventPairObject, counting SemaphoreObject, and ISR-safe InterruptObject.
 * All signaling paths are allocation-free and safe under InterruptSafeSpinLock.
 */

#pragma once

#include <cstdint>

#include "gbx/Kernel/Abi/Core/Event.h"
#include "gbx/Kernel/Abi/Core/Interrupt.h"
#include "gbx/Kernel/Abi/Core/Semaphore.h"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Kernel/ProcessManagement/KernelObject.hpp"
#include "gbx/Kernel/ProcessManagement/Scheduler.hpp"
#include "gbx/Kernel/ProcessManagement/Thread.hpp"

namespace gbx::kernel::process {

/// WaitSet-compatible Event object (manual-reset or auto-reset).
class EventObject final : public KernelObject {
 public:
  EventObject(GbxKernelObjectId object_id, GbxEventFlags flags) noexcept
      : KernelObject(object_id, GBX_OBJ_EVENT), flags_(flags) {
    if ((flags_ & GBX_EVENT_INITIAL_SIGNALED) != 0U) {
      update_signals(GBX_SIGNAL_NONE, GBX_SIGNAL_READABLE);
    }
  }

  void signal() noexcept { update_signals(GBX_SIGNAL_NONE, GBX_SIGNAL_READABLE); }
  void reset() noexcept { update_signals(GBX_SIGNAL_READABLE, GBX_SIGNAL_NONE); }

  [[nodiscard]] foundation::Status update_user_signals(GbxSignalMask clear_mask,
                                                       GbxSignalMask set_mask) noexcept {
    static constexpr GbxSignalMask kAllowedUserMask =
        GBX_SIGNAL_READABLE | GBX_SIGNAL_USER_0 | GBX_SIGNAL_USER_1 | GBX_SIGNAL_USER_2 |
        GBX_SIGNAL_USER_3;
    if (((clear_mask | set_mask) & ~kAllowedUserMask) != 0U) {
      return foundation::StatusCode::InvalidArgument;
    }
    update_signals(clear_mask, set_mask);
    return foundation::Status::ok();
  }

  [[nodiscard]] bool is_signaled() const noexcept {
    return (active_signals() & GBX_SIGNAL_READABLE) != 0U;
  }
  [[nodiscard]] bool is_auto_reset() const noexcept {
    return (flags_ & GBX_EVENT_AUTO_RESET) != 0U;
  }
  void destroy_self() noexcept override;

 private:
  GbxEventFlags flags_{GBX_EVENT_MANUAL_RESET};
};

/// Mutually linked peer token. When either endpoint closes or faults, the surviving peer
/// immediately observes GBX_SIGNAL_PEER_CLOSED in its WaitSet.
class EventPairObject final : public KernelObject {
 public:
  explicit EventPairObject(GbxKernelObjectId object_id) noexcept
      : KernelObject(object_id, GBX_OBJ_EVENT_PAIR) {}

  static void link_peers(EventPairObject& first, EventPairObject& second) noexcept;
  [[nodiscard]] foundation::Status signal_self(GbxSignalMask clear_mask,
                                               GbxSignalMask set_mask) noexcept;
  [[nodiscard]] foundation::Status signal_peer(GbxSignalMask clear_mask,
                                               GbxSignalMask set_mask) noexcept;
  [[nodiscard]] bool is_peer_closed() const noexcept {
    return (active_signals() & GBX_SIGNAL_PEER_CLOSED) != 0U;
  }
  void on_handle_closed_all() noexcept;
  void destroy_self() noexcept override;

 private:
  mutable foundation::SpinLock peer_lock_{};
  EventPairObject* peer_{nullptr};
};

/// Counting semaphore usable both directly and via WaitSet (asserts GBX_SIGNAL_READABLE while count > 0).
class SemaphoreObject final : public KernelObject {
 public:
  SemaphoreObject(GbxKernelObjectId object_id, std::uint32_t initial_count,
                  std::uint32_t maximum_count) noexcept
      : KernelObject(object_id, GBX_OBJ_SEMAPHORE),
        count_(initial_count),
        max_count_(maximum_count > 0 ? maximum_count : 1) {
    if (count_ > 0) {
      update_signals(GBX_SIGNAL_NONE, GBX_SIGNAL_READABLE);
    }
  }

  [[nodiscard]] foundation::Status post(Scheduler& scheduler,
                                        std::uint32_t release_count = 1) noexcept;
  [[nodiscard]] foundation::Status try_wait() noexcept;
  [[nodiscard]] foundation::Status wait(Thread& caller, Scheduler& scheduler,
                                        foundation::Deadline deadline) noexcept;
  void cancel_all_waiters(Scheduler& scheduler) noexcept;

  [[nodiscard]] std::uint32_t current_count() const noexcept {
    foundation::ScopedInterruptLock guard(lock_);
    return count_;
  }
  [[nodiscard]] std::uint32_t max_count() const noexcept { return max_count_; }
  void destroy_self() noexcept override;

 private:
  mutable foundation::InterruptSafeSpinLock lock_{};
  std::uint32_t count_{0};
  std::uint32_t max_count_{1};
  foundation::IntrusiveList<Thread, WaitQueueListTag> waiters_{};
};

/// Kernel InterruptObject allowing authorized World1 device servers holding interrupt-bind rights
/// to receive hardware IRQ notifications via WaitSet (asserts GBX_SIGNAL_READABLE on IRQ edge).
class InterruptObject final : public KernelObject {
 public:
  InterruptObject(GbxKernelObjectId object_id, const GbxInterruptCreateOptions& options) noexcept
      : KernelObject(object_id, GBX_OBJ_INTERRUPT), options_(options) {}

  /// Invoked from World0 top-half ISR in O(1) with zero allocation.
  void notify_from_isr(foundation::MonotonicTime timestamp) noexcept;
  [[nodiscard]] foundation::Status trigger_virtual(foundation::MonotonicTime timestamp) noexcept;
  [[nodiscard]] foundation::Status acknowledge() noexcept;
  void unbind_and_destroy() noexcept;

  [[nodiscard]] std::uint32_t hardware_irq_number() const noexcept {
    return options_.hardware_irq_number;
  }
  [[nodiscard]] bool wakes_from_sleep() const noexcept {
    return (options_.flags & GBX_IRQ_FLAG_WAKE_FROM_SLEEP) != 0U;
  }
  [[nodiscard]] std::uint32_t pending_triggers() const noexcept {
    foundation::ScopedInterruptLock guard(irq_lock_);
    return pending_triggers_;
  }
  [[nodiscard]] foundation::MonotonicTime last_trigger_time() const noexcept {
    foundation::ScopedInterruptLock guard(irq_lock_);
    return last_trigger_time_;
  }
  [[nodiscard]] bool is_destroyed() const noexcept {
    foundation::ScopedInterruptLock guard(irq_lock_);
    return destroyed_;
  }
  void destroy_self() noexcept override;

 private:
  mutable foundation::InterruptSafeSpinLock irq_lock_{};
  GbxInterruptCreateOptions options_{};
  foundation::MonotonicTime last_trigger_time_{};
  std::uint32_t pending_triggers_{0};
  bool destroyed_{false};
};

}  // namespace gbx::kernel::process
