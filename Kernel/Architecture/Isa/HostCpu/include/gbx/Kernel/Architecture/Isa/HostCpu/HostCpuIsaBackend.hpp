/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (ISA Backend — Host CPU)
 * Module: GbxKernelArchitecture
 * File:   HostCpuIsaBackend.hpp
 *
 * Host CPU ISA backend implementing thread context switching, lazy FPU/SIMD
 * simulation, debug watchpoint emulation, and ELF relocations for host-based
 * ASan/UBSan verification without POSIX board peripheral dependencies.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Kernel/Abi/Architecture/HostCpu/HostCpuIsa.h"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/Architecture/BinaryRelocator.hpp"
#include "gbx/Kernel/Architecture/CoprocessorContext.hpp"
#include "gbx/Kernel/Architecture/HardwareDebug.hpp"
#include "gbx/Kernel/Architecture/ThreadContext.hpp"

namespace gbx::kernel::architecture::isa::host {

/// Host CPU ISA backend (x86_64 / arm64 fibers, FPU/SIMD lazy simulation, watchpoint emulation,
/// and ELF relocations) independent of POSIX board peripherals.
class HostCpuThreadContextBackend final : public IThreadContextBackend {
 public:
  [[nodiscard]] foundation::Status initialize_context(
      ThreadContextHandle& context, const ThreadEntryConfiguration& config) noexcept override;
  void switch_context(ThreadContextHandle& outgoing,
                      const ThreadContextHandle& incoming) noexcept override;
  [[nodiscard]] bool verify_stack_integrity(
      const ThreadContextHandle& context) const noexcept override;
  [[nodiscard]] std::size_t stack_high_water_mark_bytes(
      const ThreadContextHandle& context) const noexcept override;
  [[nodiscard]] std::size_t capture_register_dump(
      const ThreadContextHandle& context, std::span<std::uint8_t> out_buffer) const noexcept override;
  [[nodiscard]] std::size_t unwind_backtrace(
      const ThreadContextHandle& context,
      std::span<std::uint64_t> out_instruction_pointers) const noexcept override;
  [[nodiscard]] std::uintptr_t instruction_pointer(
      const ThreadContextHandle& context) const noexcept override;
  [[nodiscard]] std::uintptr_t stack_pointer(
      const ThreadContextHandle& context) const noexcept override;
  void set_thread_local_pointer(ThreadContextHandle& context,
                                std::uintptr_t tls_base) noexcept override;
};

/// Simulated FPU and SIMD coprocessor bank implementing lazy switch semantics on host builds.
class HostCpuCoprocessorContext final : public ICoprocessorContext {
 public:
  static constexpr std::size_t kSimulatedFpuBytes = 80;
  static constexpr std::size_t kSimulatedSimdBytes = 160;

  [[nodiscard]] CoprocessorMask supported_coprocessors() const noexcept override {
    return kCoprocessorFloatingPoint | kCoprocessorVectorSimd;
  }
  [[nodiscard]] std::size_t state_size_bytes(CoprocessorMask mask) const noexcept override {
    std::size_t bytes = 0;
    if ((mask & kCoprocessorFloatingPoint) != 0U) {
      bytes += kSimulatedFpuBytes;
    }
    if ((mask & kCoprocessorVectorSimd) != 0U) {
      bytes += kSimulatedSimdBytes;
    }
    return bytes;
  }
  [[nodiscard]] std::size_t state_alignment_bytes() const noexcept override { return 16; }

  void disable_for_lazy_switch() noexcept override;
  void enable_coprocessors(CoprocessorMask mask) noexcept override;
  [[nodiscard]] CoprocessorMask enabled_coprocessors() const noexcept override {
    return enabled_mask_;
  }
  void initialize_clean_state(CoprocessorMask mask,
                              std::span<std::uint8_t> save_area) noexcept override;
  void save_state(CoprocessorMask mask, std::span<std::uint8_t> save_area) noexcept override;
  void restore_state(CoprocessorMask mask,
                     std::span<const std::uint8_t> save_area) noexcept override;
  [[nodiscard]] foundation::Status handle_lazy_coprocessor_trap(
      std::uint8_t core_id, CoprocessorMask trapped_coprocessor,
      std::span<std::uint8_t> previous_owner_save_area,
      std::span<const std::uint8_t> new_owner_save_area) noexcept override;

 private:
  CoprocessorMask enabled_mask_{kCoprocessorNone};
};

/// Simulated hardware breakpoint, watchpoint, and single-step debug unit for host tests.
class HostCpuHardwareDebugUnit final : public IHardwareDebug {
 public:
  static constexpr std::size_t kSimulatedWatchpointSlots = 4;
  static constexpr std::size_t kSimulatedBreakpointSlots = 4;

  struct WatchpointSlot {
    std::uintptr_t address{0};
    std::size_t size_bytes{0};
    WatchpointAccess access{WatchpointAccess::DataWrite};
    bool active{false};
  };

  [[nodiscard]] std::uint64_t read_cycle_counter() const noexcept override;
  [[nodiscard]] std::size_t hardware_breakpoint_slots() const noexcept override {
    return kSimulatedBreakpointSlots;
  }
  [[nodiscard]] std::size_t hardware_watchpoint_slots() const noexcept override {
    return kSimulatedWatchpointSlots;
  }

  [[nodiscard]] foundation::Status set_instruction_breakpoint(
      std::size_t slot, std::uintptr_t instruction_address) noexcept override;
  [[nodiscard]] foundation::Status clear_instruction_breakpoint(
      std::size_t slot) noexcept override;
  [[nodiscard]] foundation::Status set_watchpoint(std::size_t slot, std::uintptr_t address,
                                                  std::size_t size_bytes,
                                                  WatchpointAccess access) noexcept override;
  [[nodiscard]] foundation::Status clear_watchpoint(std::size_t slot) noexcept override;

  void clear_all_breakpoints_and_watchpoints() noexcept override;
  [[nodiscard]] foundation::Status set_single_step_mode(bool enabled) noexcept override;
  [[nodiscard]] bool query_and_clear_debug_trap(
      std::uint8_t core_id, HardwareDebugTrapReport& out_report) noexcept override;

 private:
  std::array<std::uintptr_t, kSimulatedBreakpointSlots> breakpoints_{};
  std::array<WatchpointSlot, kSimulatedWatchpointSlots> watchpoints_{};
  bool single_step_enabled_{false};
};

/// Host-architecture ELF relocation applier used by ImageLoader during host simulations.
class HostCpuBinaryRelocator final : public IBinaryRelocator {
 public:
  [[nodiscard]] std::uint16_t supported_elf_machine() const noexcept override;
  [[nodiscard]] foundation::Status apply_relocation(
      std::uint8_t* segment_writable_base, std::size_t segment_size_bytes,
      std::uintptr_t load_bias, std::uintptr_t resolved_symbol_address,
      const RelocationEntry& entry) const noexcept override;
  [[nodiscard]] foundation::Status apply_relocation_batch(
      std::uint8_t* segment_writable_base, std::size_t segment_size_bytes,
      std::uintptr_t load_bias, std::span<const RelocationEntry> entries,
      SymbolAddressResolver resolver) const noexcept override;
};

}  // namespace gbx::kernel::architecture::isa::host
