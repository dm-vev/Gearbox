/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSystem
 * File:   Semaphore.hpp
 *
 * Layer 2 process, thread, clock, event loop, and shared-memory API header for semaphore.
 * Primary types: EventLoop, Semaphore, ScopedSemaphorePermit.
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

// Move-only RAII kernel counting semaphore multiplexable via WaitSet (`WaitSignal::Readable`
// while count > 0) for bounded cross-thread and cross-process resource throttling.
class Semaphore {
 public:
  static constexpr std::uint32_t kDefaultMaxCount = 0x7FFFFFFFU;

  Semaphore() noexcept = default;
  explicit Semaphore(DescriptorHandle owned_handle,
                     std::uint32_t max_count = kDefaultMaxCount) noexcept
      : handle_(std::move(owned_handle)), maximum_count_(max_count) {}

  Semaphore(const Semaphore&) = delete;
  Semaphore& operator=(const Semaphore&) = delete;
  Semaphore(Semaphore&&) noexcept = default;
  Semaphore& operator=(Semaphore&&) noexcept = default;
  ~Semaphore() noexcept = default;

  [[nodiscard]] static foundation::Expected<Semaphore> create(
      std::uint32_t initial_count,
      std::uint32_t maximum_count = kDefaultMaxCount) noexcept;

  [[nodiscard]] bool is_valid() const noexcept { return handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_valid(); }
  [[nodiscard]] BorrowedHandle handle() const noexcept { return handle_.borrow(); }
  [[nodiscard]] DescriptorHandle release_handle() noexcept { return std::move(handle_); }
  [[nodiscard]] constexpr std::uint32_t maximum_count() const noexcept { return maximum_count_; }

  // Increments the semaphore counter by `release_count` and wakes up to `release_count` waiters.
  // Fails with `StatusCode::OutOfRange` if posting would exceed `maximum_count`.
  [[nodiscard]] foundation::Status post(std::uint32_t release_count = 1U) const noexcept;

  // Blocks until one permit can be decremented or `deadline` expires (`StatusCode::TimedOut`).
  [[nodiscard]] foundation::Status wait(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Non-blocking permit acquisition attempt.
  // Returns `true` if a permit was acquired, `false` if count was zero (`WouldBlock`).
  [[nodiscard]] foundation::Expected<bool> try_wait() const noexcept;

  // Non-blocking C++20 coroutine permit acquisition registered directly on `event_loop` (`-fno-rtti`).
  [[nodiscard]] coroutines::Task<foundation::Status> async_wait(
      EventLoop& event_loop,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Executor-aware C++20 coroutine permit acquisition suspending cooperatively until available.
  [[nodiscard]] coroutines::Task<foundation::Status> async_wait(
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      coroutines::IAsyncExecutor* executor = nullptr) const noexcept;

 private:
  DescriptorHandle handle_{};
  std::uint32_t maximum_count_{kDefaultMaxCount};
};

// Move-only RAII permit guard automatically posting back to `Semaphore` on scope exit.
class ScopedSemaphorePermit {
 public:
  ScopedSemaphorePermit() noexcept = default;
  explicit ScopedSemaphorePermit(const Semaphore& bound_semaphore) noexcept
      : semaphore_(&bound_semaphore) {}

  ScopedSemaphorePermit(const ScopedSemaphorePermit&) = delete;
  ScopedSemaphorePermit& operator=(const ScopedSemaphorePermit&) = delete;

  ScopedSemaphorePermit(ScopedSemaphorePermit&& other) noexcept
      : semaphore_(std::exchange(other.semaphore_, nullptr)) {}

  ScopedSemaphorePermit& operator=(ScopedSemaphorePermit&& other) noexcept {
    if (this != &other) {
      release();
      semaphore_ = std::exchange(other.semaphore_, nullptr);
    }
    return *this;
  }

  ~ScopedSemaphorePermit() noexcept { release(); }

  [[nodiscard]] static foundation::Expected<ScopedSemaphorePermit> acquire(
      const Semaphore& target,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    const foundation::Status st = target.wait(deadline);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return ScopedSemaphorePermit{target};
  }

  [[nodiscard]] constexpr bool owns_permit() const noexcept { return semaphore_ != nullptr; }
  [[nodiscard]] constexpr explicit operator bool() const noexcept { return owns_permit(); }

  void release() noexcept {
    if (semaphore_ != nullptr) {
      (void)semaphore_->post(1U);
      semaphore_ = nullptr;
    }
  }

  void detach() noexcept { semaphore_ = nullptr; }

 private:
  const Semaphore* semaphore_{nullptr};
};

}  // namespace gbx::api::system
