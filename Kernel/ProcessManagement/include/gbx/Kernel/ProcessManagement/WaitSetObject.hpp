/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Process Management)
 * Module: GbxKernelProcess
 * File:   WaitSetObject.hpp
 *
 * Polymorphic kernel WaitSet multiplexing readiness signals from KernelObjects
 * alongside a fixed-capacity lock-free pulse ring for non-blocking ISR-safe
 * notifications. Uses interrupt-safe SpinLocks with zero heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Kernel/Abi/Core/WaitSet.h"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/FixedVector.hpp"
#include "gbx/Foundation/IntrusiveList.hpp"
#include "gbx/Foundation/LockFreeRingBuffer.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Kernel/ProcessManagement/KernelObject.hpp"
#include "gbx/Kernel/ProcessManagement/Scheduler.hpp"
#include "gbx/Kernel/ProcessManagement/Thread.hpp"

namespace gbx::kernel::process {

/// Kernel WaitSet object multiplexing readiness signals from heterogeneous KernelObjects
/// plus zero-allocation non-blocking pulses from ISRs and kernel subsystems.
class WaitSetObject final : public KernelObject {
 public:
  static constexpr std::size_t kMaxWatchedObjects = 32;
  static constexpr std::size_t kPulseQueueCapacity = 32;

  explicit WaitSetObject(GbxKernelObjectId object_id) noexcept
      : KernelObject(object_id, GBX_OBJ_WAIT_SET) {}

  [[nodiscard]] foundation::Status add_watch(
      foundation::ReferencePointer<KernelObject> target, const GbxWaitItem& item) noexcept;
  [[nodiscard]] foundation::Status remove_watch(GbxHandle handle) noexcept;

  /// Non-blocking ISR-safe pulse enqueue (wakes waiting thread immediately without allocation).
  [[nodiscard]] foundation::Status post_pulse(std::uint16_t pulse_code, std::uint32_t pulse_value,
                                              std::uint64_t user_key,
                                              foundation::MonotonicTime now,
                                              Scheduler& scheduler) noexcept;

  [[nodiscard]] foundation::Expected<std::size_t> wait(
      Thread& caller, Scheduler& scheduler, std::span<GbxWaitEvent> out_events,
      foundation::Deadline deadline, foundation::MonotonicTime now) noexcept;

  /// Wakes all currently blocked threads with StatusCode::Canceled during teardown or cancellation.
  void cancel_all_waiters(Scheduler& scheduler) noexcept;
  void clear_pulses() noexcept;

  [[nodiscard]] std::size_t watched_count() const noexcept {
    foundation::ScopedInterruptLock guard(lock_);
    return bindings_.size();
  }
  [[nodiscard]] std::size_t pending_pulse_count() const noexcept {
    return pulse_ring_.available_to_read();
  }

  void destroy_self() noexcept override;

 private:
  struct WatchBinding final : public SignalObserver {
    WaitSetObject* owner{nullptr};
    foundation::ReferencePointer<KernelObject> target{};
    GbxWaitItem config{};
    GbxSignalMask latched_edges{GBX_SIGNAL_NONE};
    bool armed{false};

    void on_signals_changed(GbxKernelObjectId object_id, GbxSignalMask active_signals,
                            GbxSignalMask newly_asserted) noexcept override;
  };

  mutable foundation::InterruptSafeSpinLock lock_{};
  foundation::FixedVector<WatchBinding, kMaxWatchedObjects> bindings_{};
  foundation::LockFreeRingBuffer<GbxWaitEvent, kPulseQueueCapacity> pulse_ring_{};
  foundation::IntrusiveList<Thread, WaitQueueListTag> waiting_threads_{};
};

}  // namespace gbx::kernel::process
