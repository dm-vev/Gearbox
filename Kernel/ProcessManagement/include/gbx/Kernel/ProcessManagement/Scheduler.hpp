/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Process Management)
 * Module: GbxKernelProcess
 * File:   Scheduler.hpp
 *
 * Hardware-independent asymmetric preemptive tickless scheduler with O(1)
 * priority bitmaps, priority inheritance, and EDF support. Delegates context
 * switches, IPIs, and idle sleep strictly to Architecture interfaces.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "gbx/Kernel/Abi/Core/SystemInfo.h"
#include "gbx/Kernel/Abi/ProcessManagement/ProcessTypes.h"
#include "gbx/Foundation/BitSet.hpp"
#include "gbx/Foundation/IntrusiveList.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Kernel/Architecture/InterruptController.hpp"
#include "gbx/Kernel/Architecture/ThreadContext.hpp"
#include "gbx/Kernel/ProcessManagement/Thread.hpp"

namespace gbx::kernel::process {

/// O(1) priority run queue (32 priority levels) per CPU core.
class CoreRunQueue {
 public:
  static constexpr std::size_t kPriorityLevels = GBX_PRIORITY_MAX + 1;

  void enqueue(Thread& thread) noexcept;
  void remove(Thread& thread) noexcept;
  [[nodiscard]] Thread* dequeue_highest() noexcept;
  [[nodiscard]] bool empty() const noexcept { return ready_bitmap_.none(); }
  [[nodiscard]] std::uint8_t highest_priority() const noexcept;

 private:
  foundation::BitSet<kPriorityLevels> ready_bitmap_{};
  std::array<foundation::IntrusiveList<Thread, SchedulerRunQueueTag>, kPriorityLevels> queues_{};
};

/// Hardware-independent asymmetric preemptive tickless scheduler with Priority Inheritance and EDF.
/// Core 0 services realtime ISRs/DMA; Core 1 services general World1 processes and UI work.
/// Delegates context switches, cross-core IPIs, and sleep entry strictly to Architecture interfaces.
class Scheduler {
 public:
  static constexpr std::size_t kMaxCores = 2;

  Scheduler(architecture::IInterruptController& interrupts,
            architecture::IThreadContextBackend& context_backend,
            std::size_t active_core_count = kMaxCores) noexcept
      : interrupts_(interrupts),
        context_backend_(context_backend),
        active_core_count_(active_core_count <= kMaxCores ? active_core_count : kMaxCores) {}
  Scheduler(const Scheduler&) = delete;
  Scheduler& operator=(const Scheduler&) = delete;

  [[nodiscard]] std::size_t active_core_count() const noexcept { return active_core_count_; }
  [[nodiscard]] Thread* current_thread(std::uint8_t core_id) const noexcept;

  [[nodiscard]] foundation::Status make_ready(Thread& thread) noexcept;
  [[nodiscard]] foundation::Status block_current(Thread& thread, GbxThreadState reason,
                                                 foundation::Deadline deadline) noexcept;
  [[nodiscard]] foundation::Status unblock_thread(
      Thread& thread, foundation::Status wake_status = foundation::Status::ok()) noexcept;

  void yield_current(Thread& thread, foundation::MonotonicTime now) noexcept;
  [[nodiscard]] foundation::Status sleep_until(Thread& thread, foundation::Deadline deadline,
                                               foundation::MonotonicTime now) noexcept;

  // Suspension, cooperative/forced cancellation, and clean termination.
  [[nodiscard]] foundation::Status suspend_thread(Thread& thread) noexcept;
  [[nodiscard]] foundation::Status resume_thread(Thread& thread) noexcept;
  [[nodiscard]] foundation::Status cancel_thread(Thread& thread) noexcept;
  void terminate_thread(Thread& thread, std::int32_t exit_code,
                        foundation::MonotonicTime now) noexcept;

  void notify_priority_changed(Thread& thread, std::uint8_t new_effective_priority) noexcept;
  [[nodiscard]] foundation::Status migrate_thread_affinity(Thread& thread,
                                                           GbxCoreAffinity new_affinity) noexcept;

  [[nodiscard]] Thread* pick_next_for_core(std::uint8_t core_id,
                                           foundation::MonotonicTime now) noexcept;
  void reschedule_current_core(foundation::MonotonicTime now) noexcept;

  /// Wakes expired sleeping/timed-wait threads and detects expired per-thread watchdogs.
  [[nodiscard]] foundation::Deadline advance_timers(foundation::MonotonicTime now) noexcept;
  [[nodiscard]] foundation::Deadline next_tickless_wakeup_deadline() const noexcept;
  [[nodiscard]] bool can_enter_low_power_sleep() const noexcept;

  void record_interrupt(std::uint8_t core_id) noexcept;
  void record_light_sleep_entry(std::uint8_t core_id,
                                foundation::Duration sleep_duration) noexcept;
  [[nodiscard]] GbxCoreStats core_stats(std::uint8_t core_id) const noexcept;

 private:
  struct CoreState {
    mutable foundation::InterruptSafeSpinLock lock{};
    CoreRunQueue run_queue{};
    Thread* running_thread{nullptr};
    foundation::MonotonicTime last_dispatch_time{};
    GbxCoreStats stats{sizeof(GbxCoreStats), 0, 0, 0, 0, 0, 0};
  };

  architecture::IInterruptController& interrupts_;
  architecture::IThreadContextBackend& context_backend_;
  std::size_t active_core_count_{kMaxCores};
  std::array<CoreState, kMaxCores> cores_{};
  mutable foundation::InterruptSafeSpinLock timer_lock_{};
  foundation::IntrusiveList<Thread, TimerWheelListTag> sleeping_threads_{};
};

}  // namespace gbx::kernel::process
