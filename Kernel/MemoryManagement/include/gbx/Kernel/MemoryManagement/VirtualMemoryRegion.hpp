/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Memory Management)
 * Module: GbxKernelMemory
 * File:   VirtualMemoryRegion.hpp
 *
 * Intrusive RB-tree interval node representing a mapped [virtual_start, end)
 * range inside an AddressSpace. Distinguishes logical protection from
 * effective hardware protection while Copy-on-Write traps are armed.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>

#include "gbx/Kernel/Abi/MemoryManagement/MemoryOperations.h"
#include "gbx/Kernel/Abi/MemoryManagement/MemoryTypes.h"
#include "gbx/Foundation/IntrusiveRedBlackTree.hpp"
#include "gbx/Foundation/ReferenceCounted.hpp"
#include "gbx/Kernel/MemoryManagement/VirtualMemoryObject.hpp"

namespace gbx::kernel::memory {

struct AddressSpaceRegionTag {};

/// Hardware-independent interval node inside AddressSpace representing [virtual_start, virtual_end).
/// Tracks logical vs hardware-effective protection (masking WRITE while Copy-on-Write is armed)
/// and optional guard-page sentinels below/above stacks and arenas.
class VirtualMemoryRegion : public foundation::IntrusiveRedBlackNode<AddressSpaceRegionTag> {
 public:
  VirtualMemoryRegion(std::uintptr_t virtual_start, std::size_t size_bytes,
                      foundation::ReferencePointer<VirtualMemoryObject> object,
                      std::size_t object_offset_bytes, GbxMemoryProtection protection,
                      GbxMemoryMapFlags map_flags = GBX_MEM_MAP_AUTO_PLACE) noexcept
      : virtual_start_(virtual_start),
        size_bytes_(size_bytes),
        object_(std::move(object)),
        object_offset_bytes_(object_offset_bytes),
        protection_(protection),
        map_flags_(map_flags),
        copy_on_write_active_(((map_flags & GBX_MEM_MAP_COPY_ON_WRITE) != 0U) ||
                              (object_ && object_->is_copy_on_write_clone())) {}

  [[nodiscard]] std::uintptr_t virtual_start() const noexcept { return virtual_start_; }
  [[nodiscard]] std::uintptr_t virtual_end() const noexcept { return virtual_start_ + size_bytes_; }
  [[nodiscard]] std::size_t size_bytes() const noexcept { return size_bytes_; }
  [[nodiscard]] std::size_t object_offset_bytes() const noexcept { return object_offset_bytes_; }
  [[nodiscard]] GbxMemoryProtection protection() const noexcept { return protection_; }
  [[nodiscard]] GbxMemoryMapFlags map_flags() const noexcept { return map_flags_; }

  /// Hardware MMU/PMS protection suppresses WRITE while Copy-on-Write is armed so first store traps.
  [[nodiscard]] GbxMemoryProtection effective_hardware_protection() const noexcept {
    if (copy_on_write_active_) {
      return protection_ & ~GBX_MEM_PROT_WRITE;
    }
    return protection_;
  }

  void set_protection(GbxMemoryProtection updated_protection) noexcept {
    protection_ = updated_protection;
  }

  [[nodiscard]] bool is_copy_on_write() const noexcept { return copy_on_write_active_; }
  void set_copy_on_write(bool enabled) noexcept { copy_on_write_active_ = enabled; }

  [[nodiscard]] bool has_guard_below() const noexcept {
    return (map_flags_ & GBX_MEM_MAP_GUARD_BELOW) != 0U;
  }
  [[nodiscard]] bool has_guard_above() const noexcept {
    return (map_flags_ & GBX_MEM_MAP_GUARD_ABOVE) != 0U;
  }

  [[nodiscard]] const foundation::ReferencePointer<VirtualMemoryObject>& object() const noexcept {
    return object_;
  }

  [[nodiscard]] bool contains(std::uintptr_t address) const noexcept {
    return address >= virtual_start_ && address < virtual_end();
  }

  [[nodiscard]] bool overlaps(std::uintptr_t start, std::size_t length) const noexcept {
    const std::uintptr_t end = start + length;
    return virtual_start_ < end && start < virtual_end();
  }

  [[nodiscard]] GbxMemoryMappingInfo to_contract_info() const noexcept {
    return GbxMemoryMappingInfo{
        sizeof(GbxMemoryMappingInfo),
        virtual_start_,
        static_cast<std::uint32_t>(size_bytes_),
        static_cast<std::uint32_t>(object_offset_bytes_),
        protection_,
        object_ ? object_->object_id() : 0U,
    };
  }

 private:
  std::uintptr_t virtual_start_{0};
  std::size_t size_bytes_{0};
  foundation::ReferencePointer<VirtualMemoryObject> object_{};
  std::size_t object_offset_bytes_{0};
  GbxMemoryProtection protection_{GBX_MEM_PROT_NONE};
  GbxMemoryMapFlags map_flags_{GBX_MEM_MAP_AUTO_PLACE};
  bool copy_on_write_active_{false};
};

struct VirtualMemoryRegionKey {
  static std::uintptr_t key(const VirtualMemoryRegion& region) noexcept {
    return region.virtual_start();
  }
};

}  // namespace gbx::kernel::memory
