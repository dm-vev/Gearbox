/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Process Management)
 * Module: GbxKernelProcess
 * File:   Job.hpp
 *
 * Hierarchical resource and security policy container grouping child Jobs and
 * Processes via intrusive lists. Enforces monotonic policy tightening, memory
 * pressure broadcasting, OOM victim selection, and recursive tree termination.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/MemoryManagement/MemoryTypes.h"
#include "gbx/Kernel/Abi/ProcessManagement/ProcessTypes.h"
#include "gbx/Foundation/IntrusiveList.hpp"
#include "gbx/Foundation/ReferenceCounted.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Kernel/ProcessManagement/KernelObject.hpp"
#include "gbx/Kernel/ProcessManagement/Process.hpp"

namespace gbx::kernel::process {

struct ChildJobListTag {};

/// Hierarchical resource and policy container separating protected system jobs from
/// suspendable user application jobs.
class Job : public KernelObject, public foundation::IntrusiveListNode<ChildJobListTag> {
 public:
  Job(GbxKernelObjectId object_id, GbxJobId job_id, Job* parent, const GbxJobPolicy& policy) noexcept
      : KernelObject(object_id, GBX_OBJ_JOB),
        job_id_(job_id),
        parent_(parent),
        policy_(policy) {}

  [[nodiscard]] GbxJobId job_id() const noexcept { return job_id_; }
  [[nodiscard]] Job* parent() const noexcept { return parent_; }
  [[nodiscard]] const GbxJobPolicy& policy() const noexcept { return policy_; }
  [[nodiscard]] bool is_oom_protected() const noexcept { return policy_.oom_protected != 0U; }

  /// Monotonically tightens job resource/capability ceilings (cannot exceed parent Job's policy).
  [[nodiscard]] foundation::Status update_policy(const GbxJobPolicy& tightened_policy) noexcept;

  [[nodiscard]] foundation::Status attach_child_job(Job& child) noexcept;
  [[nodiscard]] foundation::Status detach_child_job(Job& child) noexcept;
  [[nodiscard]] foundation::Status attach_process(Process& process) noexcept;
  [[nodiscard]] foundation::Status detach_process(Process& process) noexcept;

  [[nodiscard]] Process* find_process(GbxProcessId target_process_id) noexcept;

  [[nodiscard]] std::size_t process_count() const noexcept {
    foundation::ScopedLock guard(lock_);
    return processes_.size();
  }
  [[nodiscard]] std::size_t child_job_count() const noexcept {
    foundation::ScopedLock guard(lock_);
    return child_jobs_.size();
  }

  void set_exception_channel(foundation::ReferencePointer<KernelObject> channel) noexcept {
    foundation::ScopedLock guard(lock_);
    exception_channel_ = std::move(channel);
  }
  [[nodiscard]] foundation::ReferencePointer<KernelObject> exception_channel() const noexcept {
    foundation::ScopedLock guard(lock_);
    return exception_channel_;
  }

  /// Broadcasts memory pressure trim notifications to non-oom-protected processes in this tree.
  [[nodiscard]] std::size_t broadcast_memory_pressure(
      GbxMemoryPressureLevel level, std::size_t target_reclaim_bytes,
      foundation::Deadline response_deadline) noexcept;

  /// Selects the least-recently-used background Process eligible for checkpointing under OOM.
  [[nodiscard]] Process* select_oom_suspend_victim() noexcept;

  /// Enumerates live and checkpointed ProcessInfo records across this Job containment tree.
  [[nodiscard]] std::size_t enumerate_processes(
      std::span<GbxProcessInfo> out_entries) const noexcept;

  /// Recursively terminates all processes and child jobs inside this containment tree.
  void kill_tree(std::int32_t exit_code) noexcept;

  [[nodiscard]] std::size_t aggregate_psram_used_bytes() const noexcept;
  void destroy_self() noexcept override;

 private:
  mutable foundation::SpinLock lock_{};
  GbxJobId job_id_{0};
  Job* parent_{nullptr};
  GbxJobPolicy policy_{};
  foundation::ReferencePointer<KernelObject> exception_channel_{};
  foundation::IntrusiveList<Job, ChildJobListTag> child_jobs_{};
  foundation::IntrusiveList<Process, JobProcessListTag> processes_{};
};

}  // namespace gbx::kernel::process
