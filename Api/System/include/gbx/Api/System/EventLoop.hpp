/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSystem
 * File:   EventLoop.hpp
 *
 * Layer 2 process, thread, clock, event loop, and shared-memory API header for event loop.
 * Primary types: ScheduledTimerIdTag, EventLoop, TimerDelayAwaitable, HandleReadyAwaitable.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <utility>

#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/WaitSet.hpp"
#include "gbx/Api/System/WaitSignal.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Function.hpp"
#include "gbx/Foundation/IntrusiveList.hpp"
#include "gbx/Foundation/LockFreeRingBuffer.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::system {

struct ScheduledTimerIdTag {};
using ScheduledTimerId = foundation::StrongId<ScheduledTimerIdTag, std::uint64_t>;

// Concrete deterministic World1 user-space EventLoop implementing `coroutines::IAsyncExecutor`.
//
// Unifies:
//   1. Priority-ordered (`0..31`) stackless C++20 coroutine scheduling (`enqueue_node`, `post_handle`)
//      using strictly unprivileged World1 `foundation::SpinLock` synchronization.
//   2. Zero-heap binary min-heap of user-space oneshot and periodic deadline timers (`schedule_at`,
//      `schedule_after`, `schedule_periodic`, `schedule_periodic_at`, `cancel_timer`, and race-free
//      cancelable `co_await loop.async_delay(...)` / `async_sleep_for(...)` / `async_sleep_until(...)`).
//   3. Re-entrancy-safe kernel `WaitSet` I/O multiplexing (`watch_handle`, `unwatch_handle`, and
//      zero-allocation `co_await loop.async_wait_handle(...)`).
//   4. Coalesced `seq_cst` cross-thread wake pulse (`wake()`, `request_stop()`, `post_handle()`).
class EventLoop final : public coroutines::IAsyncExecutor {
 public:
  static constexpr std::size_t kMaxTimers = 64;
  static constexpr std::size_t kMaxWatchedHandles = 32;
  static constexpr std::size_t kPostedHandleRingCapacity = 64;
  static constexpr std::size_t kWaitEventBatchSize = 16;
  static constexpr std::size_t kPriorityLevels = 32;

  static constexpr std::uint64_t kWakePulseKey = 0xFFFFFFFF'FFFFFFFEULL;
  static constexpr std::uint64_t kEphemeralWatchKeyBase = 0x80000000'00000000ULL;
  static constexpr std::uint16_t kWakePulseCode = 0x7FFFU;

  using TimerCallback = foundation::InlineFunction<void(), 32>;
  using HandleReadyCallback = foundation::InlineFunction<void(const ReadyEvent&), 32>;

  explicit EventLoop(coroutines::ICoroutineFrameAllocator& frame_pool) noexcept
      : frame_pool_(frame_pool) {}

  EventLoop(coroutines::ICoroutineFrameAllocator& frame_pool, WaitSet bound_wait_set) noexcept
      : frame_pool_(frame_pool), wait_set_(std::move(bound_wait_set)) {}

  EventLoop(const EventLoop&) = delete;
  EventLoop& operator=(const EventLoop&) = delete;
  EventLoop(EventLoop&&) = delete;
  EventLoop& operator=(EventLoop&&) = delete;

  ~EventLoop() noexcept override = default;

  // Returns the `EventLoop` currently driving work on the calling thread, or `nullptr` if none.
  [[nodiscard]] static EventLoop* current_on_thread() noexcept {
    return active_thread_loop_slot();
  }

  // Resolves an `EventLoop*` from an `IAsyncExecutor*` via pointer identity without RTTI (`-fno-rtti`).
  [[nodiscard]] static EventLoop* resolve_from_executor(
      coroutines::IAsyncExecutor* candidate) noexcept {
    EventLoop* current = active_thread_loop_slot();
    if (candidate == nullptr) {
      return current;
    }
    if (current != nullptr && static_cast<coroutines::IAsyncExecutor*>(current) == candidate) {
      return current;
    }
    return nullptr;
  }

  // Initializes the underlying kernel `WaitSet` if not already supplied at construction.
  [[nodiscard]] foundation::Status initialize() noexcept {
    if (wait_set_.is_valid()) {
      return foundation::Status::ok();
    }
    auto created = WaitSet::create();
    if (!created.has_value()) {
      return created.error();
    }
    wait_set_ = std::move(created.value());
    return foundation::Status::ok();
  }

  [[nodiscard]] bool is_initialized() const noexcept { return wait_set_.is_valid(); }
  [[nodiscard]] BorrowedHandle wait_set_handle() const noexcept { return wait_set_.handle(); }

  // --- IAsyncExecutor implementation ---

  void enqueue_node(coroutines::ScheduledContinuationNode& node) noexcept override {
    {
      foundation::ScopedLock guard(ready_lock_);
      enqueue_node_locked(node);
    }
    (void)wake();
  }

  [[nodiscard]] foundation::Status post_handle(
      decltype(coroutines::ScheduledContinuationNode{}.continuation)
          continuation_handle) noexcept override {
    if (!continuation_handle) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (stop_requested_.load(std::memory_order_acquire)) {
      return foundation::StatusCode::Canceled;
    }
    if (!posted_handles_.try_push(continuation_handle.address())) {
      return foundation::StatusCode::QueueFull;
    }
    (void)wake();
    return foundation::Status::ok();
  }

  [[nodiscard]] coroutines::ICoroutineFrameAllocator& frame_allocator() noexcept override {
    return frame_pool_;
  }

