/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Architecture Interfaces)
 * Module: GbxKernelArchitecture
 * File:   AddressSpaceHardware.hpp
 *
 * Portable MMU/MPU and privilege-world isolation interface implemented by
 * concrete SoC realizations. Exposes range mapping, protection updates, cache
 * synchronization, and fault telemetry without dynamic allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Kernel/Abi/MemoryManagement/MemoryTypes.h"
#include "gbx/Foundation/Status.hpp"

namespace gbx::kernel::architecture {

/// Describes a contiguous virtual-to-physical mapping programmed into MMU/MPU hardware.
struct HardwareMappingDescriptor {
  std::uintptr_t virtual_start{0};
  std::uint32_t physical_frame_index{0};
  std::uint32_t frame_count{0};
  GbxMemoryBackingKind backing_kind{GBX_BACKING_PSRAM_PAGED};
  GbxMemoryProtection protection{GBX_MEM_PROT_NONE};
  GbxCachePolicy cache_policy{GBX_CACHE_WRITE_BACK};
  bool accessible_from_user_world{true};
};

/// Describes an explicitly authorized World1 (unprivileged) memory aperture programmed into the
/// target Permission Management System (PMS) or MPU before switching to World1 execution.
struct WorldProtectionRegion {
  std::uintptr_t virtual_start{0};
  std::size_t size_bytes{0};
  GbxMemoryProtection allowed_protection{GBX_MEM_PROT_NONE};
  bool allow_unprivileged_world{true};
  bool allow_peripheral_dma{false};
};

/// Hardware protection or MMU fault telemetry latched by World Controller / PMS / host SIGSEGV.
struct HardwareProtectionViolation {
  std::uintptr_t fault_virtual_address{0};
  GbxMemoryProtection attempted_access{GBX_MEM_PROT_NONE};
  std::uint8_t core_id{0};
  bool from_unprivileged_world{false};
  bool unmapped_mmu_entry{false};
  bool permission_denied_pms{false};
  bool instruction_fetch{false};
};

/// Cumulative MMU, PMS, and invalidation counters reported by the hardware backend.
struct MmuHardwareStatistics {
  std::uint32_t total_mmu_entries{0};
  std::uint32_t mapped_psram_entries{0};
  std::uint32_t mapped_flash_xip_entries{0};
  std::uint32_t active_pms_regions{0};
  std::uint64_t address_space_activations{0};
  std::uint64_t cache_or_tlb_invalidations{0};
};

/// Portable interface to target MMU / MPU / World-isolation hardware.
/// SoC backends program external-memory MMU entries and World0/World1 PMS apertures;
/// host simulator backends emulate mappings with host page protection.
class IAddressSpaceHardware {
 public:
  virtual ~IAddressSpaceHardware() = default;

  [[nodiscard]] virtual GbxMemoryGeometry memory_geometry() const noexcept = 0;

  [[nodiscard]] virtual foundation::Status activate_mappings(
      std::uint32_t address_space_id,
      std::span<const HardwareMappingDescriptor> mappings) noexcept = 0;

  [[nodiscard]] virtual foundation::Status map_single_range(
      std::uint32_t address_space_id, const HardwareMappingDescriptor& mapping) noexcept = 0;

  [[nodiscard]] virtual foundation::Status unmap_single_range(
      std::uint32_t address_space_id, std::uintptr_t virtual_start,
      std::uint32_t frame_count) noexcept = 0;

  [[nodiscard]] virtual foundation::Status update_range_protection(
      std::uint32_t address_space_id, std::uintptr_t virtual_start, std::uint32_t frame_count,
      GbxMemoryProtection new_protection) noexcept = 0;

  /// Programs World1 PMS / MPU region apertures for the active process on the calling core.
  [[nodiscard]] virtual foundation::Status configure_world_protection(
      std::uint32_t address_space_id,
      std::span<const WorldProtectionRegion> regions) noexcept = 0;

  /// Reads and clears the most recent hardware PMS / MMU fault record on `core_id`.
  [[nodiscard]] virtual bool query_and_clear_protection_violation(
      std::uint8_t core_id, HardwareProtectionViolation& out_violation) noexcept = 0;

  [[nodiscard]] virtual foundation::Status invalidate_address_space(
      std::uint32_t address_space_id) noexcept = 0;

  virtual void synchronize_instruction_cache(std::uintptr_t start,
                                             std::size_t length) noexcept = 0;
  virtual void synchronize_data_cache(std::uintptr_t start, std::size_t length) noexcept = 0;
  virtual void invalidate_data_cache(std::uintptr_t start, std::size_t length) noexcept = 0;

  [[nodiscard]] virtual MmuHardwareStatistics mmu_statistics() const noexcept = 0;
};

}  // namespace gbx::kernel::architecture
