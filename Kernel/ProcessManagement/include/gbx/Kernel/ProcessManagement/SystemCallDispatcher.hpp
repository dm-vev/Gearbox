/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Process Management)
 * Module: GbxKernelProcess
 * File:   SystemCallDispatcher.hpp
 *
 * Central World1 -> World0 syscall call-gate dispatcher. Validates capabilities,
 * handle rights, and overflow-checked user buffers, routes calls across kernel
 * domains via pluggable handlers, and records denials in a lock-free audit ring.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Kernel/Abi/Core/SecurityIdentity.h"
#include "gbx/Kernel/Abi/Core/SystemCallGate.h"
#include "gbx/Kernel/Abi/MemoryManagement/MemoryTypes.h"
#include "gbx/Foundation/CheckedMath.hpp"
#include "gbx/Foundation/LockFreeRingBuffer.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Kernel/Architecture/ArchitectureClock.hpp"
#include "gbx/Kernel/Architecture/SystemCallTrampoline.hpp"
#include "gbx/Kernel/MemoryManagement/MemoryManager.hpp"
#include "gbx/Kernel/ProcessManagement/CheckpointManager.hpp"
#include "gbx/Kernel/ProcessManagement/ExceptionDispatcher.hpp"
#include "gbx/Kernel/ProcessManagement/FutexTable.hpp"
#include "gbx/Kernel/ProcessManagement/Process.hpp"
#include "gbx/Kernel/ProcessManagement/Scheduler.hpp"
#include "gbx/Kernel/ProcessManagement/Thread.hpp"
#include "gbx/Kernel/ProcessManagement/TimerObject.hpp"

namespace gbx::kernel::process {

/// Pluggable domain call handler interface allowing kernel subsystems (Messaging, VirtualFileSystem)
/// to register into SystemCallDispatcher without upward compile-time coupling.
class ISubsystemCallHandler {
 public:
  virtual ~ISubsystemCallHandler() = default;

  [[nodiscard]] virtual GbxStatus handle_syscall(Process& caller_process, Thread& caller_thread,
                                                 const GbxSystemCallFrame& frame,
                                                 std::uintptr_t& out_value0,
                                                 std::uintptr_t& out_value1) noexcept = 0;
};

/// Central hardware-independent World1 -> World0 Call Gate dispatcher.
/// Validates capabilities, handle rights, overflow-checked user pointer bounds via IUserMemoryAccess,
/// routes across kernel syscall domains, and records denied capability attempts to the audit ring.
class SystemCallDispatcher {
 public:
  static constexpr std::size_t kAuditRingCapacity = 64;
  static constexpr std::size_t kDomainTableSize =
      static_cast<std::size_t>(GBX_SYSCALL_DOMAIN_COUNT);

  SystemCallDispatcher(Scheduler& scheduler, memory::MemoryManager& memory_manager,
                       FutexTable& futex_table, const architecture::IArchitectureClock& clock,
                       const architecture::IUserMemoryAccess& user_memory) noexcept
      : scheduler_(scheduler),
        memory_manager_(memory_manager),
        futex_table_(futex_table),
        clock_(clock),
        user_memory_(user_memory) {}
  SystemCallDispatcher(const SystemCallDispatcher&) = delete;
  SystemCallDispatcher& operator=(const SystemCallDispatcher&) = delete;

  [[nodiscard]] foundation::Status register_domain_handler(
      GbxSystemCallDomain domain, ISubsystemCallHandler* handler) noexcept {
    const auto idx = static_cast<std::size_t>(domain);
    if (idx >= kDomainTableSize) {
      return foundation::StatusCode::OutOfRange;
    }
    foundation::ScopedLock guard(handler_table_lock_);
    domain_handlers_[idx] = handler;
    return foundation::Status::ok();
  }

  void attach_checkpoint_manager(CheckpointManager* checkpoint_mgr) noexcept {
    checkpoint_manager_ = checkpoint_mgr;
  }

  void attach_exception_dispatcher(ExceptionDispatcher* exception_disp) noexcept {
    exception_dispatcher_ = exception_disp;
  }

  void attach_timer_queue(TimerQueue* timers) noexcept { timer_queue_ = timers; }

  /// Overflow-checked validation that `[user_ptr, user_ptr + byte_length)` lies within
  /// `caller_process.address_space()` with `required_protection`.
  [[nodiscard]] foundation::Status validate_user_buffer(
      const Process& caller_process, std::uintptr_t user_ptr, std::size_t byte_length,
      GbxMemoryProtection required_protection) const noexcept {
    if (byte_length == 0) {
      return foundation::Status::ok();
    }
    if (user_ptr == 0 || !foundation::checked_add(user_ptr, byte_length).has_value()) {
      return foundation::StatusCode::InvalidVirtualAddress;
    }
    return caller_process.address_space().validate_user_access(user_ptr, byte_length,
                                                               required_protection);
  }

  [[nodiscard]] GbxStatus dispatch(Process& caller_process, Thread& caller_thread,
                                   const GbxSystemCallFrame& frame, std::uintptr_t& out_value0,
                                   std::uintptr_t& out_value1) noexcept;

  [[nodiscard]] bool pop_security_audit_record(GbxSecurityAuditRecord& out_record) noexcept {
    return audit_ring_.try_pop(out_record);
  }

  [[nodiscard]] std::size_t pending_audit_record_count() const noexcept {
    return audit_ring_.available_to_read();
  }

 private:
  void record_capability_denial(const Process& caller, std::uint16_t syscall_number,
                                GbxCapabilityMask missing_cap,
                                std::string_view target_resource) noexcept;

  Scheduler& scheduler_;
  memory::MemoryManager& memory_manager_;
  FutexTable& futex_table_;
  const architecture::IArchitectureClock& clock_;
  const architecture::IUserMemoryAccess& user_memory_;
  CheckpointManager* checkpoint_manager_{nullptr};
  ExceptionDispatcher* exception_dispatcher_{nullptr};
  TimerQueue* timer_queue_{nullptr};
  mutable foundation::SpinLock handler_table_lock_{};
  std::array<ISubsystemCallHandler*, kDomainTableSize> domain_handlers_{};
  foundation::LockFreeRingBuffer<GbxSecurityAuditRecord, kAuditRingCapacity> audit_ring_{};
};

}  // namespace gbx::kernel::process
