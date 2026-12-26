/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Process Management)
 * Module: GbxKernelProcess
 * File:   Thread.hpp
 *
 * Hardware-independent schedulable Thread kernel object participating in
 * intrusive process, run-queue, wait-queue, and timer lists. Accesses CPU
 * register state strictly through architecture::ThreadContextHandle.
 */

#pragma once

#include <cstdint>
#include <string_view>

#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/Timer.h"
#include "gbx/Kernel/Abi/ProcessManagement/ProcessTypes.h"
#include "gbx/Kernel/Abi/ProcessManagement/ResourceAccounting.h"
#include "gbx/Foundation/IntrusiveList.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Kernel/Architecture/CoprocessorContext.hpp"
#include "gbx/Kernel/Architecture/ThreadContext.hpp"
#include "gbx/Kernel/ProcessManagement/KernelObject.hpp"

namespace gbx::kernel::process {

class Process;
class PriorityInheritanceMutex;

struct ProcessThreadListTag {};
struct SchedulerRunQueueTag {};
struct WaitQueueListTag {};
struct TimerWheelListTag {};

/// Hardware-independent schedulable Thread entity.
/// Never owns or inspects CPU register frames directly; hardware context is accessed strictly
/// through architecture::ThreadContextHandle & architecture::IThreadContextBackend.
class Thread : public KernelObject,
               public foundation::IntrusiveListNode<ProcessThreadListTag>,
               public foundation::IntrusiveListNode<SchedulerRunQueueTag>,
               public foundation::IntrusiveListNode<WaitQueueListTag>,
               public foundation::IntrusiveListNode<TimerWheelListTag> {
 public:
  Thread(GbxKernelObjectId object_id, GbxThreadId thread_id, Process* owner_process,
         GbxCoreAffinity affinity, std::uint8_t base_priority,
         architecture::ThreadContextHandle context_handle,
         std::string_view initial_name = {}) noexcept
      : KernelObject(object_id, GBX_OBJ_THREAD),
        thread_id_(thread_id),
        owner_process_(owner_process),
        affinity_(affinity),
        base_priority_(base_priority <= GBX_PRIORITY_MAX ? base_priority : GBX_PRIORITY_MAX),
        effective_priority_(base_priority <= GBX_PRIORITY_MAX ? base_priority : GBX_PRIORITY_MAX),
        context_handle_(context_handle) {
    name_.assign(initial_name);
  }

  [[nodiscard]] GbxThreadId thread_id() const noexcept { return thread_id_; }
  [[nodiscard]] Process* owner_process() const noexcept { return owner_process_; }
  [[nodiscard]] GbxThreadState state() const noexcept { return state_; }
  [[nodiscard]] GbxCoreAffinity affinity() const noexcept { return affinity_; }
  [[nodiscard]] std::uint8_t base_priority() const noexcept { return base_priority_; }
  [[nodiscard]] std::uint8_t inherited_priority() const noexcept { return inherited_priority_; }
  [[nodiscard]] std::uint8_t effective_priority() const noexcept { return effective_priority_; }
  [[nodiscard]] std::uint8_t current_core() const noexcept { return current_core_; }
  [[nodiscard]] std::int32_t exit_code() const noexcept { return exit_code_; }
  [[nodiscard]] std::string_view name() const noexcept { return name_.view(); }
  [[nodiscard]] foundation::Deadline wakeup_deadline() const noexcept { return wakeup_deadline_; }
  [[nodiscard]] foundation::Status wake_status() const noexcept { return wake_status_; }

  [[nodiscard]] architecture::ThreadContextHandle& context_handle() noexcept {
    return context_handle_;
  }
  [[nodiscard]] const architecture::ThreadContextHandle& context_handle() const noexcept {
    return context_handle_;
  }

  void set_name(std::string_view thread_name) noexcept { name_.assign(thread_name); }
  void set_state(GbxThreadState next_state) noexcept { state_ = next_state; }
  void set_current_core(std::uint8_t core_index) noexcept { current_core_ = core_index; }
  void set_wakeup_deadline(foundation::Deadline deadline) noexcept { wakeup_deadline_ = deadline; }
  void set_wake_status(foundation::Status completion) noexcept { wake_status_ = completion; }

  [[nodiscard]] foundation::Status set_affinity(GbxCoreAffinity new_affinity) noexcept {
    if (new_affinity > GBX_CORE_1_GENERAL) {
      return foundation::StatusCode::InvalidArgument;
    }
    affinity_ = new_affinity;
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status set_base_priority(std::uint8_t new_base_priority) noexcept {
    if (new_base_priority > GBX_PRIORITY_MAX) {
      return foundation::StatusCode::InvalidArgument;
    }
    base_priority_ = new_base_priority;
    effective_priority_ =
        (inherited_priority_ > base_priority_) ? inherited_priority_ : base_priority_;
    return foundation::Status::ok();
  }

  void set_effective_priority(std::uint8_t priority) noexcept {
    effective_priority_ = (priority <= GBX_PRIORITY_MAX) ? priority : GBX_PRIORITY_MAX;
  }

  void apply_inherited_priority(std::uint8_t boosted_priority) noexcept {
    const std::uint8_t clamped =
        (boosted_priority <= GBX_PRIORITY_MAX) ? boosted_priority : GBX_PRIORITY_MAX;
    if (clamped > inherited_priority_) {
      inherited_priority_ = clamped;
    }
    effective_priority_ =
        (inherited_priority_ > base_priority_) ? inherited_priority_ : base_priority_;
  }

  void clear_inherited_priority() noexcept {
    inherited_priority_ = 0;
    effective_priority_ = base_priority_;
  }

  void set_tls_base_address(std::uintptr_t tls_base) noexcept { tls_base_address_ = tls_base; }
  [[nodiscard]] std::uintptr_t tls_base_address() const noexcept { return tls_base_address_; }

  [[nodiscard]] foundation::Status set_scheduling_policy(
      GbxSchedulingPolicy policy,
      const GbxDeadlineScheduleParams* edf_params = nullptr) noexcept {
    if (policy == GBX_SCHED_EARLIEST_DEADLINE_FIRST) {
      if (edf_params == nullptr || edf_params->period_ns == 0 ||
          edf_params->runtime_budget_ns == 0 ||
          edf_params->runtime_budget_ns > edf_params->period_ns) {
        return foundation::StatusCode::InvalidArgument;
      }
      edf_params_ = *edf_params;
    }
    scheduling_policy_ = policy;
    return foundation::Status::ok();
  }
  [[nodiscard]] GbxSchedulingPolicy scheduling_policy() const noexcept {
    return scheduling_policy_;
  }
  [[nodiscard]] const GbxDeadlineScheduleParams& edf_schedule_params() const noexcept {
    return edf_params_;
  }

  // Timeslice & CPU accounting.
  [[nodiscard]] foundation::Duration timeslice_remaining() const noexcept {
    return timeslice_remaining_;
  }
  void replenish_timeslice(foundation::Duration quantum) noexcept {
    timeslice_remaining_ = quantum;
  }
  void account_cpu_time(foundation::Duration delta) noexcept {
    cpu_time_ = foundation::Duration::from_nanoseconds(cpu_time_.nanoseconds() +
                                                       delta.nanoseconds());
  }
  [[nodiscard]] foundation::Duration cpu_time() const noexcept { return cpu_time_; }

  // Per-thread watchdog enforcement (triggers GBX_FAULT_WATCHDOG_TIMEOUT when expired).
  [[nodiscard]] foundation::Status configure_watchdog(const GbxWatchdogConfig& config,
                                                      foundation::MonotonicTime now) noexcept {
    if (config.timeout_ms == 0) {
      watchdog_timeout_ = foundation::Duration::zero();
      watchdog_deadline_ = foundation::Deadline::infinite();
      watchdog_kill_on_timeout_ = false;
      return foundation::Status::ok();
    }
    watchdog_timeout_ = foundation::Duration::from_milliseconds(config.timeout_ms);
    watchdog_kill_on_timeout_ = (config.kill_on_timeout != 0U);
    watchdog_deadline_ = foundation::Deadline::after(now, watchdog_timeout_);
    return foundation::Status::ok();
  }

  void pet_watchdog(foundation::MonotonicTime now) noexcept {
    if (watchdog_timeout_.nanoseconds() > 0) {
      watchdog_deadline_ = foundation::Deadline::after(now, watchdog_timeout_);
    }
  }

  [[nodiscard]] bool is_watchdog_expired(foundation::MonotonicTime now) const noexcept {
    return !watchdog_deadline_.is_infinite() && watchdog_deadline_.is_expired(now);
  }
  [[nodiscard]] bool watchdog_kills_on_timeout() const noexcept {
    return watchdog_kill_on_timeout_;
  }
  [[nodiscard]] foundation::Deadline watchdog_deadline() const noexcept {
    return watchdog_deadline_;
  }

  // Cooperative & blocking cancellation + lifecycle transitions.
  void request_cancellation() noexcept { cancellation_requested_ = true; }
  void clear_cancellation() noexcept { cancellation_requested_ = false; }
  [[nodiscard]] bool is_cancellation_requested() const noexcept { return cancellation_requested_; }

  void mark_exited(std::int32_t final_exit_code) noexcept {
    exit_code_ = final_exit_code;
    state_ = GBX_THREAD_DEAD;
    blocked_mutex_ = nullptr;
    ipc_server_target_ = nullptr;
    futex_wait_address_ = 0;
    update_signals(GBX_SIGNAL_NONE, GBX_SIGNAL_TERMINATED);
  }

  [[nodiscard]] bool is_alive() const noexcept { return state_ != GBX_THREAD_DEAD; }

  // Tracks blocking edges for Priority Inheritance across PiMutex, Futex, and QNX-style IPC.
  [[nodiscard]] PriorityInheritanceMutex* blocked_mutex() const noexcept { return blocked_mutex_; }
  [[nodiscard]] Thread* ipc_server_target() const noexcept { return ipc_server_target_; }
  void set_blocked_mutex(PriorityInheritanceMutex* mutex) noexcept { blocked_mutex_ = mutex; }
  void set_ipc_server_target(Thread* server) noexcept { ipc_server_target_ = server; }

  void set_futex_wait_target(GbxProcessId owner_pid, std::uintptr_t futex_addr) noexcept {
    futex_wait_process_id_ = owner_pid;
    futex_wait_address_ = futex_addr;
  }
  [[nodiscard]] GbxProcessId futex_wait_process_id() const noexcept {
    return futex_wait_process_id_;
  }
  [[nodiscard]] std::uintptr_t futex_wait_address() const noexcept { return futex_wait_address_; }

  [[nodiscard]] architecture::CoprocessorMask dirty_coprocessors() const noexcept {
    return dirty_coprocessors_;
  }
  void mark_coprocessor_dirty(architecture::CoprocessorMask mask) noexcept {
    dirty_coprocessors_ |= mask;
  }
  void clear_dirty_coprocessors() noexcept {
    dirty_coprocessors_ = architecture::kCoprocessorNone;
  }

  [[nodiscard]] GbxThreadInfo query_info() const noexcept;
  void destroy_self() noexcept override;

 private:
  GbxThreadId thread_id_{0};
  Process* owner_process_{nullptr};
  GbxThreadState state_{GBX_THREAD_CREATED};
  GbxCoreAffinity affinity_{GBX_CORE_1_GENERAL};
  std::uint8_t base_priority_{GBX_PRIORITY_NORMAL};
  std::uint8_t effective_priority_{GBX_PRIORITY_NORMAL};
  std::uint8_t inherited_priority_{0};
  std::uint8_t current_core_{1};
  std::int32_t exit_code_{0};
  GbxSchedulingPolicy scheduling_policy_{GBX_SCHED_FIXED_PRIORITY_ROUND_ROBIN};
  bool cancellation_requested_{false};
  bool watchdog_kill_on_timeout_{false};
  architecture::CoprocessorMask dirty_coprocessors_{architecture::kCoprocessorNone};
  std::uintptr_t tls_base_address_{0};
  GbxProcessId futex_wait_process_id_{0};
  std::uintptr_t futex_wait_address_{0};
  foundation::Status wake_status_{foundation::StatusCode::Ok};
  GbxDeadlineScheduleParams edf_params_{};
  foundation::Duration timeslice_remaining_{foundation::Duration::from_milliseconds(10)};
  architecture::ThreadContextHandle context_handle_{};
  foundation::Deadline wakeup_deadline_{foundation::Deadline::infinite()};
  foundation::Duration cpu_time_{foundation::Duration::zero()};
  foundation::Duration watchdog_timeout_{foundation::Duration::zero()};
  foundation::Deadline watchdog_deadline_{foundation::Deadline::infinite()};
  PriorityInheritanceMutex* blocked_mutex_{nullptr};
  Thread* ipc_server_target_{nullptr};
  foundation::StaticString<23> name_{};
};

}  // namespace gbx::kernel::process
