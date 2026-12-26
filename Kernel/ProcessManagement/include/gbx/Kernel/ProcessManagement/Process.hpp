/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Process Management)
 * Module: GbxKernelProcess
 * File:   Process.hpp
 *
 * Hardware-independent World1 process container owning an AddressSpace, TLSF
 * user heap handle, capability profile, handle table, lifecycle event ring,
 * and intrusive thread list. Decoupled from ELF/.gbx/.gbdl formats and ISA.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Kernel/Abi/Core/Capabilities.h"
#include "gbx/Kernel/Abi/Core/CrashReport.h"
#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/SecurityIdentity.h"
#include "gbx/Kernel/Abi/ProcessManagement/ProcessLifecycle.h"
#include "gbx/Kernel/Abi/ProcessManagement/ProcessTypes.h"
#include "gbx/Kernel/Abi/ProcessManagement/ResourceAccounting.h"
#include "gbx/Foundation/IntrusiveList.hpp"
#include "gbx/Foundation/LockFreeRingBuffer.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Kernel/MemoryManagement/AddressSpace.hpp"
#include "gbx/Kernel/ProcessManagement/HandleTable.hpp"
#include "gbx/Kernel/ProcessManagement/KernelObject.hpp"
#include "gbx/Kernel/ProcessManagement/Thread.hpp"
#include "gbx/MemoryManagement/TlsfAllocator.hpp"

namespace gbx::kernel::process {

class Job;
class Scheduler;

struct JobProcessListTag {};

/// Enforces 64-bit GbxCapabilityMask + fine-grained path/service/host/setting/intent scope rules.
class CapabilityEnforcer {
 public:
  void load_profile(const GbxCapabilityProfile& profile, GbxCapabilityMask job_ceiling) noexcept;
  void attenuate_mask(GbxCapabilityMask attenuation_ceiling) noexcept {
    profile_.mask &= attenuation_ceiling;
  }

  [[nodiscard]] foundation::Status require(GbxCapabilityMask capability) const noexcept;
  [[nodiscard]] foundation::Status require_scoped(GbxCapabilityMask capability,
                                                  GbxCapabilityScopeKind scope_kind,
                                                  std::string_view target,
                                                  std::uint8_t access_flags) const noexcept;
  [[nodiscard]] GbxCapabilityMask effective_mask() const noexcept { return profile_.mask; }
  [[nodiscard]] const GbxCapabilityProfile& profile() const noexcept { return profile_; }

 private:
  GbxCapabilityProfile profile_{};
};

/// Pure hardware-independent execution container decoupled from binary formats and CPU registers.
/// Binary loading is performed externally by Kernel/ImageLoader into this Process's AddressSpace.
class Process : public KernelObject, public foundation::IntrusiveListNode<JobProcessListTag> {
 public:
  static constexpr std::size_t kLifecycleEventQueueCapacity = 8;

  Process(GbxKernelObjectId object_id, GbxProcessId process_id, Job* parent_job) noexcept
      : KernelObject(object_id, GBX_OBJ_PROCESS),
        process_id_(process_id),
        parent_job_(parent_job),
        address_space_(process_id) {}

  [[nodiscard]] GbxProcessId process_id() const noexcept { return process_id_; }
  [[nodiscard]] Job* parent_job() const noexcept { return parent_job_; }
  [[nodiscard]] GbxProcessState state() const noexcept {
    foundation::ScopedLock guard(lock_);
    return state_;
  }

  [[nodiscard]] memory::AddressSpace& address_space() noexcept { return address_space_; }
  [[nodiscard]] const memory::AddressSpace& address_space() const noexcept {
    return address_space_;
  }
  [[nodiscard]] gbx::memory::TlsfAllocator& user_heap() noexcept { return user_heap_; }
  [[nodiscard]] const gbx::memory::TlsfAllocator& user_heap() const noexcept { return user_heap_; }
  [[nodiscard]] HandleTable& handle_table() noexcept { return handle_table_; }
  [[nodiscard]] const HandleTable& handle_table() const noexcept { return handle_table_; }
  [[nodiscard]] CapabilityEnforcer& capabilities() noexcept { return capabilities_; }
  [[nodiscard]] const CapabilityEnforcer& capabilities() const noexcept { return capabilities_; }

  [[nodiscard]] const GbxSecurityContext& security_context() const noexcept {
    return security_context_;
  }
  [[nodiscard]] const GbxResourceLimits& resource_limits() const noexcept {
    return resource_limits_;
  }
  [[nodiscard]] GbxProcessIoAccounting& io_accounting() noexcept { return io_accounting_; }
  [[nodiscard]] const GbxProcessIoAccounting& io_accounting() const noexcept {
    return io_accounting_;
  }

  // Executable image identity and kernel policy flags.
  void configure_identity(std::string_view image_id, bool privileged_daemon,
                          bool checkpoint_capable) noexcept {
    foundation::ScopedLock guard(lock_);
    image_identifier_.assign(image_id);
    is_privileged_daemon_ = privileged_daemon;
    supports_checkpoint_ = checkpoint_capable;
  }

  [[nodiscard]] std::string_view image_identifier() const noexcept {
    return image_identifier_.view();
  }
  [[nodiscard]] bool is_privileged_daemon() const noexcept { return is_privileged_daemon_; }
  [[nodiscard]] bool supports_checkpoint() const noexcept { return supports_checkpoint_; }

  void mark_started(foundation::MonotonicTime now) noexcept {
    foundation::ScopedLock guard(lock_);
    start_time_ = now;
    last_active_time_ = now;
  }

  void mark_active(foundation::MonotonicTime now) noexcept {
    foundation::ScopedLock guard(lock_);
    last_active_time_ = now;
  }

