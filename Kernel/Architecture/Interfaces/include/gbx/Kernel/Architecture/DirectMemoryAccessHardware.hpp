/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Architecture Interfaces)
 * Module: GbxKernelArchitecture
 * File:   DirectMemoryAccessHardware.hpp
 *
 * Portable DMA channel allocation, physical scatter-list translation, and
 * data-cache coherency interface decoupling SoC DMA constraints from core
 * kernel and peripheral controller logic.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::kernel::architecture {

using HardwareDmaChannelId = std::uint8_t;
inline constexpr HardwareDmaChannelId kInvalidDmaChannelId = 0xFFU;

/// Transfer direction for a DMA channel allocation or cache maintenance call.
enum class DmaDirection : std::uint8_t {
  MemoryToPeripheral = 0,
  PeripheralToMemory = 1,
  Bidirectional = 2,
};

/// Logical peripheral endpoint requestable through the SoC DMA matrix.
enum class DmaPeripheralSelect : std::uint8_t {
  GenericMemoryCopy = 0,
  Spi2GpMaster = 1,
  Spi3GpMaster = 2,
  I2s0Audio = 3,
  I2s1Audio = 4,
  AesAccelerator = 5,
  ShaAccelerator = 6,
  AdcContinuous = 7,
};

/// Contiguous physical memory span produced by scatter-list translation.
struct PhysicalScatterSegment {
  std::uintptr_t physical_address{0};
  std::size_t length_bytes{0};
};

/// Hardware alignment, descriptor placement, and channel-count limits for DMA.
struct DmaConstraints {
  std::size_t buffer_alignment_bytes{16};
  std::size_t max_segment_bytes{4092};
  std::uint32_t total_channels{5};
  bool requires_internal_sram_descriptors{true};
  bool supports_external_ram_payload{true};
};

/// Hardware DMA and data-cache coherency abstraction (abstracts SoC DMA channels, descriptor
/// alignment constraints, and DCACHE writeback/invalidation from portable kernel subsystems).
class IDmaHardware {
 public:
  virtual ~IDmaHardware() = default;

  [[nodiscard]] virtual DmaConstraints constraints() const noexcept = 0;
  [[nodiscard]] virtual std::size_t data_cache_line_bytes() const noexcept = 0;

  [[nodiscard]] virtual foundation::Expected<HardwareDmaChannelId> allocate_channel(
      DmaPeripheralSelect peripheral, DmaDirection direction) noexcept = 0;
  [[nodiscard]] virtual foundation::Status release_channel(
      HardwareDmaChannelId channel_id) noexcept = 0;

  [[nodiscard]] virtual foundation::Expected<std::size_t> build_physical_scatter_list(
      std::uintptr_t virtual_address, std::size_t length_bytes,
      std::span<PhysicalScatterSegment> out_segments) const noexcept = 0;

  virtual void prepare_for_dma(std::uintptr_t virtual_address, std::size_t length_bytes,
                               DmaDirection direction) noexcept = 0;
  virtual void complete_after_dma(std::uintptr_t virtual_address, std::size_t length_bytes,
                                  DmaDirection direction) noexcept = 0;
};

}  // namespace gbx::kernel::architecture
