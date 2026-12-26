/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Architecture Interfaces)
 * Module: GbxKernelArchitecture
 * File:   InterruptController.hpp
 *
 * Portable interrupt masking, peripheral IRQ routing, core identification,
 * reschedule IPI, and idle/Light Sleep entry interface. ISR handlers must
 * remain allocation-free and honor placement constraints.
 */

#pragma once

#include <cstdint>

#include "gbx/Kernel/Abi/Core/Interrupt.h"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::kernel::architecture {

using SavedInterruptState = std::uint32_t;
using InterruptServiceRoutine = void (*)(void* handler_context) noexcept;

/// Logical interrupt priority levels mapped to target CPU interrupt levels.
enum class InterruptPriority : std::uint8_t {
  Level1Standard = 1,
  Level2Elevated = 2,
  Level3RealtimeDma = 3,
  NonMaskableCritical = 7,
};

/// Routing configuration binding a peripheral IRQ source to a target core and priority.
struct HardwareInterruptRoute {
  std::uint32_t peripheral_irq_source{0};
  std::uint8_t target_core_id{0};
  InterruptPriority priority{InterruptPriority::Level1Standard};
  GbxInterruptTriggerMode trigger_mode{GBX_IRQ_TRIGGER_LEVEL_HIGH};
  bool wake_from_light_sleep{false};
  bool handler_in_internal_ram{true};
};

/// Hardware-dependent CPU interrupt masking, peripheral interrupt matrix routing, core
/// identification, cross-core IPIs, and tickless idle / Light Sleep entry.
class IInterruptController {
 public:
  virtual ~IInterruptController() = default;

  [[nodiscard]] virtual std::uint8_t current_core_id() const noexcept = 0;
  [[nodiscard]] virtual SavedInterruptState disable_local_interrupts() noexcept = 0;
  virtual void restore_local_interrupts(SavedInterruptState saved) noexcept = 0;
  [[nodiscard]] virtual bool are_local_interrupts_enabled() const noexcept = 0;
  [[nodiscard]] virtual bool in_interrupt_context() const noexcept = 0;

  virtual void send_reschedule_interrupt(std::uint8_t target_core) noexcept = 0;
  virtual void enter_idle_or_light_sleep(foundation::Deadline wakeup_deadline) noexcept = 0;

  [[nodiscard]] virtual foundation::Status register_interrupt_handler(
      const HardwareInterruptRoute& route, InterruptServiceRoutine handler,
      void* handler_context) noexcept = 0;

  [[nodiscard]] virtual foundation::Status unregister_interrupt_handler(
      std::uint32_t peripheral_irq_source) noexcept = 0;

  [[nodiscard]] virtual foundation::Status enable_interrupt(
      std::uint32_t peripheral_irq_source) noexcept = 0;
  [[nodiscard]] virtual foundation::Status disable_interrupt(
      std::uint32_t peripheral_irq_source) noexcept = 0;
  [[nodiscard]] virtual foundation::Status acknowledge_interrupt(
      std::uint32_t peripheral_irq_source) noexcept = 0;
  [[nodiscard]] virtual foundation::Status trigger_virtual_interrupt(
      std::uint32_t peripheral_irq_source) noexcept = 0;
};

}  // namespace gbx::kernel::architecture
