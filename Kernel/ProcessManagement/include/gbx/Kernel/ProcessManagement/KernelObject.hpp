/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Process Management)
 * Module: GbxKernelProcess
 * File:   KernelObject.hpp
 *
 * Reference-counted base class for every kernel object exposed to World1 via
 * GbxHandle. Provides atomic signal state and ISR-safe intrusive SignalObserver
 * notification without dynamic allocation on signal transitions.
 */

#pragma once

#include <atomic>
#include <cstdint>

#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/WaitSet.h"
#include "gbx/Foundation/IntrusiveList.hpp"
#include "gbx/Foundation/ReferenceCounted.hpp"
#include "gbx/Foundation/Synchronization.hpp"

namespace gbx::kernel::process {

struct ObjectObserverTag {};

/// Intrusive observer registered by WaitSet on any KernelObject to receive signal edges.
class SignalObserver : public foundation::IntrusiveListNode<ObjectObserverTag> {
 public:
  virtual ~SignalObserver() = default;
  virtual void on_signals_changed(GbxKernelObjectId object_id, GbxSignalMask active_signals,
                                  GbxSignalMask newly_asserted) noexcept = 0;
};

/// Base class for every kernel-managed object referenced via GbxHandle across World0 <-> World1.
class KernelObject : public foundation::ReferenceCounted<KernelObject> {
 public:
  KernelObject(GbxKernelObjectId object_id, GbxObjectType object_type) noexcept
      : object_id_(object_id), object_type_(object_type) {}
  virtual ~KernelObject() = default;

  [[nodiscard]] GbxKernelObjectId object_id() const noexcept { return object_id_; }
  [[nodiscard]] GbxObjectType object_type() const noexcept { return object_type_; }
  [[nodiscard]] GbxSignalMask active_signals() const noexcept {
    return signals_.load(std::memory_order_acquire);
  }

  void update_signals(GbxSignalMask clear_mask, GbxSignalMask set_mask) noexcept {
    foundation::ScopedInterruptLock guard(signal_lock_);
    const GbxSignalMask prev = signals_.load(std::memory_order_relaxed);
    const GbxSignalMask next = (prev & ~clear_mask) | set_mask;
    signals_.store(next, std::memory_order_release);
    const GbxSignalMask newly_asserted = next & ~prev;
    if (newly_asserted != GBX_SIGNAL_NONE) {
      for (auto& observer : observers_) {
        observer.on_signals_changed(object_id_, next, newly_asserted);
      }
    }
  }

  void attach_observer(SignalObserver& observer) noexcept {
    foundation::ScopedInterruptLock guard(signal_lock_);
    observers_.push_back(observer);
  }

  void detach_observer(SignalObserver& observer) noexcept {
    foundation::ScopedInterruptLock guard(signal_lock_);
    observers_.remove(observer);
  }

  virtual void destroy_self() noexcept = 0;

 private:
  GbxKernelObjectId object_id_{0};
  GbxObjectType object_type_{GBX_OBJ_NONE};
  mutable foundation::InterruptSafeSpinLock signal_lock_{};
  std::atomic<GbxSignalMask> signals_{GBX_SIGNAL_NONE};
  foundation::IntrusiveList<SignalObserver, ObjectObserverTag> observers_{};
};

}  // namespace gbx::kernel::process
