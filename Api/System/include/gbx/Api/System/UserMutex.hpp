/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSystem
 * File:   UserMutex.hpp
 *
 * Layer 2 process, thread, clock, event loop, and shared-memory API header for user mutex.
 * Primary types: UserConditionVariable, FutexScope, MutexPriorityProtocol, UserMutex.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <utility>

#include "gbx/Api/System/Thread.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::system {

class UserConditionVariable;

// Scope and priority-inheritance behavior for futex-backed user-space synchronization objects.
enum class FutexScope : std::uint8_t {
  ProcessPrivate = 0,            // Fast virtual-address hash inside the calling process
  SharedMemoryCrossProcess = 1,  // Physical-frame key inside a mapped SharedMemory region
};

enum class MutexPriorityProtocol : std::uint8_t {
  Standard = 0,
  PriorityInheritance = 1,  // Boosts lock owner via `GbxFutexWaitParams::owner_thread_hint`
};

// Zero-syscall uncontended user-space mutex backed by an owner-TID-encoded 32-bit futex word.
//
// Atomic futex word layout (compatible with `GbxFutexWaitParams::owner_thread_hint` & PI futex):
//   - `0x00000000` (`kUnlocked`)         : Unlocked
//   - `bits [30:0]` (`kOwnerThreadIdMask`): Owning `ThreadId` stored on fast-path acquisition so
//                                          contending threads know the exact `owner_thread_hint`
//                                          for `GBX_FUTEX_FLAG_PRIORITY_INHERIT`
//   - `bit  [31]`   (`kWaitersBit`)      : Set when >= 1 thread is sleeping in `FutexTable`
class UserMutex {
 public:
  static constexpr std::uint32_t kUnlocked = 0U;
  static constexpr std::uint32_t kWaitersBit = 0x80000000U;
  static constexpr std::uint32_t kOwnerThreadIdMask = 0x7FFFFFFFU;
  static constexpr std::uint32_t kFallbackOwnerToken = 0x7FFFFFFFU;

  constexpr explicit UserMutex(
      FutexScope scope = FutexScope::ProcessPrivate,
      MutexPriorityProtocol priority_protocol = MutexPriorityProtocol::Standard) noexcept
      : scope_(scope), priority_protocol_(priority_protocol) {}

  UserMutex(const UserMutex&) = delete;
  UserMutex& operator=(const UserMutex&) = delete;
  UserMutex(UserMutex&&) = delete;
  UserMutex& operator=(UserMutex&&) = delete;

  [[nodiscard]] static constexpr std::uint32_t encode_owner_token(ThreadId tid) noexcept {
    const std::uint32_t masked = tid.raw() & kOwnerThreadIdMask;
    return (masked != 0U) ? masked : kFallbackOwnerToken;
  }

  // Fast inline zero-syscall uncontended lock attempt recording the caller's `ThreadId`.
  [[nodiscard]] bool try_lock() noexcept {
    const std::uint32_t self_token = caller_owner_token();
    std::uint32_t expected = kUnlocked;
    return state_.compare_exchange_strong(expected, self_token,
                                          std::memory_order_acquire,
                                          std::memory_order_relaxed);
  }

  // Acquires the mutex without a syscall when uncontended; traps to kernel futex wait on contention
  // passing `(state & kOwnerThreadIdMask)` as `GbxFutexWaitParams::owner_thread_hint` for PI boost.
  void lock() noexcept {
    const std::uint32_t self_token = caller_owner_token();
    std::uint32_t expected = kUnlocked;
    if (state_.compare_exchange_strong(expected, self_token,
                                       std::memory_order_acquire,
                                       std::memory_order_relaxed)) {
      return;
    }
    (void)lock_contended_slow(self_token, foundation::Deadline::infinite());
  }

  [[nodiscard]] foundation::Status try_lock_until(foundation::Deadline deadline) noexcept {
    const std::uint32_t self_token = caller_owner_token();
    std::uint32_t expected = kUnlocked;
    if (state_.compare_exchange_strong(expected, self_token,
                                       std::memory_order_acquire,
                                       std::memory_order_relaxed)) {
      return foundation::Status::ok();
    }
    if ((expected & kOwnerThreadIdMask) == self_token) {
      return foundation::StatusCode::DeadlockDetected;
    }
    if (deadline == foundation::Deadline::immediate()) {
      return foundation::StatusCode::WouldBlock;
    }
    return lock_contended_slow(self_token, deadline);
  }

  [[nodiscard]] bool is_locked_relaxed() const noexcept {
    return state_.load(std::memory_order_relaxed) != kUnlocked;
  }

  [[nodiscard]] bool has_contended_waiters_relaxed() const noexcept {
    return (state_.load(std::memory_order_relaxed) & kWaitersBit) != 0U;
  }

  [[nodiscard]] ThreadId owner_thread_relaxed() const noexcept {
    const std::uint32_t raw_owner = state_.load(std::memory_order_relaxed) & kOwnerThreadIdMask;
    if (raw_owner == 0U || raw_owner == kFallbackOwnerToken) {
      return ThreadId::invalid();
    }
    return ThreadId{raw_owner};
  }

  [[nodiscard]] bool is_owned_by_current_thread() const noexcept {
    return (state_.load(std::memory_order_relaxed) & kOwnerThreadIdMask) == caller_owner_token();
  }

  // Releases the mutex without a syscall when uncontended (`kWaitersBit == 0`); wakes a contended
  // futex waiter and releases any active Priority Inheritance boost in the slow path.
  void unlock() noexcept {
    const std::uint32_t self_token = caller_owner_token();
    std::uint32_t expected = self_token;
    if (state_.compare_exchange_strong(expected, kUnlocked,
                                       std::memory_order_release,
                                       std::memory_order_relaxed)) {
      return;
    }
    unlock_contended_slow(self_token);
  }

