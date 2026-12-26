/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Architecture Interfaces)
 * Module: GbxKernelArchitecture
 * File:   ArchitectureRealization.hpp
 *
 * Aggregate interface binding all concrete SoC/ISA architecture subsystems
 * (context switching, MMU/PMS, interrupts, clocks, DMA, SMP, syscall gate,
 * and relocator) for consumption by device assemblies and Kernel::Core.
 */

#pragma once

#include <string_view>

#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/Architecture/AddressSpaceHardware.hpp"
#include "gbx/Kernel/Architecture/ArchitectureClock.hpp"
#include "gbx/Kernel/Architecture/BinaryRelocator.hpp"
#include "gbx/Kernel/Architecture/CoprocessorContext.hpp"
#include "gbx/Kernel/Architecture/CpuArchitecture.hpp"
#include "gbx/Kernel/Architecture/DirectMemoryAccessHardware.hpp"
#include "gbx/Kernel/Architecture/HardwareDebug.hpp"
#include "gbx/Kernel/Architecture/InterruptController.hpp"
#include "gbx/Kernel/Architecture/SmpCall.hpp"
#include "gbx/Kernel/Architecture/SystemCallTrampoline.hpp"
#include "gbx/Kernel/Architecture/ThreadContext.hpp"

namespace gbx::kernel::architecture {

/// Aggregate interface representing a concrete SoC architecture realization.
/// Consumed by device assemblies and Kernel::Core to isolate portable kernel code.
class IArchitectureRealization {
 public:
  virtual ~IArchitectureRealization() = default;

  [[nodiscard]] virtual std::string_view soc_name() const noexcept = 0;
  [[nodiscard]] virtual ArchitectureDescriptor descriptor() const noexcept = 0;
  [[nodiscard]] virtual SystemResetCause last_reset_cause() const noexcept = 0;

  /// Initializes PLL clocks, instruction/data caches, external RAM MMU state, and World0 traps.
  [[nodiscard]] virtual foundation::Status initialize_early_silicon() noexcept = 0;

  [[nodiscard]] virtual IThreadContextBackend& thread_context() noexcept = 0;
  [[nodiscard]] virtual IAddressSpaceHardware& address_space_hardware() noexcept = 0;
  [[nodiscard]] virtual IInterruptController& interrupt_controller() noexcept = 0;
  [[nodiscard]] virtual IArchitectureClock& clock() noexcept = 0;
  [[nodiscard]] virtual IDmaHardware& dma_hardware() noexcept = 0;
  [[nodiscard]] virtual ICoprocessorContext& coprocessor_context() noexcept = 0;
  [[nodiscard]] virtual IHardwareDebug& hardware_debug() noexcept = 0;
  [[nodiscard]] virtual ISmpCoordinator& smp_coordinator() noexcept = 0;
  [[nodiscard]] virtual IUserMemoryAccess& user_memory_access() noexcept = 0;
  [[nodiscard]] virtual ISystemCallTrampoline& syscall_trampoline() noexcept = 0;
  [[nodiscard]] virtual const IBinaryRelocator& binary_relocator() const noexcept = 0;

  [[noreturn]] virtual void trigger_software_reset(
      bool enter_rom_download_mode = false) noexcept = 0;
};

}  // namespace gbx::kernel::architecture
