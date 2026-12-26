/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Architecture Interfaces)
 * Module: GbxKernelArchitecture
 * File:   CpuArchitecture.hpp
 *
 * Shared CPU architecture descriptors, privilege-level identifiers, hardware
 * capability flags, and reset-cause enumerations consumed across the kernel.
 */

#pragma once

#include <cstddef>
#include <cstdint>

#include "gbx/Foundation/Flags.hpp"

namespace gbx::kernel::architecture {

/// Identifies the active CPU instruction-set and SoC architecture target.
enum class ArchitectureId : std::uint16_t {
  Unknown = 0,
  XtensaEsp32S3 = 1,
  HostX86_64 = 2,
  HostArm64 = 3,
};

/// Execution privilege ring mapped to hardware world-isolation modes.
enum class PrivilegeLevel : std::uint8_t {
  Kernel = 0,  // Privileged World0 on ESP32-S3
  User = 1,    // Unprivileged World1 on ESP32-S3
};

/// Hardware feature bits advertised by an architecture realization.
enum class CpuFeatureBit : std::uint32_t {
  None = 0U,
  SinglePrecisionFpu = 1U << 0,
  DoublePrecisionFpu = 1U << 1,
  VectorSimd128 = 1U << 2,
  HardwareAtomics32 = 1U << 3,
  WindowedRegisterFile = 1U << 4,
  WorldIsolationHardware = 1U << 5,
  ExternalMemoryMmuXip = 1U << 6,
  HardwareWatchpoints = 1U << 7,
  HardwareCycleCounter = 1U << 8,
  TicklessRtcLightSleep = 1U << 9,
  ZeroOverheadHardwareLoops = 1U << 10,
};
using CpuFeatureFlags = foundation::Flags<CpuFeatureBit>;

/// Normalized cause of the most recent MCU or simulator reset.
enum class SystemResetCause : std::uint8_t {
  Unknown = 0,
  PowerOnReset = 1,
  SoftwareSystemReset = 2,
  DeepSleepWakeup = 3,
  TaskOrInterruptWatchdog = 4,
  RtcWatchdog = 5,
  BrownoutReset = 6,
  KernelAssertionPanic = 7,
  ExternalPinReset = 8,
  UsbOrJtagReset = 9,
};

/// Static architectural geometry and capability summary reported at early boot.
struct ArchitectureDescriptor {
  ArchitectureId architecture_id{ArchitectureId::Unknown};
  std::uint16_t elf_machine_id{0};
  std::uint32_t core_count{1};
  std::size_t page_size_bytes{4096};
  std::size_t context_storage_bytes{128};
  std::size_t context_alignment_bytes{16};
  std::uintptr_t user_code_window_base{0};
  std::uintptr_t user_data_window_base{0};
  std::size_t user_code_window_size_bytes{0};
  std::size_t user_data_window_size_bytes{0};
  std::size_t instruction_cache_line_bytes{32};
  std::size_t data_cache_line_bytes{32};
  CpuFeatureFlags cpu_features{};
};

}  // namespace gbx::kernel::architecture