  [[nodiscard]] constexpr FutexScope scope() const noexcept { return scope_; }
  [[nodiscard]] constexpr MutexPriorityProtocol priority_protocol() const noexcept {
    return priority_protocol_;
  }

  [[nodiscard]] const std::uint32_t* raw_futex_address() const noexcept {
    return reinterpret_cast<const std::uint32_t*>(&state_);
  }

 private:
  friend class UserConditionVariable;

  [[nodiscard]] static std::uint32_t caller_owner_token() noexcept {
    return encode_owner_token(CurrentThread::id());
  }

  [[nodiscard]] foundation::Status lock_contended_slow(
      std::uint32_t caller_token, foundation::Deadline deadline) noexcept;

  void unlock_contended_slow(std::uint32_t caller_token) noexcept;

  // Preserves the current owner's `ThreadId` in bits `[30:0]` while marking `kWaitersBit` after
  // `UserConditionVariable::notify_all` requeues waiters onto this mutex.
  void mark_contended_after_requeue() noexcept {
    (void)state_.fetch_or(kWaitersBit, std::memory_order_relaxed);
  }

  alignas(4) std::atomic<std::uint32_t> state_{kUnlocked};
  FutexScope scope_{FutexScope::ProcessPrivate};
  MutexPriorityProtocol priority_protocol_{MutexPriorityProtocol::Standard};
};

struct AdoptUserLockTag {
  explicit constexpr AdoptUserLockTag() noexcept = default;
};
inline constexpr AdoptUserLockTag kAdoptUserLock{};

struct DeferUserLockTag {
  explicit constexpr DeferUserLockTag() noexcept = default;
};
inline constexpr DeferUserLockTag kDeferUserLock{};

// Non-movable lexical RAII lock guard for `UserMutex`.
class ScopedUserLock {
 public:
  explicit ScopedUserLock(UserMutex& target_mutex) noexcept : mutex_(target_mutex) {
    mutex_.lock();
  }

  ScopedUserLock(UserMutex& target_mutex, AdoptUserLockTag) noexcept : mutex_(target_mutex) {}

  ScopedUserLock(const ScopedUserLock&) = delete;
  ScopedUserLock& operator=(const ScopedUserLock&) = delete;
  ScopedUserLock(ScopedUserLock&&) = delete;
  ScopedUserLock& operator=(ScopedUserLock&&) = delete;

  ~ScopedUserLock() noexcept { mutex_.unlock(); }

  [[nodiscard]] UserMutex& mutex() noexcept { return mutex_; }

 private:
  UserMutex& mutex_;
};

// Move-only flexible RAII lock guard supporting deferred, try, and timed locking.
class UniqueUserLock {
 public:
  constexpr UniqueUserLock() noexcept = default;

  explicit UniqueUserLock(UserMutex& target_mutex) noexcept
      : mutex_(&target_mutex), owns_(true) {
    mutex_->lock();
  }

  constexpr UniqueUserLock(UserMutex& target_mutex, DeferUserLockTag) noexcept
      : mutex_(&target_mutex), owns_(false) {}

  constexpr UniqueUserLock(UserMutex& target_mutex, AdoptUserLockTag) noexcept
      : mutex_(&target_mutex), owns_(true) {}

  UniqueUserLock(const UniqueUserLock&) = delete;
  UniqueUserLock& operator=(const UniqueUserLock&) = delete;

  UniqueUserLock(UniqueUserLock&& other) noexcept
      : mutex_(std::exchange(other.mutex_, nullptr)),
        owns_(std::exchange(other.owns_, false)) {}

  UniqueUserLock& operator=(UniqueUserLock&& other) noexcept {
    if (this != &other) {
      if (owns_ && mutex_ != nullptr) {
        mutex_->unlock();
      }
      mutex_ = std::exchange(other.mutex_, nullptr);
      owns_ = std::exchange(other.owns_, false);
    }
    return *this;
  }

  ~UniqueUserLock() noexcept {
    if (owns_ && mutex_ != nullptr) {
      mutex_->unlock();
    }
  }

  void lock() noexcept {
    if (mutex_ != nullptr && !owns_) {
      mutex_->lock();
      owns_ = true;
    }
  }

  [[nodiscard]] bool try_lock() noexcept {
    if (mutex_ != nullptr && !owns_) {
      owns_ = mutex_->try_lock();
      return owns_;
    }
    return false;
  }

  [[nodiscard]] foundation::Status try_lock_until(foundation::Deadline deadline) noexcept {
    if (mutex_ == nullptr || owns_) {
      return foundation::StatusCode::InvalidState;
    }
    const foundation::Status st = mutex_->try_lock_until(deadline);
    if (st.is_ok()) {
      owns_ = true;
    }
    return st;
  }

  void unlock() noexcept {
    if (owns_ && mutex_ != nullptr) {
      mutex_->unlock();
      owns_ = false;
    }
  }

  [[nodiscard]] constexpr bool owns_lock() const noexcept { return owns_; }
  [[nodiscard]] constexpr explicit operator bool() const noexcept { return owns_; }
  [[nodiscard]] constexpr UserMutex* mutex() const noexcept { return mutex_; }

 private:
  UserMutex* mutex_{nullptr};
  bool owns_{false};
};

static_assert((UserMutex::kWaitersBit & UserMutex::kOwnerThreadIdMask) == 0U);
static_assert(UserMutex::encode_owner_token(ThreadId{42U}) == 42U);
static_assert(UserMutex::encode_owner_token(ThreadId::invalid()) == UserMutex::kFallbackOwnerToken);

}  // namespace gbx::api::system
