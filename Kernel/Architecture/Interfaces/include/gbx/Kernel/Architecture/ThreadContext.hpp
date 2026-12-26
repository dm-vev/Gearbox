/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Architecture Interfaces)
 * Module: GbxKernelArchitecture
 * File:   ThreadContext.hpp
 *
 * Opaque hardware thread context handle and ISA-neutral context-switching
 * interface. Portable process management never inspects CPU register layouts
 * directly; backends manage frame setup, unwinding, and TLS base updates.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/Architecture/CpuArchitecture.hpp"

namespace gbx::kernel::architecture {

/// Opaque handle/slot pointing to architecture-owned hardware thread context storage.
/// Portable ProcessManagement/Thread never inspects or owns CPU registers directly.
struct ThreadContextHandle {
  void* opaque_context{nullptr};
  std::uintptr_t stack_base{0};
  std::size_t stack_size_bytes{0};

  [[nodiscard]] constexpr bool is_valid() const noexcept { return opaque_context != nullptr; }
};

/// Initial execution parameters programmed into a newly created thread context.
struct ThreadEntryConfiguration {
  std::uintptr_t entry_address{0};
  std::uintptr_t argument0{0};
  std::uintptr_t argument1{0};
  std::uintptr_t argument2{0};
  std::uintptr_t stack_base{0};
  std::size_t stack_size_bytes{0};
  std::uintptr_t initial_tls_base{0};
  PrivilegeLevel privilege_level{PrivilegeLevel::User};
};

/// Hardware-dependent context switching, windowed-stack unwinding, and TLS pointer management
/// implemented per architecture (Isa::Xtensa and Isa::HostCpu).
class IThreadContextBackend {
 public:
  virtual ~IThreadContextBackend() = default;

  [[nodiscard]] virtual foundation::Status initialize_context(
      ThreadContextHandle& context, const ThreadEntryConfiguration& config) noexcept = 0;

  /// Switches execution from `outgoing` to `incoming` on the current CPU core.
  virtual void switch_context(ThreadContextHandle& outgoing,
                              const ThreadContextHandle& incoming) noexcept = 0;

  [[nodiscard]] virtual bool verify_stack_integrity(
      const ThreadContextHandle& context) const noexcept = 0;

  [[nodiscard]] virtual std::size_t stack_high_water_mark_bytes(
      const ThreadContextHandle& context) const noexcept = 0;

  [[nodiscard]] virtual std::size_t capture_register_dump(
      const ThreadContextHandle& context, std::span<std::uint8_t> out_buffer) const noexcept = 0;

  [[nodiscard]] virtual std::size_t unwind_backtrace(
      const ThreadContextHandle& context,
      std::span<std::uint64_t> out_instruction_pointers) const noexcept = 0;

  [[nodiscard]] virtual std::uintptr_t instruction_pointer(
      const ThreadContextHandle& context) const noexcept = 0;

  [[nodiscard]] virtual std::uintptr_t stack_pointer(
      const ThreadContextHandle& context) const noexcept = 0;

  virtual void set_thread_local_pointer(ThreadContextHandle& context,
                                        std::uintptr_t tls_base) noexcept = 0;
};

}  // namespace gbx::kernel::architecture
