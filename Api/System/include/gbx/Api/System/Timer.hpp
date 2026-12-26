/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSystem
 * File:   Timer.hpp
 *
 * Layer 2 process, thread, clock, event loop, and shared-memory API header for timer.
 * Primary types: EventLoop, TimerSlackPolicy, TimerOption, TimerSnapshot.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>
#include <utility>

#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/WaitSignal.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::system {

class EventLoop;

// Timer coalescing slack policy allowing the tickless scheduler on ESP32-S3 to batch wakeups
// and extend Light Sleep intervals for battery longevity.
enum class TimerSlackPolicy : std::uint8_t {
  Exact = 0,           // Zero coalescing; required for audio DMA and radio TDMA slots
  CoalesceLate = 1,    // May fire in `[deadline, deadline + slack]` to merge wakeups
  CoalesceCenter = 2,  // May fire in `[deadline - slack, deadline + slack]`
};

// Bitmask options matching frozen `GbxTimerFlags` in `Kernel/Abi/Core/Timer.h`.
enum class TimerOption : std::uint32_t {
  None = 0U,                  // GBX_TIMER_FLAG_NONE
  Periodic = (1U << 0),       // GBX_TIMER_FLAG_PERIODIC
  WakeFromSleep = (1U << 1),  // GBX_TIMER_FLAG_WAKE_FROM_SLEEP (programs hardware RTC wakeup)
};

using TimerOptions = foundation::Flags<TimerOption>;

[[nodiscard]] constexpr TimerOptions operator|(TimerOption lhs, TimerOption rhs) noexcept {
  return TimerOptions{lhs} | TimerOptions{rhs};
}

struct TimerSnapshot {
  ClockKind clock_kind{ClockKind::Monotonic};
  TimerSlackPolicy slack_policy{TimerSlackPolicy::CoalesceLate};
  TimerOptions options{};
  bool is_armed{false};
  bool is_periodic{false};
  foundation::Duration remaining{foundation::Duration::zero()};
  foundation::Duration period{foundation::Duration::zero()};
  std::uint64_t pending_expirations{0};
};

// Move-only RAII kernel timer multiplexable via WaitSet (`WaitSignal::TimerExpired`).
class Timer {
 public:
  Timer() noexcept = default;
  explicit Timer(DescriptorHandle owned_handle, ClockKind clock_kind = ClockKind::Monotonic,
                 TimerSlackPolicy slack_policy = TimerSlackPolicy::CoalesceLate,
                 TimerOptions options = {}) noexcept
      : handle_(std::move(owned_handle)),
        clock_kind_(clock_kind),
        slack_policy_(slack_policy),
        options_(options) {}

  Timer(const Timer&) = delete;
  Timer& operator=(const Timer&) = delete;
  Timer(Timer&&) noexcept = default;
  Timer& operator=(Timer&&) noexcept = default;
  ~Timer() noexcept = default;

  [[nodiscard]] static foundation::Expected<Timer> create(
      ClockKind clock_kind = ClockKind::Monotonic,
      TimerSlackPolicy slack_policy = TimerSlackPolicy::CoalesceLate,
      TimerOptions options = {}) noexcept;

  [[nodiscard]] bool is_valid() const noexcept { return handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_valid(); }
  [[nodiscard]] BorrowedHandle handle() const noexcept { return handle_.borrow(); }
  [[nodiscard]] DescriptorHandle release_handle() noexcept { return std::move(handle_); }

  [[nodiscard]] constexpr ClockKind clock_kind() const noexcept { return clock_kind_; }
  [[nodiscard]] constexpr TimerSlackPolicy slack_policy() const noexcept { return slack_policy_; }
  [[nodiscard]] constexpr TimerOptions options() const noexcept { return options_; }
  [[nodiscard]] constexpr bool wakes_from_sleep() const noexcept {
    return options_.has(TimerOption::WakeFromSleep);
  }

  // Computes an absolute `Deadline` `delay` from now on this timer's bound `clock_kind()`
  // (using `now_boottime()` when `clock_kind_ == ClockKind::BootTimeIncludingSleep` so sleep
  // wakeup timers never expire prematurely in a busy loop after Deep/Light Sleep).
  [[nodiscard]] foundation::Expected<foundation::Deadline> deadline_after(
      foundation::Duration delay) const noexcept {
    return SystemClock::deadline_after_for_clock(clock_kind_, delay);
  }

  // Arms a single expiration at `deadline` (interpreted on `clock_kind()`) with optional `slack`.
  [[nodiscard]] foundation::Status arm_oneshot(
      foundation::Deadline deadline,
      foundation::Duration slack = foundation::Duration::zero()) const noexcept;