  [[nodiscard]] std::size_t drain_ready(std::size_t max_continuations = 64) noexcept override {
    ScopedActiveLoopScope active_loop_guard(*this);
    coroutines::ScopedCoroutineFrameAllocator active_pool_guard(frame_pool_);
    std::size_t resumed_count = 0;

    while (resumed_count < max_continuations &&
           !stop_requested_.load(std::memory_order_acquire)) {
      auto next_handle = pop_next_ready_coroutine();
      if (!next_handle) {
        break;
      }
      if (!next_handle.done()) {
        next_handle.resume();
      }
      ++resumed_count;
    }
    return resumed_count;
  }

  [[nodiscard]] std::size_t pending_continuations() const noexcept override {
    foundation::ScopedLock guard(ready_lock_);
    return ready_node_count_ + posted_handles_.available_to_read();
  }

  void request_stop() noexcept override {
    stop_requested_.store(true, std::memory_order_seq_cst);
    (void)wake();
  }

  [[nodiscard]] bool is_stop_requested() const noexcept override {
    return stop_requested_.load(std::memory_order_acquire);
  }

  void clear_stop_request() noexcept {
    stop_requested_.store(false, std::memory_order_release);
  }

  // Coalesced cross-thread wake signal posting at most one unread kernel pulse at a time.
  // `wake_pulse_pending_` is cleared strictly when `kWakePulseKey` is dequeued from `wait_set_`.
  foundation::Status wake() noexcept {
    if (!wait_set_.is_valid()) {
      return foundation::Status::ok();
    }
    bool expected = false;
    if (wake_pulse_pending_.compare_exchange_strong(expected, true,
                                                    std::memory_order_seq_cst,
                                                    std::memory_order_relaxed)) {
      const foundation::Status st = wait_set_.post_pulse(kWakePulseKey, kWakePulseCode, 0U);
      if (!st.is_ok()) {
        wake_pulse_pending_.store(false, std::memory_order_release);
      }
      return st;
    }
    return foundation::Status::ok();
  }

  // --- Deterministic zero-heap binary min-heap timer scheduler (oneshot & periodic) ---

  [[nodiscard]] foundation::Expected<ScheduledTimerId> schedule_at(
      foundation::Deadline deadline, TimerCallback callback) noexcept {
    if (!callback) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    return insert_callback_timer(deadline, foundation::Duration::zero(), std::move(callback));
  }

  [[nodiscard]] foundation::Expected<ScheduledTimerId> schedule_after(
      foundation::Duration delay, TimerCallback callback) noexcept {
    return schedule_at(SystemClock::deadline_after(delay), std::move(callback));
  }

