/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Process Management)
 * Module: GbxKernelProcess
 * File:   TimerObject.hpp
 *
 * Tickless TimerObject and intrusive TimerQueue supporting slack coalescing,
 * periodic re-arming, overrun tracking, and RTC Light Sleep wakeup filtering.
 * All queue operations are interrupt-safe with zero dynamic allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>

#include "gbx/Kernel/Abi/Core/Timer.h"
#include "gbx/Foundation/IntrusiveList.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Kernel/ProcessManagement/KernelObject.hpp"

namespace gbx::kernel::process {

struct ActiveTimerListTag {};

/// Kernel TimerObject supporting slack coalescing, periodic re-arming, overrun tracking, and
/// Light Sleep RTC wakeup. Asserts GBX_SIGNAL_EXPIRED on its KernelObject base so WaitSets wake.
class TimerObject final : public KernelObject,
                          public foundation::IntrusiveListNode<ActiveTimerListTag> {
 public:
  TimerObject(GbxKernelObjectId object_id, const GbxTimerCreateOptions& options) noexcept
      : KernelObject(object_id, GBX_OBJ_TIMER), options_(options) {}

  [[nodiscard]] foundation::Status arm(const GbxTimerArmParams& params) noexcept;
  void cancel() noexcept;
  void on_expired(foundation::MonotonicTime now) noexcept;

  /// Atomically consumes accumulated expiration overruns and clears GBX_SIGNAL_EXPIRED.
  [[nodiscard]] std::uint32_t acknowledge_expiration() noexcept {
    foundation::ScopedInterruptLock guard(timer_lock_);
    const std::uint32_t count = overrun_count_;
    overrun_count_ = 0;
    update_signals(GBX_SIGNAL_EXPIRED, GBX_SIGNAL_NONE);
    return count;
  }

  [[nodiscard]] bool is_armed() const noexcept {
    foundation::ScopedInterruptLock guard(timer_lock_);
    return armed_;
  }
  [[nodiscard]] bool is_periodic() const noexcept {
    return (options_.flags & GBX_TIMER_FLAG_PERIODIC) != 0U;
  }
  [[nodiscard]] bool wakes_from_sleep() const noexcept {
    return (options_.flags & GBX_TIMER_FLAG_WAKE_FROM_SLEEP) != 0U;
  }
  [[nodiscard]] GbxClockId clock_id() const noexcept { return options_.clock_id; }
  [[nodiscard]] GbxTimerSlackPolicy slack_policy() const noexcept { return options_.slack_policy; }
  [[nodiscard]] std::uint64_t period_ns() const noexcept {
    foundation::ScopedInterruptLock guard(timer_lock_);
    return arm_params_.period_ns;
  }
  [[nodiscard]] std::uint32_t overrun_count() const noexcept {
    foundation::ScopedInterruptLock guard(timer_lock_);
    return overrun_count_;
  }
  [[nodiscard]] foundation::Deadline coalesced_deadline() const noexcept {
    foundation::ScopedInterruptLock guard(timer_lock_);
    return deadline_;
  }
  [[nodiscard]] foundation::Duration remaining_duration(foundation::MonotonicTime now) const
      noexcept {
    foundation::ScopedInterruptLock guard(timer_lock_);
    if (!armed_ || deadline_.is_expired(now)) {
      return foundation::Duration::zero();
    }
    if (deadline_.is_infinite()) {
      return foundation::Duration::infinite();
    }
    return foundation::MonotonicTime{deadline_.absolute_nanoseconds()} - now;
  }

  void destroy_self() noexcept override;

 private:
  mutable foundation::InterruptSafeSpinLock timer_lock_{};
  GbxTimerCreateOptions options_{};
  GbxTimerArmParams arm_params_{};
  foundation::Deadline deadline_{foundation::Deadline::infinite()};
  std::uint32_t overrun_count_{0};
  bool armed_{false};
};

/// Tickless kernel timer queue coordinating slack-coalesced TimerObjects and RTC Light Sleep wakeups.
class TimerQueue {
 public:
  constexpr TimerQueue() noexcept = default;
  TimerQueue(const TimerQueue&) = delete;
  TimerQueue& operator=(const TimerQueue&) = delete;

  void enroll(TimerObject& timer) noexcept;
  void remove(TimerObject& timer) noexcept;

  /// Fires all timers expired at `now` and returns the earliest remaining deadline.
  [[nodiscard]] foundation::Deadline advance(foundation::MonotonicTime now) noexcept;

  /// Queries earliest wakeup deadline; when `wake_from_sleep_only` is true, considers only timers
  /// flagged with GBX_TIMER_FLAG_WAKE_FROM_SLEEP for RTC Light Sleep programming.
  [[nodiscard]] foundation::Deadline earliest_deadline(
      bool wake_from_sleep_only = false) const noexcept;

  [[nodiscard]] std::size_t active_timer_count() const noexcept {
    foundation::ScopedInterruptLock guard(lock_);
    return active_timers_.size();
  }

 private:
  mutable foundation::InterruptSafeSpinLock lock_{};
  foundation::IntrusiveList<TimerObject, ActiveTimerListTag> active_timers_{};
};

}  // namespace gbx::kernel::process