  // Arms a single expiration `delay` from now on this timer's `clock_kind()` timebase.
  [[nodiscard]] foundation::Status arm_after(
      foundation::Duration delay,
      foundation::Duration slack = foundation::Duration::zero()) const noexcept {
    const auto target_deadline = deadline_after(delay);
    if (!target_deadline.has_value()) {
      return target_deadline.error();
    }
    return arm_oneshot(target_deadline.value(), slack);
  }

  // Arms a repeating timer whose first expiration fires at `initial_deadline` (on `clock_kind()`)
  // and repeats every `period` thereafter (`GbxTimerArmParams{deadline_ns, period_ns, slack_ns}`).
  [[nodiscard]] foundation::Status arm_periodic_at(
      foundation::Deadline initial_deadline,
      foundation::Duration period,
      foundation::Duration slack = foundation::Duration::zero()) const noexcept;

  [[nodiscard]] foundation::Status arm_periodic(
      foundation::Deadline initial_deadline,
      foundation::Duration period,
      foundation::Duration slack = foundation::Duration::zero()) const noexcept {
    return arm_periodic_at(initial_deadline, period, slack);
  }

  // Arms a repeating timer firing first at `now(clock_kind()) + period` and every `period` after.
  [[nodiscard]] foundation::Status arm_periodic(
      foundation::Duration period,
      foundation::Duration slack = foundation::Duration::zero()) const noexcept {
    if (period.nanoseconds() <= 0 || period.is_infinite()) {
      return foundation::StatusCode::InvalidArgument;
    }
    const auto initial_deadline = deadline_after(period);
    if (!initial_deadline.has_value()) {
      return initial_deadline.error();
    }
    return arm_periodic_at(initial_deadline.value(), period, slack);
  }

  // Disarms any active oneshot or periodic schedule and clears pending expiration signals.
  [[nodiscard]] foundation::Status cancel() const noexcept;

  // Queries remaining duration until next scheduled expiration (`Duration::zero()` if disarmed).
  [[nodiscard]] foundation::Expected<foundation::Duration> remaining() const noexcept;

  [[nodiscard]] foundation::Expected<TimerSnapshot> inspect_timer() const noexcept;

  // Synchronously waits for the next timer expiration up to `wait_deadline` and returns
  // accumulated expiration count.
  [[nodiscard]] foundation::Expected<std::uint64_t> wait_expiration(
      foundation::Deadline wait_deadline = foundation::Deadline::infinite()) const noexcept;

  // Non-blocking C++20 coroutine wait for the next timer expiration registered on `event_loop`,
  // bounded by optional cancellation/timeout `wait_deadline` (`-fno-rtti`).
  [[nodiscard]] coroutines::Task<foundation::Expected<std::uint64_t>> async_wait(
      EventLoop& event_loop,
      foundation::Deadline wait_deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<std::uint64_t>> async_wait(
      foundation::Deadline wait_deadline = foundation::Deadline::infinite(),
      coroutines::IAsyncExecutor* executor = nullptr) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<std::uint64_t>> async_wait(
      coroutines::IAsyncExecutor* executor) const noexcept {
    return async_wait(foundation::Deadline::infinite(), executor);
  }

  // C++20 coroutine sleep helper registered on `event_loop`.
  [[nodiscard]] static coroutines::Task<foundation::Expected<void>> async_sleep(
      EventLoop& event_loop,
      foundation::Duration duration,
      foundation::Duration slack = foundation::Duration::zero(),
      ClockKind clock_kind = ClockKind::Monotonic) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<void>> async_sleep(
      foundation::Duration duration,
      foundation::Duration slack = foundation::Duration::zero(),
      coroutines::IAsyncExecutor* executor = nullptr) noexcept;

 private:
  DescriptorHandle handle_{};
  ClockKind clock_kind_{ClockKind::Monotonic};
  TimerSlackPolicy slack_policy_{TimerSlackPolicy::CoalesceLate};
  TimerOptions options_{};
};

// Free-function coroutine sleep (`co_await async_sleep(event_loop, Duration::from_milliseconds(50))`).
[[nodiscard]] inline coroutines::Task<foundation::Expected<void>> async_sleep(
    EventLoop& event_loop,
    foundation::Duration duration,
    foundation::Duration slack = foundation::Duration::zero(),
    ClockKind clock_kind = ClockKind::Monotonic) noexcept {
  return Timer::async_sleep(event_loop, duration, slack, clock_kind);
}

[[nodiscard]] inline coroutines::Task<foundation::Expected<void>> async_sleep(
    foundation::Duration duration,
    foundation::Duration slack = foundation::Duration::zero(),
    coroutines::IAsyncExecutor* executor = nullptr) noexcept {
  return Timer::async_sleep(duration, slack, executor);
}

static_assert(static_cast<std::uint32_t>(TimerOption::Periodic) == (1U << 0));
static_assert(static_cast<std::uint32_t>(TimerOption::WakeFromSleep) == (1U << 1));

}  // namespace gbx::api::system