  // Schedules a repeating callback timer whose first expiration occurs at `initial_deadline`
  // and repeats every `period` (`period > Duration::zero()` and finite).
  [[nodiscard]] foundation::Expected<ScheduledTimerId> schedule_periodic_at(
      foundation::Deadline initial_deadline, foundation::Duration period,
      TimerCallback callback) noexcept {
    if (!callback || period.nanoseconds() <= 0 || period.is_infinite() ||
        initial_deadline.is_infinite()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    return insert_callback_timer(initial_deadline, period, std::move(callback));
  }

  // Schedules a repeating callback timer firing every `period` starting at `now_monotonic() + period`.
  [[nodiscard]] foundation::Expected<ScheduledTimerId> schedule_periodic(
      foundation::Duration period, TimerCallback callback) noexcept {
    if (period.nanoseconds() <= 0 || period.is_infinite()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    return schedule_periodic_at(SystemClock::deadline_after(period), period, std::move(callback));
  }

  [[nodiscard]] bool cancel_timer(ScheduledTimerId timer_id) noexcept {
    if (!timer_id.is_valid()) {
      return false;
    }
    foundation::ScopedLock guard(timer_lock_);
    return cancel_timer_locked(timer_id);
  }

  [[nodiscard]] std::size_t active_timer_count() const noexcept {
    foundation::ScopedLock guard(timer_lock_);
    return timer_heap_size_;
  }

  [[nodiscard]] foundation::Optional<foundation::Deadline> next_timer_deadline() const noexcept {
    foundation::ScopedLock guard(timer_lock_);
    if (timer_heap_size_ == 0U) {
      return foundation::kNullOpt;
    }
    return timer_heap_[0].deadline;
  }

  // --- Kernel handle I/O watch multiplexing (re-entrancy and cross-thread safe) ---

  [[nodiscard]] foundation::Status watch_handle(
      BorrowedHandle target, std::uint64_t registration_key, SignalMask watched_signals,
      HandleReadyCallback on_ready,
      WaitTriggerMode trigger_mode = WaitTriggerMode::Level) noexcept {
    if (!target.is_valid() || registration_key == kWakePulseKey ||
        registration_key >= kEphemeralWatchKeyBase || !on_ready) {
      return foundation::StatusCode::InvalidArgument;
    }
    const foundation::Status init_st = initialize();
    if (!init_st.is_ok()) {
      return init_st;
    }

    foundation::ScopedLock guard(watcher_lock_);
    WatcherSlot* target_slot = nullptr;
    for (auto& slot : watchers_) {
      if (slot.occupied &&
          (slot.registration_key == registration_key || slot.target_handle == target)) {
        target_slot = &slot;
        break;
      }
      if (!slot.occupied && target_slot == nullptr) {
        target_slot = &slot;
      }
    }
    if (target_slot == nullptr) {
      return foundation::StatusCode::OutOfMemory;
    }

    const foundation::Status attach_st =
        wait_set_.attach(target, registration_key, watched_signals, trigger_mode);
    if (!attach_st.is_ok()) {
      return attach_st;
    }

    ++target_slot->generation;
    target_slot->occupied = true;
    target_slot->one_shot =
        (trigger_mode == WaitTriggerMode::OneShot || trigger_mode == WaitTriggerMode::EdgeOneShot);
    target_slot->target_handle = target;
    target_slot->registration_key = registration_key;
    target_slot->direct_continuation = nullptr;
    target_slot->direct_event_out = nullptr;
    target_slot->direct_timed_out_out = nullptr;
    target_slot->paired_timeout_timer_id = ScheduledTimerId::invalid();
    target_slot->callback = std::move(on_ready);
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status unwatch_handle(std::uint64_t registration_key) noexcept {
    if (registration_key == kWakePulseKey) {
      return foundation::StatusCode::InvalidArgument;
    }
    BorrowedHandle target_to_detach{};
    bool found_slot = false;
    HandleReadyCallback retired_callback{};
    {
      foundation::ScopedLock guard(watcher_lock_);
      for (auto& slot : watchers_) {
        if (slot.occupied && slot.registration_key == registration_key) {
          target_to_detach = slot.target_handle;
          found_slot = true;
          retired_callback = std::move(slot.callback);
          clear_watcher_slot_locked(slot);
          break;
        }
      }
    }
    retired_callback.reset();
    if (!wait_set_.is_valid()) {
      return foundation::Status::ok();
    }
    if (found_slot && target_to_detach.is_valid()) {
      return wait_set_.detach(target_to_detach);
    }
    return wait_set_.detach(registration_key);
  }

  [[nodiscard]] foundation::Status unwatch_handle(BorrowedHandle target) noexcept {
    if (!target.is_valid()) {
      return foundation::StatusCode::InvalidHandle;
    }
    HandleReadyCallback retired_callback{};
    {
      foundation::ScopedLock guard(watcher_lock_);
      for (auto& slot : watchers_) {
        if (slot.occupied && slot.target_handle == target) {
          retired_callback = std::move(slot.callback);
          clear_watcher_slot_locked(slot);
          break;
        }
      }
    }
    retired_callback.reset();
    if (!wait_set_.is_valid()) {
      return foundation::Status::ok();
    }
    return wait_set_.detach(target);
  }

  // --- EventLoop execution drivers ---

  // Runs the event loop continuously, multiplexing ready coroutines, min-heap timers, and
  // WaitSet kernel signals until `request_stop()` is invoked.
  [[nodiscard]] foundation::Status run() noexcept {
    const foundation::Status init_st = initialize();
    if (!init_st.is_ok()) {
      return init_st;
    }

    ScopedActiveLoopScope active_loop_guard(*this);
    while (!is_stop_requested()) {
      (void)fire_expired_timers(SystemClock::now_monotonic());
      (void)drain_ready();
      if (is_stop_requested()) {
        break;
      }

      foundation::Deadline wait_deadline = foundation::Deadline::infinite();
      if (pending_continuations() > 0U) {
        wait_deadline = foundation::Deadline::immediate();
      } else if (const auto earliest = next_timer_deadline(); earliest.has_value()) {
        wait_deadline = earliest.value();
      }

      std::array<ReadyEvent, kWaitEventBatchSize> events{};
      const auto wait_res = wait_set_.wait(events, wait_deadline);
      if (!wait_res.has_value()) {
        const foundation::Status err = wait_res.error();
        if (err.code() == foundation::StatusCode::TimedOut ||
            err.code() == foundation::StatusCode::Interrupted) {
          continue;
        }
        return err;
      }

      (void)dispatch_ready_events(std::span<const ReadyEvent>{events.data(), wait_res.value()});
    }
    return foundation::Status::ok();
  }

  // Non-blocking pump draining all currently ready continuations, due timers, and pending
  // kernel events without sleeping. Returns total dispatched work items.
  [[nodiscard]] foundation::Expected<std::size_t> run_until_idle() noexcept {
    const foundation::Status init_st = initialize();
    if (!init_st.is_ok()) {
      return foundation::unexpected(init_st);
    }

    ScopedActiveLoopScope active_loop_guard(*this);
    std::size_t total_work = 0;
    while (!is_stop_requested()) {
      std::size_t iteration_work = 0;
      iteration_work += fire_expired_timers(SystemClock::now_monotonic());
      iteration_work += drain_ready();

      std::array<ReadyEvent, kWaitEventBatchSize> events{};
      const auto poll_res = wait_set_.poll(events);
      const bool polled_kernel_events = poll_res.has_value() && (poll_res.value() > 0U);
      if (polled_kernel_events) {
        iteration_work += dispatch_ready_events(
            std::span<const ReadyEvent>{events.data(), poll_res.value()});
      } else if (!poll_res.has_value() &&
                 poll_res.error().code() != foundation::StatusCode::TimedOut &&
                 poll_res.error().code() != foundation::StatusCode::WouldBlock) {
        return foundation::unexpected(poll_res.error());
      }

      total_work += iteration_work;
      if (iteration_work == 0U && !polled_kernel_events) {
        break;
      }
    }
    return total_work;
  }

  // Zero-syscall, cancellation-safe coroutine delay awaitable backed directly by this EventLoop's
  // timer min-heap. Safely unlinks `node_` from both `timer_heap_` and `ready_queues_` if the
  // awaiting `Task` is destroyed before `drain_ready()` resumes it.
  class TimerDelayAwaitable {
   public:
    TimerDelayAwaitable(EventLoop& owner_loop, foundation::Deadline target_deadline,
                        std::uint8_t resume_priority = 0U) noexcept
        : loop_(owner_loop), deadline_(target_deadline), priority_(resume_priority) {}

    TimerDelayAwaitable(const TimerDelayAwaitable&) = delete;
    TimerDelayAwaitable& operator=(const TimerDelayAwaitable&) = delete;

    ~TimerDelayAwaitable() noexcept {
      if (armed_) {
        loop_.cancel_delay_awaitable(timer_id_, node_);
        armed_ = false;
      }
    }

    [[nodiscard]] bool await_ready() const noexcept {
      return deadline_.is_expired(SystemClock::now_monotonic());
    }

    [[nodiscard]] bool await_suspend(
        decltype(coroutines::ScheduledContinuationNode{}.continuation) awaiting_coro) noexcept {
      node_.continuation = awaiting_coro;
      node_.priority = priority_;
      const auto sched_res = loop_.insert_direct_delay_timer(deadline_, node_);
      if (!sched_res.has_value()) {
        node_.continuation = nullptr;
        status_ = sched_res.error();
        return false;
      }
      timer_id_ = sched_res.value();
      armed_ = true;
      return true;
    }

    [[nodiscard]] foundation::Status await_resume() noexcept {
      armed_ = false;
      timer_id_ = ScheduledTimerId::invalid();
      return status_;
    }

   private:
    EventLoop& loop_;
    foundation::Deadline deadline_;
    ScheduledTimerId timer_id_{};
    coroutines::ScheduledContinuationNode node_{};
    foundation::Status status_{foundation::Status::ok()};
    std::uint8_t priority_{0U};
    bool armed_{false};
  };

  [[nodiscard]] TimerDelayAwaitable async_sleep_until(foundation::Deadline deadline,
                                                      std::uint8_t resume_priority = 0U) noexcept {
    return TimerDelayAwaitable{*this, deadline, resume_priority};
  }

  [[nodiscard]] TimerDelayAwaitable async_sleep_for(foundation::Duration delay,
                                                    std::uint8_t resume_priority = 0U) noexcept {
    return TimerDelayAwaitable{*this, SystemClock::deadline_after(delay), resume_priority};
  }

  [[nodiscard]] TimerDelayAwaitable async_delay(foundation::Duration delay,
                                                std::uint8_t resume_priority = 0U) noexcept {
    return async_sleep_for(delay, resume_priority);
  }

  // Zero-heap, cancellation-safe coroutine awaitable multiplexing a single-shot `WaitSet` watch
  // with an optional min-heap `deadline` timeout directly on this `EventLoop` (`-fno-rtti`).
  class HandleReadyAwaitable {
   public:
    HandleReadyAwaitable(EventLoop& owner_loop, BorrowedHandle target_handle,
                         SignalMask watched_signals,
                         foundation::Deadline deadline = foundation::Deadline::infinite(),
                         std::uint8_t resume_priority = 0U) noexcept
        : loop_(owner_loop),
          target_(target_handle),
          watched_signals_(watched_signals),
          deadline_(deadline),
          priority_(resume_priority) {}

    HandleReadyAwaitable(const HandleReadyAwaitable&) = delete;
    HandleReadyAwaitable& operator=(const HandleReadyAwaitable&) = delete;

    ~HandleReadyAwaitable() noexcept {
      if (armed_) {
        loop_.cancel_direct_watch_awaitable(ephemeral_key_, timeout_timer_id_, node_);
        armed_ = false;
      }
    }

    [[nodiscard]] bool await_ready() noexcept {
      if (!target_.is_valid() || watched_signals_.empty()) {
        immediate_error_ = foundation::Status{foundation::StatusCode::InvalidArgument};
        return true;
      }
      if (deadline_.is_expired(SystemClock::now_monotonic())) {
        immediate_error_ = foundation::Status{foundation::StatusCode::TimedOut};
        return true;
      }
      return false;
    }

    [[nodiscard]] bool await_suspend(
        decltype(coroutines::ScheduledContinuationNode{}.continuation) awaiting_coro) noexcept {
      node_.continuation = awaiting_coro;
      node_.priority = priority_;
      const foundation::Status arm_st = loop_.arm_direct_watch_awaitable(
          target_, watched_signals_, deadline_, node_, result_event_, timed_out_, ephemeral_key_,
          timeout_timer_id_);
      if (!arm_st.is_ok()) {
        node_.continuation = nullptr;
        immediate_error_ = arm_st;
        return false;
      }
      armed_ = true;
      return true;
    }

    [[nodiscard]] foundation::Expected<ReadyEvent> await_resume() noexcept {
      armed_ = false;
      timeout_timer_id_ = ScheduledTimerId::invalid();
      if (!immediate_error_.is_ok()) {
        return foundation::unexpected(immediate_error_);
      }
      if (timed_out_) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::TimedOut});
      }
      return result_event_;
    }

   private:
    EventLoop& loop_;
    BorrowedHandle target_{};
    SignalMask watched_signals_{};
    foundation::Deadline deadline_{foundation::Deadline::infinite()};
    std::uint64_t ephemeral_key_{0};
    ScheduledTimerId timeout_timer_id_{};
    coroutines::ScheduledContinuationNode node_{};
    ReadyEvent result_event_{};
    foundation::Status immediate_error_{foundation::Status::ok()};
    std::uint8_t priority_{0U};
    bool timed_out_{false};
    bool armed_{false};
  };

