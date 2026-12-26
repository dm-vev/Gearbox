/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSystem
 * File:   UserConditionVariable.hpp
 *
 * Layer 2 process, thread, clock, event loop, and shared-memory API header for user condition variable.
 * Primary types: UserConditionVariable.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <atomic>
#include <cstdint>

#include "gbx/Api/System/UserMutex.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::system {

// User-space condition variable backed by an atomic sequence futex word and active-waiter counter.
//
// `notify_one()` and `notify_all()` execute zero syscalls when no threads are waiting, using
// `std::memory_order_seq_cst` RMW + StoreLoad barrier ordering against `wait_on_mutex` to prevent
// StoreLoad reordering and lost wakeups across weakly-ordered dual-core SMP architectures.
// `notify_all(requeue_target)` uses `GBX_SYSCALL_FUTEX_REQUEUE` onto `requeue_target` to prevent
// thundering-herd context-switch storms.
class UserConditionVariable {
 public:
  static constexpr std::uint32_t kWakeAllCount = 0x7FFFFFFFU;

  constexpr explicit UserConditionVariable(
      FutexScope scope = FutexScope::ProcessPrivate) noexcept
      : scope_(scope) {}

  UserConditionVariable(const UserConditionVariable&) = delete;
  UserConditionVariable& operator=(const UserConditionVariable&) = delete;
  UserConditionVariable(UserConditionVariable&&) = delete;
  UserConditionVariable& operator=(UserConditionVariable&&) = delete;

  // Wakes a single thread waiting on this condition variable (zero syscall if no waiters exist).
  void notify_one() noexcept {
    (void)sequence_.fetch_add(1U, std::memory_order_seq_cst);
    std::atomic_thread_fence(std::memory_order_seq_cst);
    if (active_waiters_.load(std::memory_order_seq_cst) > 0U) {
      wake_waiters(1U, nullptr);
    }
  }

  // Wakes all waiting threads, optionally requeueing remaining threads onto `requeue_target`.
  void notify_all(UserMutex* requeue_target = nullptr) noexcept {
    (void)sequence_.fetch_add(1U, std::memory_order_seq_cst);
    std::atomic_thread_fence(std::memory_order_seq_cst);
    if (active_waiters_.load(std::memory_order_seq_cst) > 0U) {
      wake_waiters(kWakeAllCount, requeue_target);
    }
  }

  // Atomically releases `held_lock`, sleeps on the futex sequence word up to `deadline`,
  // and re-acquires `held_lock` before returning.
  [[nodiscard]] foundation::Status wait(
      ScopedUserLock& held_lock,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    return wait_on_mutex(held_lock.mutex(), deadline);
  }

  [[nodiscard]] foundation::Status wait(
      UniqueUserLock& held_lock,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    if (!held_lock.owns_lock() || held_lock.mutex() == nullptr) {
      return foundation::StatusCode::InvalidState;
    }
    return wait_on_mutex(*held_lock.mutex(), deadline);
  }

  template <typename Predicate>
  [[nodiscard]] foundation::Status wait_for_predicate(
      ScopedUserLock& held_lock, Predicate&& predicate,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    while (!predicate()) {
      const foundation::Status st = wait(held_lock, deadline);
      if (!st.is_ok()) {
        return predicate() ? foundation::Status::ok() : st;
      }
    }
    return foundation::Status::ok();
  }

  template <typename Predicate>
  [[nodiscard]] foundation::Status wait_for_predicate(
      UniqueUserLock& held_lock, Predicate&& predicate,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    if (!held_lock.owns_lock() || held_lock.mutex() == nullptr) {
      return foundation::StatusCode::InvalidState;
    }
    while (!predicate()) {
      const foundation::Status st = wait(held_lock, deadline);
      if (!st.is_ok()) {
        return predicate() ? foundation::Status::ok() : st;
      }
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] constexpr FutexScope scope() const noexcept { return scope_; }

  [[nodiscard]] std::uint32_t approximate_waiter_count() const noexcept {
    return active_waiters_.load(std::memory_order_relaxed);
  }

  [[nodiscard]] std::uint32_t sequence_relaxed() const noexcept {
    return sequence_.load(std::memory_order_relaxed);
  }

 private:
  [[nodiscard]] foundation::Status wait_on_mutex(UserMutex& associated_mutex,
                                                 foundation::Deadline deadline) noexcept;
  void wake_waiters(std::uint32_t max_to_wake, UserMutex* requeue_target) noexcept;

  alignas(4) std::atomic<std::uint32_t> sequence_{0U};
  std::atomic<std::uint32_t> active_waiters_{0U};
  FutexScope scope_{FutexScope::ProcessPrivate};
};

}  // namespace gbx::api::system
