/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Architecture Interfaces)
 * Module: GbxKernelArchitecture
 * File:   HardwareDebug.hpp
 *
 * Portable interface to hardware instruction breakpoints, data watchpoints,
 * single-step traps, and cycle counters for kernel diagnostics and fault
 * isolation without dynamic allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>

#include "gbx/Foundation/Status.hpp"

namespace gbx::kernel::architecture {

/// Access kind matched by a hardware watchpoint or breakpoint slot.
enum class WatchpointAccess : std::uint8_t {
  ExecuteInstruction = 0,
  DataRead = 1,
  DataWrite = 2,
  DataReadWrite = 3,
};

/// Latched hardware debug exception report returned to the fault dispatcher.
struct HardwareDebugTrapReport {
  std::uintptr_t faulting_instruction_pointer{0};
  std::uintptr_t matched_data_address{0};
  std::size_t matched_slot{0};
  WatchpointAccess access_kind{WatchpointAccess::ExecuteInstruction};
  bool is_instruction_breakpoint{false};
  bool is_data_watchpoint{false};
  bool is_single_step{false};
};

/// Hardware debug registers (instruction breakpoints, data watchpoints for catching stack/arena
/// corruption, single-step trap mode, and CPU cycle / performance counters).
class IHardwareDebug {
 public:
  virtual ~IHardwareDebug() = default;

  [[nodiscard]] virtual std::uint64_t read_cycle_counter() const noexcept = 0;
  [[nodiscard]] virtual std::size_t hardware_breakpoint_slots() const noexcept = 0;
  [[nodiscard]] virtual std::size_t hardware_watchpoint_slots() const noexcept = 0;

  [[nodiscard]] virtual foundation::Status set_instruction_breakpoint(
      std::size_t slot, std::uintptr_t instruction_address) noexcept = 0;
  [[nodiscard]] virtual foundation::Status clear_instruction_breakpoint(
      std::size_t slot) noexcept = 0;

  [[nodiscard]] virtual foundation::Status set_watchpoint(std::size_t slot, std::uintptr_t address,
                                                          std::size_t size_bytes,
                                                          WatchpointAccess access) noexcept = 0;
  [[nodiscard]] virtual foundation::Status clear_watchpoint(std::size_t slot) noexcept = 0;

  virtual void clear_all_breakpoints_and_watchpoints() noexcept = 0;
  [[nodiscard]] virtual foundation::Status set_single_step_mode(bool enabled) noexcept = 0;
  [[nodiscard]] virtual bool query_and_clear_debug_trap(
      std::uint8_t core_id, HardwareDebugTrapReport& out_report) noexcept = 0;
};

}  // namespace gbx::kernel::architecture
