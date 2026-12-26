/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (ISA Backend — Xtensa LX7)
 * Module: GbxKernelArchitecture
 * File:   XtensaIsaBackend.hpp
 *
 * Pure Xtensa LX7 ISA backend exposing the saved CPU register frame, windowed
 * context switching, lazy FPU/PIE coprocessor state, OCD debug unit, and ELF
 * relocations. Contains zero SoC-specific MMU, PMS, or peripheral state.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Kernel/Abi/Architecture/Xtensa/XtensaIsa.h"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/Architecture/BinaryRelocator.hpp"
#include "gbx/Kernel/Architecture/CoprocessorContext.hpp"
#include "gbx/Kernel/Architecture/HardwareDebug.hpp"
#include "gbx/Kernel/Architecture/ThreadContext.hpp"

namespace gbx::kernel::architecture::isa::xtensa {

/// Pure Xtensa LX7 ISA execution state (contains zero SoC-specific MMU/PMS/GPIO state).
struct alignas(16) XtensaCpuFrame {
  GbxXtensaIsaRegisters registers{};
  std::uint32_t threadptr_tls{0};
  PrivilegeLevel privilege_level{PrivilegeLevel::Kernel};
  std::uint8_t coprocessor_enable_mask{0};
  std::uint16_t window_spill_depth{0};
  std::uint32_t stack_canary_value{0x5A3C96E1U};
};

/// Xtensa LX7 context initialization, switching, unwinding, and TLS base backend.
class XtensaThreadContextBackend final : public IThreadContextBackend {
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

/// Lazy IEEE-754 Single-Precision FPU (CP0) + 128-bit PIE SIMD (CP3) coprocessor context switching
/// for Xtensa LX7 cores using CPENABLE trap-on-first-use.
class XtensaCoprocessorContext final : public ICoprocessorContext {
 public:
  static constexpr std::size_t kMaxSupportedCores = 2;

  [[nodiscard]] CoprocessorMask supported_coprocessors() const noexcept override {
    return kCoprocessorFloatingPoint | kCoprocessorVectorSimd;
  }
  [[nodiscard]] std::size_t state_size_bytes(CoprocessorMask mask) const noexcept override {
    std::size_t bytes = 0;
    if ((mask & kCoprocessorFloatingPoint) != 0U) {
      bytes += sizeof(GbxXtensaFpuState);
    }
    if ((mask & kCoprocessorVectorSimd) != 0U) {
      bytes += sizeof(GbxXtensaPieSimdState);
    }
    return bytes;
  }
  [[nodiscard]] std::size_t state_alignment_bytes() const noexcept override { return 16; }

  void disable_for_lazy_switch() noexcept override;
  void enable_coprocessors(CoprocessorMask mask) noexcept override;
  [[nodiscard]] CoprocessorMask enabled_coprocessors() const noexcept override;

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
  std::array<CoprocessorMask, kMaxSupportedCores> live_mask_per_core_{};
};

/// Xtensa LX7 OCD hardware debug unit (CCOUNT cycle counter, 2 IBREAKA instruction breakpoints,
/// 2 DBREAKA/DBREAKC masked address/access watchpoints, and ICOUNT single-step support).
class XtensaHardwareDebugUnit final : public IHardwareDebug {
 public:
  static constexpr std::size_t kMaxSupportedCores = 2;

  [[nodiscard]] std::uint64_t read_cycle_counter() const noexcept override;
  [[nodiscard]] std::size_t hardware_breakpoint_slots() const noexcept override {
    return GBX_XTENSA_MAX_IBREAK_SLOTS;
  }
  [[nodiscard]] std::size_t hardware_watchpoint_slots() const noexcept override {
    return GBX_XTENSA_MAX_DBREAK_SLOTS;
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
  GbxXtensaDebugState shadow_debug_state_{};
  std::array<HardwareDebugTrapReport, kMaxSupportedCores> latched_traps_{};
  std::array<bool, kMaxSupportedCores> trap_pending_{};
};

/// Xtensa ELF32 relocation applier invoked by ImageLoader when loading .gbx/.gbdl segments.
class XtensaBinaryRelocator final : public IBinaryRelocator {
 public:
  [[nodiscard]] std::uint16_t supported_elf_machine() const noexcept override {
    return GBX_ELF_MACHINE_XTENSA;
  }
  [[nodiscard]] foundation::Status apply_relocation(
      std::uint8_t* segment_writable_base, std::size_t segment_size_bytes,
      std::uintptr_t load_bias, std::uintptr_t resolved_symbol_address,
      const RelocationEntry& entry) const noexcept override;
  [[nodiscard]] foundation::Status apply_relocation_batch(
      std::uint8_t* segment_writable_base, std::size_t segment_size_bytes,
      std::uintptr_t load_bias, std::span<const RelocationEntry> entries,
      SymbolAddressResolver resolver) const noexcept override;
};

}  // namespace gbx::kernel::architecture::isa::xtensa