  [[nodiscard]] HandleReadyAwaitable async_wait_handle(
      BorrowedHandle target, SignalMask watched_signals,
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      std::uint8_t resume_priority = 0U) noexcept {
    return HandleReadyAwaitable{*this, target, watched_signals, deadline, resume_priority};
  }

 private:
  using RawCoroHandle = decltype(coroutines::ScheduledContinuationNode{}.continuation);
  using ReadyContinuationList =
      foundation::IntrusiveList<coroutines::ScheduledContinuationNode,
                                coroutines::ExecutorContinuationTag>;

  class ScopedActiveLoopScope {
   public:
    explicit ScopedActiveLoopScope(EventLoop& active_loop) noexcept
        : previous_(active_thread_loop_slot()) {
      active_thread_loop_slot() = &active_loop;
    }
    ScopedActiveLoopScope(const ScopedActiveLoopScope&) = delete;
    ScopedActiveLoopScope& operator=(const ScopedActiveLoopScope&) = delete;
    ~ScopedActiveLoopScope() noexcept { active_thread_loop_slot() = previous_; }

   private:
    EventLoop* previous_{nullptr};
  };

  [[nodiscard]] static EventLoop*& active_thread_loop_slot() noexcept {
    thread_local EventLoop* active_loop = nullptr;
    return active_loop;
  }

