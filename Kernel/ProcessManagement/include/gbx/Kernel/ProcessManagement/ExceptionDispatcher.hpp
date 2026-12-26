/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Process Management)
 * Module: GbxKernelProcess
 * File:   ExceptionDispatcher.hpp
 *
 * Hierarchical fault and exception dispatcher (Thread -> Process -> Job ->
 * persistent crash sink). Captures minidumps, isolates World1 faults from
 * sibling processes, and gates debugger memory access on capabilities/rights.
 */

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Kernel/Abi/Core/CrashReport.h"
#include "gbx/Kernel/Abi/ProcessManagement/Debugging.h"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Kernel/Architecture/SystemCallTrampoline.hpp"
#include "gbx/Kernel/Architecture/ThreadContext.hpp"
#include "gbx/Kernel/ProcessManagement/Job.hpp"
#include "gbx/Kernel/ProcessManagement/Process.hpp"
#include "gbx/Kernel/ProcessManagement/Scheduler.hpp"
#include "gbx/Kernel/ProcessManagement/Thread.hpp"

namespace gbx::kernel::process {

/// Persistent crash report storage sink decoupling ProcessManagement from concrete VFS drivers.
class ICrashReportSink {
 public:
  virtual ~ICrashReportSink() = default;
  [[nodiscard]] virtual foundation::Status write_crash_minidump(
      const GbxCrashMinidump& minidump) noexcept = 0;
};

/// Routes hardware/software faults through the hierarchical exception chain
/// (Thread -> Process -> Job -> persistent CrashLog), supports debugger memory inspection,
/// and isolates World1 faults so sibling processes continue uninterrupted.
class ExceptionDispatcher {
 public:
  explicit ExceptionDispatcher(const architecture::IThreadContextBackend& context_backend,
                               Scheduler* optional_scheduler = nullptr) noexcept
      : context_backend_(context_backend), scheduler_(optional_scheduler) {}
  ExceptionDispatcher(const ExceptionDispatcher&) = delete;
  ExceptionDispatcher& operator=(const ExceptionDispatcher&) = delete;

  void attach_scheduler(Scheduler* active_scheduler) noexcept { scheduler_ = active_scheduler; }

  void register_crash_sink(ICrashReportSink* crash_sink) noexcept {
    crash_sink_.store(crash_sink, std::memory_order_release);
  }

  void capture_minidump(const Thread& faulting_thread, GbxFaultReason reason,
                        std::uintptr_t fault_address, std::uint32_t core_id,
                        foundation::MonotonicTime now,
                        GbxCrashMinidump& out_minidump) const noexcept;

  [[nodiscard]] foundation::Status dispatch_fault(Thread& faulting_thread,
                                                  GbxFaultReason reason,
                                                  std::uintptr_t fault_address,
                                                  std::uint32_t core_id,
                                                  foundation::MonotonicTime now) noexcept;

  [[nodiscard]] foundation::Status resolve_exception(Thread& suspended_thread,
                                                     GbxExceptionDisposition disposition) noexcept;

  /// Debugger cross-process memory read/write gated on GBX_CAP_PROCESS_DEBUG + GBX_RIGHT_CONTROL.
  [[nodiscard]] foundation::Expected<std::size_t> read_process_memory(
      const Process& debugger_process, const Process& target_process,
      std::uintptr_t remote_address, std::span<std::uint8_t> out_buffer,
      const architecture::IUserMemoryAccess& user_memory) const noexcept;

  [[nodiscard]] foundation::Expected<std::size_t> write_process_memory(
      const Process& debugger_process, Process& target_process, std::uintptr_t remote_address,
      std::span<const std::uint8_t> source_buffer,
      const architecture::IUserMemoryAccess& user_memory) noexcept;

  [[nodiscard]] std::uint64_t total_isolated_faults() const noexcept {
    return isolated_fault_count_.load(std::memory_order_acquire);
  }

 private:
  const architecture::IThreadContextBackend& context_backend_;
  Scheduler* scheduler_{nullptr};
  std::atomic<ICrashReportSink*> crash_sink_{nullptr};
  std::atomic<std::uint64_t> isolated_fault_count_{0};
};

}  // namespace gbx::kernel::process
