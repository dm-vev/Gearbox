/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Process Management)
 * Module: GbxKernelProcess
 * File:   FutexTable.hpp
 *
 * Fixed-bucket kernel futex wait-queue hash table with zero dynamic memory
 * allocation. Uses per-bucket interrupt-safe SpinLocks and intrusive thread
 * nodes to back low-overhead World1 synchronization primitives.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "gbx/Kernel/Abi/Core/Synchronization.h"
#include "gbx/Foundation/IntrusiveList.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Kernel/Architecture/SystemCallTrampoline.hpp"
#include "gbx/Kernel/ProcessManagement/Scheduler.hpp"
#include "gbx/Kernel/ProcessManagement/Thread.hpp"

namespace gbx::kernel::process {

/// Kernel Futex wait queue hash table (zero dynamic allocation) backing fast World1 locks.
class FutexTable {
 public:
  static constexpr std::size_t kBucketCount = 32;

  FutexTable(Scheduler& scheduler, const architecture::IUserMemoryAccess& user_mem) noexcept
      : scheduler_(scheduler), user_mem_(user_mem) {}
  FutexTable(const FutexTable&) = delete;
  FutexTable& operator=(const FutexTable&) = delete;

  [[nodiscard]] foundation::Status wait(Thread& caller, const GbxFutexWaitParams& params) noexcept;

  [[nodiscard]] foundation::Status wake(GbxProcessId process_id, std::uintptr_t futex_address,
                                        std::uint32_t max_wake_count,
                                        std::uint32_t& out_woken_count) noexcept;

  [[nodiscard]] foundation::Status requeue(GbxProcessId process_id,
                                           const GbxFutexRequeueParams& params) noexcept;

  /// Cancels a specific blocked Thread's futex wait (waking it with StatusCode::Canceled).
  [[nodiscard]] foundation::Status cancel_waiter(Thread& target_thread) noexcept;

  /// Purges and unblocks all futex waiters belonging to an exiting, suspended, or faulted Process.
  [[nodiscard]] std::size_t purge_process(GbxProcessId process_id) noexcept;

  [[nodiscard]] std::size_t active_waiter_count() const noexcept;

 private:
  struct Bucket {
    mutable foundation::InterruptSafeSpinLock lock{};
    foundation::IntrusiveList<Thread, WaitQueueListTag> waiters{};
  };

  [[nodiscard]] static std::size_t bucket_index(GbxProcessId pid, std::uintptr_t addr) noexcept {
    return (static_cast<std::size_t>(pid) ^ (addr >> 2U)) & (kBucketCount - 1U);
  }

  Scheduler& scheduler_;
  const architecture::IUserMemoryAccess& user_mem_;
  std::array<Bucket, kBucketCount> buckets_{};
};

}  // namespace gbx::kernel::process