  struct TimerHeapEntry {
    ScheduledTimerId id{};
    std::uint64_t generation{0};
    foundation::Deadline deadline{foundation::Deadline::infinite()};
    foundation::Duration period{foundation::Duration::zero()};
    TimerCallback callback{};
    coroutines::ScheduledContinuationNode* direct_continuation{nullptr};
    std::uint64_t direct_watch_timeout_key{0};

    [[nodiscard]] constexpr bool is_periodic() const noexcept {
      return period.nanoseconds() > 0 && !period.is_infinite();
    }
  };

  struct WatcherSlot {
    bool occupied{false};
    bool one_shot{false};
    BorrowedHandle target_handle{};
    std::uint64_t registration_key{0};
    std::uint64_t generation{0};
    HandleReadyCallback callback{};
    coroutines::ScheduledContinuationNode* direct_continuation{nullptr};
    ReadyEvent* direct_event_out{nullptr};
    bool* direct_timed_out_out{nullptr};
    ScheduledTimerId paired_timeout_timer_id{};
  };

  [[nodiscard]] static constexpr std::size_t clamp_priority_band(std::uint8_t raw_prio) noexcept {
    return (raw_prio < kPriorityLevels) ? static_cast<std::size_t>(raw_prio)
                                        : (kPriorityLevels - 1U);
  }

  [[nodiscard]] static constexpr std::size_t highest_set_bit_index(std::uint32_t mask) noexcept {
    std::size_t idx = kPriorityLevels - 1U;
    while (idx > 0U && ((mask & (1U << idx)) == 0U)) {
      --idx;
    }
    return idx;
  }

  void enqueue_node_locked(coroutines::ScheduledContinuationNode& node) noexcept {
    const std::size_t band = clamp_priority_band(node.priority);
    ready_queues_[band].push_back(node);
    ready_priority_bitmap_ |= (1U << static_cast<std::uint32_t>(band));
    ++ready_node_count_;
  }

  bool remove_queued_node_locked(coroutines::ScheduledContinuationNode& node) noexcept {
    const std::size_t preferred_band = clamp_priority_band(node.priority);
    if (try_remove_from_band_locked(preferred_band, node)) {
      node.continuation = nullptr;
      return true;
    }
    for (std::size_t band = 0; band < kPriorityLevels; ++band) {
      if (band != preferred_band && try_remove_from_band_locked(band, node)) {
        node.continuation = nullptr;
        return true;
      }
    }
    node.continuation = nullptr;
    return false;
  }

  bool try_remove_from_band_locked(std::size_t band,
                                   coroutines::ScheduledContinuationNode& target_node) noexcept {
    ReadyContinuationList& list = ready_queues_[band];
    for (auto it = list.begin(); it != list.end(); ++it) {
      if (&(*it) == &target_node) {
        list.remove(target_node);
        if (ready_node_count_ > 0U) {
          --ready_node_count_;
        }
        if (list.empty()) {
          ready_priority_bitmap_ &= ~(1U << static_cast<std::uint32_t>(band));
        }
        return true;
      }
    }
    return false;
  }

  [[nodiscard]] RawCoroHandle pop_next_ready_coroutine() noexcept {
    {
      foundation::ScopedLock guard(ready_lock_);
      if (ready_priority_bitmap_ != 0U) {
        const std::size_t highest_band = highest_set_bit_index(ready_priority_bitmap_);
        ReadyContinuationList& list = ready_queues_[highest_band];
        coroutines::ScheduledContinuationNode* node = list.pop_front();
        if (list.empty()) {
          ready_priority_bitmap_ &= ~(1U << static_cast<std::uint32_t>(highest_band));
        }
        if (node != nullptr) {
          if (ready_node_count_ > 0U) {
            --ready_node_count_;
          }
          const RawCoroHandle handle = node->continuation;
          node->continuation = nullptr;
          return handle;
        }
      }
    }
    void* raw_addr = nullptr;
    if (posted_handles_.try_pop(raw_addr) && raw_addr != nullptr) {
      return RawCoroHandle::from_address(raw_addr);
    }
    return {};
  }

