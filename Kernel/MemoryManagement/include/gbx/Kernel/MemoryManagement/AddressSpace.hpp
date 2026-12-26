/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Memory Management)
 * Module: GbxKernelMemory
 * File:   AddressSpace.hpp
 *
 * Per-process virtual address space enforcing strict W^X protection, VMO seal
 * rules, guard-page isolation, and deterministic or ASLR range allocation.
 * Uses intrusive RB-tree nodes and delegates MMU/PMS updates to hardware HAL.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/MemoryManagement/MemoryOperations.h"
#include "gbx/Kernel/Abi/MemoryManagement/MemoryTypes.h"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/FixedVector.hpp"
#include "gbx/Foundation/IntrusiveRedBlackTree.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Kernel/Architecture/AddressSpaceHardware.hpp"
#include "gbx/Kernel/MemoryManagement/VirtualMemoryRegion.hpp"

namespace gbx::kernel::memory {

/// Hardware-independent per-Process AddressSpace enforcing strict W^X (Write XOR Execute),
/// shared-memory seal constraints, guard-page isolation, and deterministic/ASLR window allocation.
/// Delegates hardware MMU/MPU/PMS programming strictly through architecture::IAddressSpaceHardware.
class AddressSpace {
 public:
  static constexpr std::size_t kMaxCompiledHardwareMappings = 32;

  explicit AddressSpace(GbxProcessId owner_process_id, std::uint64_t aslr_seed = 0) noexcept
      : owner_process_id_(owner_process_id), aslr_prng_state_(aslr_seed) {}
  AddressSpace(const AddressSpace&) = delete;
  AddressSpace& operator=(const AddressSpace&) = delete;

  /// Validates W^X invariant and VMO seal compatibility before mapping or mprotect.
  [[nodiscard]] static foundation::Status validate_wx_and_seals(
      const VirtualMemoryObject* backing_object, GbxMemoryProtection protection) noexcept {
    if (gbx_memory_protection_violates_wx(protection)) {
      return foundation::StatusCode::WriteXorExecuteViolation;
    }
    if (backing_object != nullptr) {
      if ((protection & GBX_MEM_PROT_WRITE) != 0U &&
          backing_object->has_seal(GBX_MEM_SEAL_WRITE) &&
          !backing_object->is_copy_on_write_clone()) {
        return foundation::StatusCode::MemoryObjectSealed;
      }
      if ((protection & GBX_MEM_PROT_EXECUTE) != 0U &&
          backing_object->has_seal(GBX_MEM_SEAL_EXECUTABLE_MAPPING)) {
        return foundation::StatusCode::MemoryObjectSealed;
      }
    }
    return foundation::Status::ok();
  }

  void configure_aslr_seed(std::uint64_t seed) noexcept {
    foundation::ScopedLock guard(lock_);
    aslr_prng_state_ = seed;
  }

  [[nodiscard]] foundation::Status map_region(VirtualMemoryRegion& region) noexcept;
  [[nodiscard]] foundation::Status unmap_region(std::uintptr_t virtual_start) noexcept;
  [[nodiscard]] foundation::Status protect_region(std::uintptr_t virtual_start,
                                                  std::size_t length_bytes,
                                                  GbxMemoryProtection new_protection) noexcept;

  /// Deterministic first-fit aligned virtual address allocator inside [window_base, window_limit).
  [[nodiscard]] foundation::Expected<std::uintptr_t> allocate_virtual_range(
      std::uintptr_t window_base, std::uintptr_t window_limit, std::size_t size_bytes,
      std::size_t alignment_bytes, GbxMemoryMapFlags map_flags = GBX_MEM_MAP_AUTO_PLACE) const
      noexcept;

  /// Entropy-randomized ASLR virtual window allocator inside [window_base, window_limit),
  /// falling back deterministically across candidate page slots on collision.
  [[nodiscard]] foundation::Expected<std::uintptr_t> allocate_aslr_virtual_range(
      std::uintptr_t window_base, std::uintptr_t window_limit, std::size_t size_bytes,
      std::size_t alignment_bytes, std::uint8_t entropy_bits = 7,
      GbxMemoryMapFlags map_flags = GBX_MEM_MAP_RANDOMIZE_ASLR) noexcept;

  [[nodiscard]] VirtualMemoryRegion* find_region_containing(
      std::uintptr_t address) const noexcept;

  /// Checks whether `address` falls inside a guard page below/above an adjacent region.
  [[nodiscard]] bool is_guard_page_hit(std::uintptr_t fault_address,
                                       std::size_t page_size_bytes) const noexcept;

  [[nodiscard]] foundation::Expected<GbxMemoryMappingInfo> query_mapping(
      std::uintptr_t address) const noexcept;

  [[nodiscard]] std::size_t enumerate_mappings(
      std::span<GbxMemoryMappingInfo> out_mappings) const noexcept;

  /// Validates whether a user pointer range [address, address + length) is mapped with required_prot.
  [[nodiscard]] foundation::Status validate_user_access(
      std::uintptr_t address, std::size_t length, GbxMemoryProtection required_prot) const noexcept;

  void mark_hardware_plan_dirty() noexcept {
    foundation::ScopedLock guard(lock_);
    hardware_plan_dirty_ = true;
  }

  [[nodiscard]] foundation::Status activate_on_hardware(
      architecture::IAddressSpaceHardware& hardware) noexcept;
  void unmap_all() noexcept;

  [[nodiscard]] GbxProcessId owner_process_id() const noexcept { return owner_process_id_; }
  [[nodiscard]] std::size_t region_count() const noexcept {
    foundation::ScopedLock guard(lock_);
    return regions_.size();
  }
  [[nodiscard]] std::size_t total_mapped_bytes() const noexcept {
    foundation::ScopedLock guard(lock_);
    return total_mapped_bytes_;
  }

 private:
  mutable foundation::SpinLock lock_{};
  GbxProcessId owner_process_id_{0};
  std::uint64_t aslr_prng_state_{0};
  std::size_t total_mapped_bytes_{0};
  foundation::IntrusiveRedBlackTree<VirtualMemoryRegion, VirtualMemoryRegionKey,
                                    AddressSpaceRegionTag>
      regions_{};
  foundation::FixedVector<architecture::HardwareMappingDescriptor, kMaxCompiledHardwareMappings>
      compiled_mappings_{};
  bool hardware_plan_dirty_{true};
};

}  // namespace gbx::kernel::memory