  [[nodiscard]] foundation::MonotonicTime start_time() const noexcept { return start_time_; }
  [[nodiscard]] foundation::MonotonicTime last_active_time() const noexcept {
    foundation::ScopedLock guard(lock_);
    return last_active_time_;
  }
  [[nodiscard]] std::int32_t exit_code() const noexcept {
    foundation::ScopedLock guard(lock_);
    return exit_code_;
  }

  void set_security_context(const GbxSecurityContext& ctx) noexcept { security_context_ = ctx; }
  void set_resource_limits(const GbxResourceLimits& limits) noexcept {
    resource_limits_ = limits;
    handle_table_.set_handle_limit(limits.max_handles);
  }

  // Per-process DMA scatter-gather pinning quota accounting.
  [[nodiscard]] std::size_t& pinned_dma_bytes_counter() noexcept { return pinned_dma_bytes_; }
  [[nodiscard]] std::size_t pinned_dma_bytes() const noexcept { return pinned_dma_bytes_; }

  // Structured World1 lifecycle event delivery (Foreground/Background/Checkpoint/MemoryPressure).
  [[nodiscard]] foundation::Status enqueue_lifecycle_event(
      const GbxLifecycleEvent& lifecycle_event) noexcept {
    if (!lifecycle_events_.try_push(lifecycle_event)) {
      return foundation::StatusCode::QueueFull;
    }
    GbxSignalMask signal_bits = GBX_SIGNAL_READABLE;
    if (lifecycle_event.kind == GBX_LIFECYCLE_REQUEST_SUSPEND_CHECKPOINT) {
      signal_bits |= GBX_SIGNAL_SUSPEND_REQUESTED;
    } else if (lifecycle_event.kind == GBX_LIFECYCLE_MEMORY_PRESSURE_CHANGED) {
      signal_bits |= (lifecycle_event.param0 >= GBX_PRESSURE_CRITICAL)
                         ? GBX_SIGNAL_MEMORY_PRESSURE_CRITICAL
                         : GBX_SIGNAL_MEMORY_PRESSURE_LOW;
    }
    update_signals(GBX_SIGNAL_NONE, signal_bits);
    return foundation::Status::ok();
  }

  [[nodiscard]] bool pop_lifecycle_event(GbxLifecycleEvent& out_event) noexcept {
    const bool popped = lifecycle_events_.try_pop(out_event);
    if (lifecycle_events_.empty()) {
      update_signals(GBX_SIGNAL_READABLE, GBX_SIGNAL_NONE);
    }
    return popped;
  }

  // Debugger / Crash exception channel binding.
  void set_exception_channel(foundation::ReferencePointer<KernelObject> channel) noexcept {
    foundation::ScopedLock guard(lock_);
    exception_channel_ = std::move(channel);
  }
  [[nodiscard]] foundation::ReferencePointer<KernelObject> exception_channel() const noexcept {
    foundation::ScopedLock guard(lock_);
    return exception_channel_;
  }

  // Thread containment & coordinated process suspend/resume/cancellation.
  [[nodiscard]] foundation::Status attach_thread(Thread& thread) noexcept;
  [[nodiscard]] foundation::Status detach_thread(Thread& thread) noexcept;
  [[nodiscard]] std::size_t thread_count() const noexcept {
    foundation::ScopedLock guard(lock_);
    return threads_.size();
  }
  [[nodiscard]] Thread* main_thread() noexcept {
    foundation::ScopedLock guard(lock_);
    return threads_.front();
  }

  void request_cancel_all_threads() noexcept;
  void suspend_all_threads(Scheduler& scheduler) noexcept;
  void resume_all_threads(Scheduler& scheduler) noexcept;

  /// Deterministic state machine transition (validating allowed lifecycle edges).
  [[nodiscard]] foundation::Status transition_state(GbxProcessState next_state) noexcept;
  [[nodiscard]] foundation::Status handle_fault(const GbxCrashMinidump& dump) noexcept;
  void reclaim_memory_for_checkpoint() noexcept;
  void terminate_and_reclaim(std::int32_t final_exit_code) noexcept;

  [[nodiscard]] GbxProcessInfo query_info() const noexcept;
  void destroy_self() noexcept override;

 private:
  mutable foundation::SpinLock lock_{};
  GbxProcessId process_id_{0};
  Job* parent_job_{nullptr};
  GbxProcessState state_{GBX_PROCESS_CREATED};
  bool is_privileged_daemon_{false};
  bool supports_checkpoint_{true};
  std::int32_t exit_code_{0};
  std::size_t pinned_dma_bytes_{0};
  foundation::MonotonicTime start_time_{};
  foundation::MonotonicTime last_active_time_{};
  foundation::StaticString<31> image_identifier_{};

  memory::AddressSpace address_space_;
  gbx::memory::TlsfAllocator user_heap_{};
  HandleTable handle_table_{};
  CapabilityEnforcer capabilities_{};
  GbxSecurityContext security_context_{
      sizeof(GbxSecurityContext), 0, GBX_SECURITY_DOMAIN_DEFAULT, 0, 0, 0, 0};
  GbxResourceLimits resource_limits_{sizeof(GbxResourceLimits), 0, 0, 0, 0, 64, 32, 8, 1000};
  GbxProcessIoAccounting io_accounting_{sizeof(GbxProcessIoAccounting), 0, 0, 0, 0, 0, 0, 0, 0};
  foundation::LockFreeRingBuffer<GbxLifecycleEvent, kLifecycleEventQueueCapacity>
      lifecycle_events_{};
  foundation::ReferencePointer<KernelObject> exception_channel_{};
  foundation::IntrusiveList<Thread, ProcessThreadListTag> threads_{};
};

}  // namespace gbx::kernel::process