  [[nodiscard]] foundation::Expected<ScheduledTimerId> insert_callback_timer(
      foundation::Deadline deadline, foundation::Duration period,
      TimerCallback callback) noexcept {
    ScheduledTimerId assigned_id{};
    bool became_earliest = false;
    {
      foundation::ScopedLock guard(timer_lock_);
      if (timer_heap_size_ >= kMaxTimers) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::QueueFull});
      }
      assigned_id = ScheduledTimerId{next_timer_sequence_++};
      const std::size_t insert_idx = timer_heap_size_++;
      TimerHeapEntry& entry = timer_heap_[insert_idx];
      entry.id = assigned_id;
      entry.generation = ++timer_generation_counter_;
      entry.deadline = deadline;
      entry.period = period;
      entry.callback = std::move(callback);
      entry.direct_continuation = nullptr;
      entry.direct_watch_timeout_key = 0;
      const std::size_t final_idx = heap_sift_up(insert_idx);
      became_earliest = (final_idx == 0U);
    }
    if (became_earliest) {
      (void)wake();
    }
    return assigned_id;
  }

  [[nodiscard]] foundation::Expected<ScheduledTimerId> insert_direct_delay_timer(
      foundation::Deadline deadline, coroutines::ScheduledContinuationNode& node) noexcept {
    ScheduledTimerId assigned_id{};
    bool became_earliest = false;
    {
      foundation::ScopedLock guard(timer_lock_);
      if (timer_heap_size_ >= kMaxTimers) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::QueueFull});
      }
      assigned_id = ScheduledTimerId{next_timer_sequence_++};
      const std::size_t insert_idx = timer_heap_size_++;
      TimerHeapEntry& entry = timer_heap_[insert_idx];
      entry.id = assigned_id;
      entry.generation = ++timer_generation_counter_;
      entry.deadline = deadline;
      entry.period = foundation::Duration::zero();
      entry.callback.reset();
      entry.direct_continuation = &node;
      entry.direct_watch_timeout_key = 0;
      const std::size_t final_idx = heap_sift_up(insert_idx);
      became_earliest = (final_idx == 0U);
    }
    if (became_earliest) {
      (void)wake();
    }
    return assigned_id;
  }

  [[nodiscard]] foundation::Expected<ScheduledTimerId> insert_watch_timeout_timer_locked(
      foundation::Deadline deadline, std::uint64_t ephemeral_watch_key,
      bool& out_became_earliest) noexcept {
    if (timer_heap_size_ >= kMaxTimers) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::QueueFull});
    }
    const ScheduledTimerId assigned_id{next_timer_sequence_++};
    const std::size_t insert_idx = timer_heap_size_++;
    TimerHeapEntry& entry = timer_heap_[insert_idx];
    entry.id = assigned_id;
    entry.generation = ++timer_generation_counter_;
    entry.deadline = deadline;
    entry.period = foundation::Duration::zero();
    entry.callback.reset();
    entry.direct_continuation = nullptr;
    entry.direct_watch_timeout_key = ephemeral_watch_key;
    const std::size_t final_idx = heap_sift_up(insert_idx);
    out_became_earliest = (final_idx == 0U);
    return assigned_id;
  }

  bool cancel_timer_locked(ScheduledTimerId timer_id) noexcept {
    if (!timer_id.is_valid()) {
      return false;
    }
    for (std::size_t idx = 0; idx < timer_heap_size_; ++idx) {
      if (timer_heap_[idx].id == timer_id) {
        remove_heap_index_locked(idx);
        return true;
      }
    }
    return false;
  }

  void cancel_delay_awaitable(ScheduledTimerId timer_id,
                              coroutines::ScheduledContinuationNode& node) noexcept {
    // Strict lock hierarchy: timer_lock_ (level 2) -> ready_lock_ (level 3).
    foundation::ScopedLock timer_guard(timer_lock_);
    (void)cancel_timer_locked(timer_id);
    foundation::ScopedLock ready_guard(ready_lock_);
    (void)remove_queued_node_locked(node);
  }

  [[nodiscard]] foundation::Status arm_direct_watch_awaitable(
      BorrowedHandle target, SignalMask watched_signals, foundation::Deadline deadline,
      coroutines::ScheduledContinuationNode& node, ReadyEvent& out_event, bool& out_timed_out,
      std::uint64_t& out_ephemeral_key, ScheduledTimerId& out_timeout_timer_id) noexcept {
    const foundation::Status init_st = initialize();
    if (!init_st.is_ok()) {
      return init_st;
    }

    bool wake_for_timer = false;
    {
      // Strict lock hierarchy: watcher_lock_ (level 1) -> timer_lock_ (level 2).
      foundation::ScopedLock watcher_guard(watcher_lock_);
      WatcherSlot* free_slot = nullptr;
      for (auto& slot : watchers_) {
        if (slot.occupied && slot.target_handle == target) {
          return foundation::StatusCode::AlreadyExists;
        }
        if (!slot.occupied && free_slot == nullptr) {
          free_slot = &slot;
        }
      }
      if (free_slot == nullptr) {
        return foundation::StatusCode::OutOfMemory;
      }

      std::uint64_t key = next_ephemeral_watch_key_++;
      if (key == kWakePulseKey || key < kEphemeralWatchKeyBase) {
        next_ephemeral_watch_key_ = kEphemeralWatchKeyBase + 1ULL;
        key = kEphemeralWatchKeyBase;
      }

      ScheduledTimerId timeout_id{};
      if (!deadline.is_infinite()) {
        foundation::ScopedLock timer_guard(timer_lock_);
        const auto timer_res =
            insert_watch_timeout_timer_locked(deadline, key, wake_for_timer);
        if (!timer_res.has_value()) {
          return timer_res.error();
        }
        timeout_id = timer_res.value();
      }

      const foundation::Status attach_st =
          wait_set_.attach(target, key, watched_signals, WaitTriggerMode::OneShot);
      if (!attach_st.is_ok()) {
        if (timeout_id.is_valid()) {
          foundation::ScopedLock timer_guard(timer_lock_);
          (void)cancel_timer_locked(timeout_id);
        }
        return attach_st;
      }

      out_timed_out = false;
      out_ephemeral_key = key;
      out_timeout_timer_id = timeout_id;

      ++free_slot->generation;
      free_slot->occupied = true;
      free_slot->one_shot = true;
      free_slot->target_handle = target;
      free_slot->registration_key = key;
      free_slot->callback.reset();
      free_slot->direct_continuation = &node;
      free_slot->direct_event_out = &out_event;
      free_slot->direct_timed_out_out = &out_timed_out;
      free_slot->paired_timeout_timer_id = timeout_id;
    }

    if (wake_for_timer) {
      (void)wake();
    }
    return foundation::Status::ok();
  }

  void cancel_direct_watch_awaitable(
      std::uint64_t ephemeral_key, ScheduledTimerId timeout_timer_id,
      coroutines::ScheduledContinuationNode& node) noexcept {
    BorrowedHandle target_to_detach{};
    {
      // Strict lock hierarchy: watcher_lock_ (1) -> timer_lock_ (2) -> ready_lock_ (3).
      foundation::ScopedLock watcher_guard(watcher_lock_);
      for (auto& slot : watchers_) {
        if (slot.occupied && slot.registration_key == ephemeral_key) {
          target_to_detach = slot.target_handle;
          clear_watcher_slot_locked(slot);
          break;
        }
      }
      if (timeout_timer_id.is_valid()) {
        foundation::ScopedLock timer_guard(timer_lock_);
        (void)cancel_timer_locked(timeout_timer_id);
      }
      foundation::ScopedLock ready_guard(ready_lock_);
      (void)remove_queued_node_locked(node);
    }
    if (target_to_detach.is_valid() && wait_set_.is_valid()) {
      (void)wait_set_.detach(target_to_detach);
    }
  }

  void complete_timed_out_direct_watch(std::uint64_t ephemeral_key) noexcept {
    BorrowedHandle target_to_detach{};
    {
      foundation::ScopedLock watcher_guard(watcher_lock_);
      for (auto& slot : watchers_) {
        if (slot.occupied && slot.registration_key == ephemeral_key &&
            slot.direct_continuation != nullptr) {
          target_to_detach = slot.target_handle;
          if (slot.direct_timed_out_out != nullptr) {
            *slot.direct_timed_out_out = true;
          }
          coroutines::ScheduledContinuationNode* cont_node = slot.direct_continuation;
          clear_watcher_slot_locked(slot);
          foundation::ScopedLock ready_guard(ready_lock_);
          enqueue_node_locked(*cont_node);
          break;
        }
      }
    }
    if (target_to_detach.is_valid() && wait_set_.is_valid()) {
      (void)wait_set_.detach(target_to_detach);
    }
  }

  static void clear_watcher_slot_locked(WatcherSlot& slot) noexcept {
    ++slot.generation;
    slot.occupied = false;
    slot.one_shot = false;
    slot.target_handle = BorrowedHandle::invalid();
    slot.registration_key = 0;
    slot.callback.reset();
    slot.direct_continuation = nullptr;
    slot.direct_event_out = nullptr;
    slot.direct_timed_out_out = nullptr;
    slot.paired_timeout_timer_id = ScheduledTimerId::invalid();
  }

  [[nodiscard]] static constexpr foundation::Deadline advance_periodic_deadline(
      foundation::Deadline previous_deadline, foundation::Duration period,
      foundation::MonotonicTime now) noexcept {
    const std::uint64_t period_ns = static_cast<std::uint64_t>(period.nanoseconds());
    const std::uint64_t prev_ns = previous_deadline.absolute_nanoseconds();
    const std::uint64_t now_ns = now.nanoseconds();
    if (period_ns == 0ULL) {
      return foundation::Deadline::infinite();
    }
    if (now_ns < prev_ns) {
      if (std::numeric_limits<std::uint64_t>::max() - prev_ns < period_ns) {
        return foundation::Deadline::infinite();
      }
      return foundation::Deadline{prev_ns + period_ns};
    }
    const std::uint64_t elapsed_since_prev = now_ns - prev_ns;
    const std::uint64_t periods_to_advance = (elapsed_since_prev / period_ns) + 1ULL;
    if (periods_to_advance > (std::numeric_limits<std::uint64_t>::max() - prev_ns) / period_ns) {
      return foundation::Deadline::infinite();
    }
    return foundation::Deadline{prev_ns + (periods_to_advance * period_ns)};
  }

  [[nodiscard]] static constexpr bool timer_precedes(const TimerHeapEntry& lhs,
                                                     const TimerHeapEntry& rhs) noexcept {
    if (lhs.deadline != rhs.deadline) {
      return lhs.deadline < rhs.deadline;
    }
    return lhs.id.raw() < rhs.id.raw();
  }

  std::size_t heap_sift_up(std::size_t idx) noexcept {
    while (idx > 0U) {
      const std::size_t parent = (idx - 1U) / 2U;
      if (!timer_precedes(timer_heap_[idx], timer_heap_[parent])) {
        break;
      }
      swap_heap_entries(idx, parent);
      idx = parent;
    }
    return idx;
  }

  void heap_sift_down(std::size_t idx) noexcept {
    for (;;) {
      const std::size_t left = (2U * idx) + 1U;
      const std::size_t right = left + 1U;
      std::size_t smallest = idx;
      if (left < timer_heap_size_ && timer_precedes(timer_heap_[left], timer_heap_[smallest])) {
        smallest = left;
      }
      if (right < timer_heap_size_ && timer_precedes(timer_heap_[right], timer_heap_[smallest])) {
        smallest = right;
      }
      if (smallest == idx) {
        break;
      }
      swap_heap_entries(idx, smallest);
      idx = smallest;
    }
  }

  void swap_heap_entries(std::size_t a, std::size_t b) noexcept {
    if (a == b) {
      return;
    }
    TimerHeapEntry tmp = std::move(timer_heap_[a]);
    timer_heap_[a] = std::move(timer_heap_[b]);
    timer_heap_[b] = std::move(tmp);
  }

  void remove_heap_index_locked(std::size_t idx) noexcept {
    const std::size_t last = --timer_heap_size_;
    if (idx != last) {
      timer_heap_[idx] = std::move(timer_heap_[last]);
      (void)heap_sift_up(idx);
      heap_sift_down(idx);
    }
    timer_heap_[last] = TimerHeapEntry{};
  }

  std::size_t fire_expired_timers(foundation::MonotonicTime now) noexcept {
    ScopedActiveLoopScope active_loop_guard(*this);
    coroutines::ScopedCoroutineFrameAllocator active_pool_guard(frame_pool_);
    std::size_t fired = 0;

    while (fired < kMaxTimers && !is_stop_requested()) {
      TimerCallback due_callback{};
      ScheduledTimerId periodic_id{};
      std::uint64_t periodic_generation = 0;
      bool was_periodic = false;
      std::uint64_t expired_watch_timeout_key = 0;

      {
        foundation::ScopedLock guard(timer_lock_);
        if (timer_heap_size_ == 0U || !timer_heap_[0].deadline.is_expired(now)) {
          break;
        }

        TimerHeapEntry& top = timer_heap_[0];
        if (top.direct_continuation != nullptr) {
          coroutines::ScheduledContinuationNode* cont_node = top.direct_continuation;
          remove_heap_index_locked(0U);
          foundation::ScopedLock ready_guard(ready_lock_);
          enqueue_node_locked(*cont_node);
          ++fired;
          continue;
        }

        if (top.direct_watch_timeout_key != 0ULL) {
          expired_watch_timeout_key = top.direct_watch_timeout_key;
          remove_heap_index_locked(0U);
        } else if (top.is_periodic()) {
          if (!top.callback) {
            break;
          }
          was_periodic = true;
          periodic_id = top.id;
          periodic_generation = top.generation;
          due_callback = std::move(top.callback);
          top.deadline = advance_periodic_deadline(top.deadline, top.period, now);
          heap_sift_down(0U);
        } else {
          due_callback = std::move(top.callback);
          remove_heap_index_locked(0U);
        }
      }

      if (expired_watch_timeout_key != 0ULL) {
        complete_timed_out_direct_watch(expired_watch_timeout_key);
        ++fired;
        continue;
      }

      if (due_callback) {
        due_callback();
      }

      if (was_periodic && due_callback) {
        foundation::ScopedLock guard(timer_lock_);
        for (std::size_t idx = 0; idx < timer_heap_size_; ++idx) {
          if (timer_heap_[idx].id == periodic_id &&
              timer_heap_[idx].generation == periodic_generation &&
              !timer_heap_[idx].callback) {
            timer_heap_[idx].callback = std::move(due_callback);
            break;
          }
        }
      }

      ++fired;
    }
    return fired;
  }

  std::size_t dispatch_ready_events(std::span<const ReadyEvent> events) noexcept {
    ScopedActiveLoopScope active_loop_guard(*this);
    coroutines::ScopedCoroutineFrameAllocator active_pool_guard(frame_pool_);
    std::size_t dispatched = 0;

    for (const ReadyEvent& ev : events) {
      if (ev.registration_key == kWakePulseKey) {
        wake_pulse_pending_.store(false, std::memory_order_seq_cst);
        continue;
      }

      HandleReadyCallback leased_cb{};
      bool is_persistent_lease = false;
      std::size_t leased_slot_idx = 0;
      std::uint64_t leased_generation = 0;
      bool handled_direct_awaiter = false;

      {
        foundation::ScopedLock watcher_guard(watcher_lock_);
        for (std::size_t idx = 0; idx < watchers_.size(); ++idx) {
          WatcherSlot& slot = watchers_[idx];
          if (!slot.occupied || slot.registration_key != ev.registration_key) {
            continue;
          }

          if (slot.direct_continuation != nullptr) {
            if (slot.paired_timeout_timer_id.is_valid()) {
              foundation::ScopedLock timer_guard(timer_lock_);
              (void)cancel_timer_locked(slot.paired_timeout_timer_id);
            }
            if (slot.direct_event_out != nullptr) {
              *slot.direct_event_out = ev;
            }
            coroutines::ScheduledContinuationNode* cont_node = slot.direct_continuation;
            clear_watcher_slot_locked(slot);
            foundation::ScopedLock ready_guard(ready_lock_);
            enqueue_node_locked(*cont_node);
            handled_direct_awaiter = true;
            break;
          }

          if (slot.one_shot) {
            leased_cb = std::move(slot.callback);
            clear_watcher_slot_locked(slot);
          } else if (slot.callback) {
            leased_cb = std::move(slot.callback);
            is_persistent_lease = true;
            leased_slot_idx = idx;
            leased_generation = slot.generation;
          }
          break;
        }
      }

      if (handled_direct_awaiter) {
        ++dispatched;
        continue;
      }

      if (leased_cb) {
        leased_cb(ev);
        ++dispatched;
        if (is_persistent_lease) {
          foundation::ScopedLock watcher_guard(watcher_lock_);
          WatcherSlot& slot = watchers_[leased_slot_idx];
          if (slot.occupied && slot.generation == leased_generation && !slot.callback) {
            slot.callback = std::move(leased_cb);
          }
        }
      }
    }
    return dispatched;
  }

  coroutines::ICoroutineFrameAllocator& frame_pool_;
  WaitSet wait_set_{};

  mutable foundation::SpinLock ready_lock_{};
  std::array<ReadyContinuationList, kPriorityLevels> ready_queues_{};
  std::uint32_t ready_priority_bitmap_{0};
  std::size_t ready_node_count_{0};
  foundation::LockFreeRingBuffer<void*, kPostedHandleRingCapacity> posted_handles_{};

  mutable foundation::SpinLock timer_lock_{};
  std::array<TimerHeapEntry, kMaxTimers> timer_heap_{};
  std::size_t timer_heap_size_{0};
  std::uint64_t next_timer_sequence_{1};
  std::uint64_t timer_generation_counter_{0};

  mutable foundation::SpinLock watcher_lock_{};
  std::array<WatcherSlot, kMaxWatchedHandles> watchers_{};
  std::uint64_t next_ephemeral_watch_key_{kEphemeralWatchKeyBase};

  std::atomic<bool> stop_requested_{false};
  std::atomic<bool> wake_pulse_pending_{false};
};

}  // namespace gbx::api::system
