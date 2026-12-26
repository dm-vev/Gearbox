/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Architecture Interfaces)
 * Module: GbxKernelArchitecture
 * File:   SystemCallTrampoline.hpp
 *
 * World1 <-> World0 privilege-boundary interfaces: guarded user-memory access
 * with fault-recovery fixup entries and the syscall call-gate trampoline that
 * dispatches unprivileged frames into Kernel::ProcessManagement.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Kernel/Abi/Core/SystemCallGate.h"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/Architecture/CpuArchitecture.hpp"

namespace gbx::kernel::architecture {

/// Architecture exception-fixup entry mapping a guarded kernel PC window [pc_begin, pc_end)
/// (inside copy_from_user / copy_to_user / futex atomic helpers) to a non-panicking landing pad.
struct UserAccessFixupEntry {
  std::uintptr_t guarded_pc_begin{0};
  std::uintptr_t guarded_pc_end{0};
  std::uintptr_t recovery_landing_pc{0};
  std::int32_t aborted_status_raw{
      static_cast<std::int32_t>(foundation::StatusCode::AccessDenied)};
};

/// Hardware-dependent boundary protecting World0 from malformed, misaligned, or unmapped World1
/// pointers. Combines World1 address-aperture checks with architecture fault-recovery fixup tables
/// so bad user pointers deterministically return AccessDenied instead of panicking World0.
class IUserMemoryAccess {
 public:
  virtual ~IUserMemoryAccess() = default;

  [[nodiscard]] virtual foundation::Status validate_user_range(
      std::uintptr_t user_address, std::size_t length, bool require_writable) const noexcept = 0;

  [[nodiscard]] virtual foundation::Status copy_from_user(void* kernel_dst,
                                                          std::uintptr_t user_src,
                                                          std::size_t length) const noexcept = 0;

  [[nodiscard]] virtual foundation::Status copy_to_user(std::uintptr_t user_dst,
                                                        const void* kernel_src,
                                                        std::size_t length) const noexcept = 0;

  [[nodiscard]] virtual foundation::Status copy_utf8_string_from_user(
      char* kernel_dst, std::size_t kernel_dst_capacity, std::uintptr_t user_src,
      std::size_t& out_copied_bytes) const noexcept = 0;

  [[nodiscard]] virtual foundation::Status zero_user_memory(std::uintptr_t user_dst,
                                                            std::size_t length) const noexcept = 0;

  [[nodiscard]] virtual foundation::Status atomic_load_user_u32(
      std::uintptr_t user_addr, std::uint32_t& out_value) const noexcept = 0;

  [[nodiscard]] virtual foundation::Status atomic_store_user_u32(
      std::uintptr_t user_addr, std::uint32_t value) const noexcept = 0;

  [[nodiscard]] virtual foundation::Status atomic_compare_exchange_user_u32(
      std::uintptr_t user_addr, std::uint32_t& inout_expected,
      std::uint32_t desired) const noexcept = 0;

  [[nodiscard]] virtual foundation::Status register_fault_fixup_entries(
      std::span<const UserAccessFixupEntry> entries) noexcept = 0;

  /// Invoked by World0 exception vector when a Load/Store/PMS fault occurs at `faulting_kernel_pc`.
  /// Returns true and writes `out_recovery_pc` + `out_status_raw` if `faulting_kernel_pc` belongs
  /// to an active IUserMemoryAccess guarded region.
  [[nodiscard]] virtual bool resolve_fault_fixup(std::uintptr_t faulting_kernel_pc,
                                                 std::uintptr_t& out_recovery_pc,
                                                 std::int32_t& out_status_raw) const noexcept = 0;
};

/// Architecture entry/exit gate bridging User privilege level (World1) to Kernel
/// SystemCallDispatcher (World0) via the SoC World Controller call gate or host trampoline.
class ISystemCallTrampoline {
 public:
  using KernelDispatchFn = GbxStatus (*)(void* dispatcher_ctx, const GbxSystemCallFrame& frame,
                                         std::uintptr_t& out0, std::uintptr_t& out1) noexcept;

  virtual ~ISystemCallTrampoline() = default;

  [[nodiscard]] virtual foundation::Status install_call_gate(KernelDispatchFn dispatch_fn,
                                                             void* dispatcher_ctx) noexcept = 0;
  [[nodiscard]] virtual GbxSystemCallTableV1 export_user_table() const noexcept = 0;
  [[nodiscard]] virtual std::uintptr_t call_gate_iram_entry() const noexcept = 0;
  [[nodiscard]] virtual PrivilegeLevel active_world_on_core(
      std::uint8_t core_id) const noexcept = 0;
  virtual void prepare_return_to_user_world(std::uintptr_t target_user_pc) noexcept = 0;
};

}  // namespace gbx::kernel::architecture
