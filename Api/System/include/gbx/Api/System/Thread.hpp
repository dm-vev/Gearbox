/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSystem
 * File:   Thread.hpp
 *
 * Layer 2 process, thread, clock, event loop, and shared-memory API header for thread.
 * Primary types: EventLoop, ThreadIdTag, ThreadPriority, CpuCoreAffinity.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Function.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::system {

class EventLoop;

struct ThreadIdTag {};
using ThreadId = foundation::StrongId<ThreadIdTag, std::uint32_t>;

// Discrete scheduler priority bands (`0..31` inside the dual-core World0 scheduler).
enum class ThreadPriority : std::uint8_t {
  Idle = 0,
  Background = 4,
  Normal = 12,
  Interactive = 18,
  DaemonHigh = 22,
  IsochronousDma = 26,
  HardRealtime = 30,
};

// SMP affinity across the dual-core ESP32-S3 Xtensa LX7 (Core 0 = Realtime/Radio/Audio,
// Core 1 = Interactive UI & General Applications).
enum class CpuCoreAffinity : std::uint8_t {
  Any = 0,
  RealtimeCore0 = 1,
  GeneralCore1 = 2,
};

enum class SchedulingDiscipline : std::uint8_t {
  RoundRobin = 0,
  RealtimeFifo = 1,
  EarliestDeadlineFirst = 2,
  BackgroundIdle = 3,
};

enum class ThreadExecutionState : std::uint8_t {
  Created = 0,
  Ready = 1,
  Running = 2,
  BlockedSynchronization = 3,
  BlockedMessagingSend = 4,
  BlockedMessagingReceive = 5,
  BlockedMessagingReply = 6,
  BlockedWaitSet = 7,
  Sleeping = 8,
  Suspended = 9,
  Terminated = 10,
};

enum class WatchdogTimeoutPolicy : std::uint8_t {
  ReportException = 0,
  TerminateProcess = 1,
};

// Periodic Earliest-Deadline-First (`EDF`) runtime budget for 60 FPS display composition,
// GameBoy / CHIP-8 emulators, and isochronous audio pipelines.
struct DeadlineBudget {
  foundation::Duration runtime{foundation::Duration::zero()};
  foundation::Duration period{foundation::Duration::zero()};
  foundation::Duration deadline{foundation::Duration::zero()};

  [[nodiscard]] static constexpr DeadlineBudget for_frame_rate(
      std::uint32_t frames_per_second, foundation::Duration runtime_budget) noexcept {
    if (frames_per_second == 0U) {
      return DeadlineBudget{};
    }
    const foundation::Duration frame_period =
        foundation::Duration::from_nanoseconds(1'000'000'000LL / frames_per_second);
    return DeadlineBudget{runtime_budget, frame_period, frame_period};
  }

  [[nodiscard]] constexpr bool is_valid() const noexcept {
    return runtime.nanoseconds() > 0 && !period.is_infinite() &&
           runtime.nanoseconds() <= deadline.nanoseconds() &&
           deadline.nanoseconds() <= period.nanoseconds();
  }

  [[nodiscard]] constexpr std::uint32_t utilization_permille() const noexcept {
    if (!is_valid()) {
      return 0U;
    }
    return static_cast<std::uint32_t>((runtime.nanoseconds() * 1000LL) / period.nanoseconds());
  }

  [[nodiscard]] constexpr bool operator==(const DeadlineBudget&) const noexcept = default;
};

struct ThreadSnapshot {
  static constexpr std::size_t kMaxThreadNameBytes = 23;

  ThreadId thread_id{};
  std::uint32_t owner_process_raw_id{0};
  ThreadExecutionState state{ThreadExecutionState::Created};
  CpuCoreAffinity affinity{CpuCoreAffinity::Any};
  ThreadPriority base_priority{ThreadPriority::Normal};
  std::uint8_t effective_priority{static_cast<std::uint8_t>(ThreadPriority::Normal)};
  std::uint32_t stack_size_bytes{0};
  std::uint32_t stack_high_water_bytes{0};
  foundation::Duration cpu_time{foundation::Duration::zero()};
  foundation::StaticString<kMaxThreadNameBytes> name{};
};

// Fluent configuration builder for `Thread::spawn`.
class ThreadSpawnConfig {
 public:
  static constexpr std::uint32_t kDefaultStackSizeBytes = 16U * 1024U;
  static constexpr std::size_t kMaxThreadNameBytes = 23;

  ThreadSpawnConfig() noexcept = default;

  ThreadSpawnConfig& set_name(std::string_view thread_name) noexcept {
    name_.assign(thread_name);
    return *this;
  }

  ThreadSpawnConfig& set_stack_size(std::uint32_t bytes) noexcept {
    stack_size_bytes_ = bytes;
    return *this;
  }

  ThreadSpawnConfig& set_priority(ThreadPriority target_priority) noexcept {
    priority_ = target_priority;
    return *this;
  }

  ThreadSpawnConfig& set_affinity(CpuCoreAffinity target_affinity) noexcept {
    affinity_ = target_affinity;
    return *this;
  }

  ThreadSpawnConfig& set_discipline(SchedulingDiscipline target_discipline) noexcept {
    discipline_ = target_discipline;
    return *this;
  }

  ThreadSpawnConfig& set_deadline_budget(DeadlineBudget budget) noexcept {
    discipline_ = SchedulingDiscipline::EarliestDeadlineFirst;
    deadline_budget_ = budget;
    return *this;
  }

  [[nodiscard]] std::string_view name() const noexcept { return name_.view(); }
  [[nodiscard]] constexpr std::uint32_t stack_size_bytes() const noexcept {
    return stack_size_bytes_;
  }
  [[nodiscard]] constexpr ThreadPriority priority() const noexcept { return priority_; }
  [[nodiscard]] constexpr CpuCoreAffinity affinity() const noexcept { return affinity_; }
  [[nodiscard]] constexpr SchedulingDiscipline discipline() const noexcept { return discipline_; }
  [[nodiscard]] const foundation::Optional<DeadlineBudget>& deadline_budget() const noexcept {
    return deadline_budget_;
  }

 private:
  foundation::StaticString<kMaxThreadNameBytes> name_{};
  std::uint32_t stack_size_bytes_{kDefaultStackSizeBytes};
  ThreadPriority priority_{ThreadPriority::Normal};
  CpuCoreAffinity affinity_{CpuCoreAffinity::GeneralCore1};
  SchedulingDiscipline discipline_{SchedulingDiscipline::RoundRobin};
  foundation::Optional<DeadlineBudget> deadline_budget_{};
};

// Static operations scoped to the currently executing thread (including `.gbx` main threads).
class CurrentThread {
 public:
  CurrentThread() = delete;

  [[nodiscard]] static ThreadId id() noexcept;
  [[nodiscard]] static BorrowedHandle handle() noexcept;

  static void yield() noexcept;
  [[nodiscard]] static foundation::Status sleep_for(foundation::Duration duration) noexcept;
  [[nodiscard]] static foundation::Status sleep_until(foundation::Deadline deadline) noexcept;

  [[nodiscard]] static foundation::Status set_priority(ThreadPriority new_priority) noexcept;
  [[nodiscard]] static foundation::Status set_affinity(CpuCoreAffinity new_affinity) noexcept;
  [[nodiscard]] static foundation::Status set_scheduling_discipline(
      SchedulingDiscipline discipline) noexcept;

  // Switches the calling thread (e.g. `.gbx` main UI/audio/emulator thread) to EDF scheduling.
  [[nodiscard]] static foundation::Status set_deadline_schedule(
      const DeadlineBudget& budget) noexcept;

  // Arms, disarms, or pets the calling thread's kernel liveness watchdog.
  [[nodiscard]] static foundation::Status arm_watchdog(
      foundation::Duration timeout,
      WatchdogTimeoutPolicy policy = WatchdogTimeoutPolicy::TerminateProcess) noexcept;
  [[nodiscard]] static foundation::Status disarm_watchdog() noexcept;
  [[nodiscard]] static foundation::Status pet_watchdog() noexcept;

  [[nodiscard]] static bool is_cancel_requested() noexcept;
  [[nodiscard]] static foundation::Expected<ThreadSnapshot> inspect() noexcept;
};

// Move-only RAII handle to a kernel Thread within a process.
// Releasing or destroying `Thread` detaches the handle safely without terminating execution;
// call `join()` or `co_await async_join(...)` to synchronize on thread completion and exit status.
class Thread {
 public:
  using EntryCallback = foundation::InlineFunction<std::int32_t(), 32>;

  Thread() noexcept = default;
  Thread(DescriptorHandle thread_handle, ThreadId assigned_id) noexcept
      : handle_(std::move(thread_handle)), id_(assigned_id) {}

  Thread(const Thread&) = delete;
  Thread& operator=(const Thread&) = delete;

  Thread(Thread&& other) noexcept
      : handle_(std::move(other.handle_)),
        id_(std::exchange(other.id_, ThreadId::invalid())) {}

  Thread& operator=(Thread&& other) noexcept {
    if (this != &other) {
      handle_ = std::move(other.handle_);
      id_ = std::exchange(other.id_, ThreadId::invalid());
    }
    return *this;
  }

  ~Thread() noexcept = default;

  [[nodiscard]] static foundation::Expected<Thread> spawn(
      EntryCallback entry_point, const ThreadSpawnConfig& config = {}) noexcept;

  [[nodiscard]] bool is_valid() const noexcept { return handle_.is_valid(); }
  [[nodiscard]] bool is_joinable() const noexcept { return handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_valid(); }
  [[nodiscard]] ThreadId id() const noexcept { return id_; }
  [[nodiscard]] BorrowedHandle handle() const noexcept { return handle_.borrow(); }
  [[nodiscard]] DescriptorHandle release_handle() noexcept {
    id_ = ThreadId::invalid();
    return std::move(handle_);
  }

  void detach() noexcept {
    (void)handle_.reset();
    id_ = ThreadId::invalid();
  }

  [[nodiscard]] foundation::Status set_priority(ThreadPriority new_priority) const noexcept;
  [[nodiscard]] foundation::Status set_affinity(CpuCoreAffinity new_affinity) const noexcept;
  [[nodiscard]] foundation::Status set_scheduling_discipline(
      SchedulingDiscipline discipline) const noexcept;

  // Switches this thread to Earliest-Deadline-First (`EDF`) scheduling with `budget`.
  [[nodiscard]] foundation::Status set_deadline_schedule(
      const DeadlineBudget& budget) const noexcept;

  // Arms a per-thread liveness watchdog requiring periodic `pet_watchdog()` within `timeout`.
  [[nodiscard]] foundation::Status arm_watchdog(
      foundation::Duration timeout,
      WatchdogTimeoutPolicy policy = WatchdogTimeoutPolicy::TerminateProcess) const noexcept;

  [[nodiscard]] foundation::Status disarm_watchdog() const noexcept;
  [[nodiscard]] foundation::Status pet_watchdog() const noexcept;

  [[nodiscard]] foundation::Status suspend() const noexcept;
  [[nodiscard]] foundation::Status resume() const noexcept;

  // Sets the cooperative cancellation flag and unblocks interruptible kernel waits on this thread.
  [[nodiscard]] foundation::Status request_cancel() const noexcept;

  // Blocks until the thread exits (`WaitSignal::ChildExited`) or `deadline` expires,
  // returning the thread's 32-bit exit code and closing this handle on completion.
  [[nodiscard]] foundation::Expected<std::int32_t> join(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  // Non-blocking C++20 coroutine join registered directly on `event_loop` (`-fno-rtti`).
  [[nodiscard]] coroutines::Task<foundation::Expected<std::int32_t>> async_join(
      EventLoop& event_loop,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<std::int32_t>> async_join(
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      coroutines::IAsyncExecutor* executor = nullptr) noexcept;

  [[nodiscard]] foundation::Expected<ThreadSnapshot> inspect_thread() const noexcept;

 private:
  DescriptorHandle handle_{};
  ThreadId id_{};
};

static_assert(DeadlineBudget::for_frame_rate(60, foundation::Duration::from_milliseconds(8))
                  .is_valid());
static_assert(!DeadlineBudget{foundation::Duration::from_milliseconds(20),
                              foundation::Duration::from_milliseconds(16),
                              foundation::Duration::from_milliseconds(16)}
                   .is_valid());

}  // namespace gbx::api::system
