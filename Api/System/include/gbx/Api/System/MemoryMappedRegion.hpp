/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSystem
 * File:   MemoryMappedRegion.hpp
 *
 * Layer 2 process, thread, clock, event loop, and shared-memory API header for memory mapped region.
 * Primary types: MapProtectionFlag, MapProtection, MemoryMapFlag, MemoryMapFlags.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <utility>

#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/SharedMemory.hpp"
#include "gbx/Foundation/CheckedMath.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::system {

// Page protection flags strictly enforcing Write-XOR-Execute (W^X): a region may NEVER be
// mapped simultaneously writable and executable (`StatusCode::WriteXorExecuteViolation`).
enum class MapProtectionFlag : std::uint32_t {
  None = 0U,
  Read = (1U << 0),
  Write = (1U << 1),
  Execute = (1U << 2),
};

class MapProtection : public foundation::Flags<MapProtectionFlag> {
 public:
  using Base = foundation::Flags<MapProtectionFlag>;
  using Base::Base;

  constexpr MapProtection() noexcept = default;
  constexpr MapProtection(Base base_flags) noexcept : Base(base_flags) {}

  static constexpr MapProtectionFlag None = MapProtectionFlag::None;
  static constexpr MapProtectionFlag Read = MapProtectionFlag::Read;
  static constexpr MapProtectionFlag Write = MapProtectionFlag::Write;
  static constexpr MapProtectionFlag Execute = MapProtectionFlag::Execute;

  [[nodiscard]] static constexpr MapProtection read_only() noexcept {
    return MapProtection{MapProtectionFlag::Read};
  }

  [[nodiscard]] static constexpr MapProtection read_write() noexcept {
    return MapProtection{MapProtectionFlag::Read} | MapProtection{MapProtectionFlag::Write};
  }

  [[nodiscard]] static constexpr MapProtection read_execute() noexcept {
    return MapProtection{MapProtectionFlag::Read} | MapProtection{MapProtectionFlag::Execute};
  }

  [[nodiscard]] constexpr bool violates_write_xor_execute() const noexcept {
    return has(MapProtectionFlag::Write) && has(MapProtectionFlag::Execute);
  }

  [[nodiscard]] constexpr MapProtection operator|(MapProtection rhs) const noexcept {
    return MapProtection{static_cast<Base>(*this) | static_cast<Base>(rhs)};
  }

  [[nodiscard]] constexpr MapProtection operator&(MapProtection rhs) const noexcept {
    return MapProtection{static_cast<Base>(*this) & static_cast<Base>(rhs)};
  }

  [[nodiscard]] constexpr MapProtection operator~() const noexcept {
    return MapProtection{~static_cast<Base>(*this)};
  }

  constexpr MapProtection& operator|=(MapProtection rhs) noexcept {
    static_cast<Base&>(*this) |= static_cast<Base>(rhs);
    return *this;
  }

  constexpr MapProtection& operator&=(MapProtection rhs) noexcept {
    static_cast<Base&>(*this) &= static_cast<Base>(rhs);
    return *this;
  }

  [[nodiscard]] constexpr bool operator==(const MapProtection&) const noexcept = default;
};

[[nodiscard]] constexpr MapProtection operator|(MapProtectionFlag lhs,
                                                MapProtectionFlag rhs) noexcept {
  return MapProtection{lhs} | MapProtection{rhs};
}

[[nodiscard]] constexpr MapProtection operator|(MapProtection lhs,
                                                MapProtectionFlag rhs) noexcept {
  return lhs | MapProtection{rhs};
}

[[nodiscard]] constexpr MapProtection operator|(MapProtectionFlag lhs,
                                                MapProtection rhs) noexcept {
  return MapProtection{lhs} | rhs;
}

// Address-space placement, guard-page, ASLR, and Copy-on-Write mapping flags matching frozen
// `GbxMemoryMapFlags` in `Kernel/Abi/MemoryManagement/MemoryOperations.h`.
enum class MemoryMapFlag : std::uint32_t {
  AutoPlace = 0U,             // GBX_MEM_MAP_AUTO_PLACE
  SpecificAddress = (1U << 0),// GBX_MEM_MAP_SPECIFIC_VADDR
  GuardBelow = (1U << 1),     // GBX_MEM_MAP_GUARD_BELOW
  GuardAbove = (1U << 2),     // GBX_MEM_MAP_GUARD_ABOVE
  RandomizeAslr = (1U << 3),  // GBX_MEM_MAP_RANDOMIZE_ASLR
  CopyOnWrite = (1U << 4),    // GBX_MEM_MAP_COPY_ON_WRITE
  NoOverwrite = (1U << 5),    // GBX_MEM_MAP_NO_OVERWRITE
};

class MemoryMapFlags : public foundation::Flags<MemoryMapFlag> {
 public:
  using Base = foundation::Flags<MemoryMapFlag>;
  using Base::Base;

  constexpr MemoryMapFlags() noexcept = default;
  constexpr MemoryMapFlags(Base base_flags) noexcept : Base(base_flags) {}

  static constexpr MemoryMapFlag AutoPlace = MemoryMapFlag::AutoPlace;
  static constexpr MemoryMapFlag SpecificAddress = MemoryMapFlag::SpecificAddress;
  static constexpr MemoryMapFlag GuardBelow = MemoryMapFlag::GuardBelow;
  static constexpr MemoryMapFlag GuardAbove = MemoryMapFlag::GuardAbove;
  static constexpr MemoryMapFlag RandomizeAslr = MemoryMapFlag::RandomizeAslr;
  static constexpr MemoryMapFlag CopyOnWrite = MemoryMapFlag::CopyOnWrite;
  static constexpr MemoryMapFlag NoOverwrite = MemoryMapFlag::NoOverwrite;

  [[nodiscard]] static constexpr MemoryMapFlags guarded_stack() noexcept {
    return MemoryMapFlags{MemoryMapFlag::GuardBelow} | MemoryMapFlags{MemoryMapFlag::GuardAbove};
  }

  [[nodiscard]] static constexpr MemoryMapFlags fixed_no_overwrite() noexcept {
    return MemoryMapFlags{MemoryMapFlag::SpecificAddress} |
           MemoryMapFlags{MemoryMapFlag::NoOverwrite};
  }

  [[nodiscard]] constexpr MemoryMapFlags operator|(MemoryMapFlags rhs) const noexcept {
    return MemoryMapFlags{static_cast<Base>(*this) | static_cast<Base>(rhs)};
  }

  [[nodiscard]] constexpr MemoryMapFlags operator&(MemoryMapFlags rhs) const noexcept {
    return MemoryMapFlags{static_cast<Base>(*this) & static_cast<Base>(rhs)};
  }

  [[nodiscard]] constexpr bool operator==(const MemoryMapFlags&) const noexcept = default;
};

[[nodiscard]] constexpr MemoryMapFlags operator|(MemoryMapFlag lhs, MemoryMapFlag rhs) noexcept {
  return MemoryMapFlags{lhs} | MemoryMapFlags{rhs};
}

[[nodiscard]] constexpr MemoryMapFlags operator|(MemoryMapFlags lhs, MemoryMapFlag rhs) noexcept {
  return lhs | MemoryMapFlags{rhs};
}

struct MemoryMappingSnapshot {
  std::uintptr_t virtual_address{0};
  std::size_t size_bytes{0};
  std::size_t object_offset_bytes{0};
  MapProtection protection{};
  KernelObjectId memory_object_id{};
};

// Move-only RAII virtual memory mapping of a `SharedMemory` object inside the calling process's
// user address space. Retains the backing VMO handle and `object_offset_bytes` so data-cache
// maintenance (`flush_cache`) executes cleanly over `GBX_SYSCALL_MEMORY_OBJECT_COMMIT_OP`.
class MemoryMappedRegion {
 public:
  MemoryMappedRegion() noexcept = default;

  MemoryMappedRegion(std::uintptr_t base_address, std::size_t mapped_bytes,
                     MapProtection active_protection,
                     BorrowedHandle backing_handle = BorrowedHandle::invalid(),
                     std::size_t object_offset_bytes = 0U,
                     MemoryMapFlags active_flags = {}) noexcept
      : base_address_(base_address),
        size_bytes_(mapped_bytes),
        object_offset_bytes_(object_offset_bytes),
        backing_handle_(backing_handle),
        protection_(active_protection),
        map_flags_(active_flags) {}

  MemoryMappedRegion(const MemoryMappedRegion&) = delete;
  MemoryMappedRegion& operator=(const MemoryMappedRegion&) = delete;

  MemoryMappedRegion(MemoryMappedRegion&& other) noexcept
      : base_address_(std::exchange(other.base_address_, 0U)),
        size_bytes_(std::exchange(other.size_bytes_, 0U)),
        object_offset_bytes_(std::exchange(other.object_offset_bytes_, 0U)),
        backing_handle_(std::exchange(other.backing_handle_, BorrowedHandle::invalid())),
        protection_(std::exchange(other.protection_, MapProtection{})),
        map_flags_(std::exchange(other.map_flags_, MemoryMapFlags{})) {}

  MemoryMappedRegion& operator=(MemoryMappedRegion&& other) noexcept {
    if (this != &other) {
      (void)unmap();
      base_address_ = std::exchange(other.base_address_, 0U);
      size_bytes_ = std::exchange(other.size_bytes_, 0U);
      object_offset_bytes_ = std::exchange(other.object_offset_bytes_, 0U);
      backing_handle_ = std::exchange(other.backing_handle_, BorrowedHandle::invalid());
      protection_ = std::exchange(other.protection_, MapProtection{});
      map_flags_ = std::exchange(other.map_flags_, MemoryMapFlags{});
    }
    return *this;
  }

  ~MemoryMappedRegion() noexcept { (void)unmap(); }

  // Maps `[offset_bytes, offset_bytes + length_bytes)` of `shared_memory` (`0` length = full size).
  // Fails immediately with `StatusCode::WriteXorExecuteViolation` if `Write | Execute` is passed.
  [[nodiscard]] static foundation::Expected<MemoryMappedRegion> map(
      const SharedMemory& shared_memory,
      MapProtection requested_protection = MapProtection::read_write(),
      std::size_t offset_bytes = 0,
      std::size_t length_bytes = 0,
      MemoryMapFlags flags = {},
      std::uintptr_t desired_virtual_address = 0U) noexcept {
    const std::size_t effective_length =
        (length_bytes != 0U)
            ? length_bytes
            : ((shared_memory.size_bytes() > offset_bytes)
                   ? (shared_memory.size_bytes() - offset_bytes)
                   : 0U);
    return map_handle(shared_memory.handle(), offset_bytes, effective_length,
                      requested_protection, flags, desired_virtual_address);
  }

  // Maps `shared_memory` at a specific virtual address (`GBX_MEM_MAP_SPECIFIC_VADDR`).
  [[nodiscard]] static foundation::Expected<MemoryMappedRegion> map_at(
      std::uintptr_t desired_virtual_address,
      const SharedMemory& shared_memory,
      MapProtection requested_protection = MapProtection::read_write(),
      std::size_t offset_bytes = 0,
      std::size_t length_bytes = 0,
      MemoryMapFlags additional_flags = MemoryMapFlags{MemoryMapFlag::NoOverwrite}) noexcept {
    return map(shared_memory, requested_protection, offset_bytes, length_bytes,
               additional_flags | MemoryMapFlags{MemoryMapFlag::SpecificAddress},
               desired_virtual_address);
  }

  [[nodiscard]] static foundation::Expected<MemoryMappedRegion> map_handle(
      BorrowedHandle memory_handle, std::size_t offset_bytes, std::size_t length_bytes,
      MapProtection requested_protection = MapProtection::read_write(),
      MemoryMapFlags flags = {},
      std::uintptr_t desired_virtual_address = 0U) noexcept;

  [[nodiscard]] bool is_valid() const noexcept {
    return base_address_ != 0U && size_bytes_ != 0U;
  }
  [[nodiscard]] explicit operator bool() const noexcept { return is_valid(); }

  [[nodiscard]] std::uintptr_t virtual_address() const noexcept { return base_address_; }
  [[nodiscard]] std::size_t size_bytes() const noexcept { return size_bytes_; }
  [[nodiscard]] std::size_t object_offset_bytes() const noexcept { return object_offset_bytes_; }
  [[nodiscard]] BorrowedHandle backing_handle() const noexcept { return backing_handle_; }
  [[nodiscard]] MapProtection protection() const noexcept { return protection_; }
  [[nodiscard]] MemoryMapFlags map_flags() const noexcept { return map_flags_; }

  [[nodiscard]] bool is_readable() const noexcept {
    return is_valid() && protection_.has(MapProtectionFlag::Read);
  }
  [[nodiscard]] bool is_writable() const noexcept {
    return is_valid() && protection_.has(MapProtectionFlag::Write);
  }
  [[nodiscard]] bool is_executable() const noexcept {
    return is_valid() && protection_.has(MapProtectionFlag::Execute);
  }

  // Mutable byte view; returns empty span if region is unmapped or lacks `MapProtection::Write`.
  [[nodiscard]] std::span<std::uint8_t> bytes() noexcept {
    if (!is_writable()) {
      return {};
    }
    return std::span<std::uint8_t>{reinterpret_cast<std::uint8_t*>(base_address_), size_bytes_};
  }

  // Read-only byte view; returns empty span if region is unmapped or lacks `MapProtection::Read`.
  [[nodiscard]] std::span<const std::uint8_t> bytes() const noexcept { return const_bytes(); }

  [[nodiscard]] std::span<const std::uint8_t> const_bytes() const noexcept {
    if (!is_readable()) {
      return {};
    }
    return std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(base_address_), size_bytes_};
  }

  // Type-safe aligned span view over trivially copyable structured data inside the mapped region.
  // Fails with `StatusCode::BufferTooSmall` whenever fewer than `sizeof(ElementType)` bytes remain.
  template <typename ElementType>
  requires(std::is_trivially_copyable_v<ElementType>)
  [[nodiscard]] foundation::Expected<std::span<ElementType>> as_span(
      std::size_t byte_offset = 0) noexcept {
    if (!is_valid()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    if constexpr (std::is_const_v<ElementType>) {
      if (!is_readable()) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::AccessDenied});
      }
    } else {
      if (!is_writable()) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::AccessDenied});
      }
    }
    if (byte_offset > size_bytes_) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }
    const std::size_t remaining_bytes = size_bytes_ - byte_offset;
    if (remaining_bytes < sizeof(ElementType)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    const auto start_addr_opt = foundation::checked_add(base_address_, byte_offset);
    if (!start_addr_opt.has_value()) {
      return foundation::unexpected(
          foundation::Status{foundation::StatusCode::InvalidVirtualAddress});
    }
    const std::uintptr_t start_addr = start_addr_opt.value();
    if ((start_addr % alignof(ElementType)) != 0U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidAlignment});
    }
    const std::size_t count = remaining_bytes / sizeof(ElementType);
    return std::span<ElementType>{reinterpret_cast<ElementType*>(start_addr), count};
  }

  template <typename ElementType>
  requires(std::is_trivially_copyable_v<ElementType>)
  [[nodiscard]] foundation::Expected<std::span<const std::remove_const_t<ElementType>>> as_span(
      std::size_t byte_offset = 0) const noexcept {
    using ConstElement = const std::remove_const_t<ElementType>;
    if (!is_valid()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    if (!is_readable()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::AccessDenied});
    }
    if (byte_offset > size_bytes_) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }
    const std::size_t remaining_bytes = size_bytes_ - byte_offset;
    if (remaining_bytes < sizeof(ConstElement)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    const auto start_addr_opt = foundation::checked_add(base_address_, byte_offset);
    if (!start_addr_opt.has_value()) {
      return foundation::unexpected(
          foundation::Status{foundation::StatusCode::InvalidVirtualAddress});
    }
    const std::uintptr_t start_addr = start_addr_opt.value();
    if ((start_addr % alignof(ConstElement)) != 0U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidAlignment});
    }
    const std::size_t count = remaining_bytes / sizeof(ConstElement);
    return std::span<ConstElement>{reinterpret_cast<ConstElement*>(start_addr), count};
  }

  // Updates page permissions while enforcing W^X (`Write | Execute` is always rejected).
  [[nodiscard]] foundation::Status protect(MapProtection new_protection) noexcept;

  // Synchronizes ESP32-S3 PSRAM data caches for DMA transfers over `backing_handle_` at
  // `object_offset_bytes_ + subrange_offset_bytes` (`GBX_SYSCALL_MEMORY_OBJECT_COMMIT_OP`).
  [[nodiscard]] foundation::Status flush_cache(
      CacheFlushMode mode = CacheFlushMode::WriteBackData,
      std::size_t subrange_offset_bytes = 0,
      std::size_t subrange_length_bytes = 0) const noexcept {
    if (!is_valid()) {
      return foundation::StatusCode::InvalidState;
    }
    if (!backing_handle_.is_valid()) {
      return foundation::StatusCode::InvalidHandle;
    }
    if (subrange_offset_bytes > size_bytes_) {
      return foundation::StatusCode::OutOfRange;
    }
    const std::size_t effective_length =
        (subrange_length_bytes != 0U) ? subrange_length_bytes
                                      : (size_bytes_ - subrange_offset_bytes);
    if (!foundation::range_within_bounds(subrange_offset_bytes, effective_length, size_bytes_)) {
      return foundation::StatusCode::OutOfRange;
    }
    const auto vmo_offset = foundation::checked_add(object_offset_bytes_, subrange_offset_bytes);
    if (!vmo_offset.has_value()) {
      return foundation::StatusCode::OutOfRange;
    }
    return SharedMemory::flush_cache_handle(backing_handle_, mode, vmo_offset.value(),
                                            effective_length);
  }

  // Queries kernel `AddressSpace` metadata for this mapping (`GBX_SYSCALL_ADDRESS_SPACE_QUERY`).
  [[nodiscard]] foundation::Expected<MemoryMappingSnapshot> inspect_mapping() const noexcept;

  foundation::Status unmap() noexcept {
    if (!is_valid()) {
      return foundation::Status::ok();
    }
    const std::uintptr_t addr = std::exchange(base_address_, 0U);
    const std::size_t len = std::exchange(size_bytes_, 0U);
    object_offset_bytes_ = 0U;
    backing_handle_ = BorrowedHandle::invalid();
    protection_ = MapProtection{};
    map_flags_ = MemoryMapFlags{};
    return unmap_raw_region(addr, len);
  }

 private:
  [[nodiscard]] static foundation::Status unmap_raw_region(std::uintptr_t base_addr,
                                                           std::size_t length_bytes) noexcept;

  std::uintptr_t base_address_{0U};
  std::size_t size_bytes_{0U};
  std::size_t object_offset_bytes_{0U};
  BorrowedHandle backing_handle_{};
  MapProtection protection_{};
  MemoryMapFlags map_flags_{};
};

static_assert(!MapProtection::read_write().violates_write_xor_execute());
static_assert(!MapProtection::read_execute().violates_write_xor_execute());
static_assert((MapProtection::Read | MapProtection::Write | MapProtection::Execute)
                  .violates_write_xor_execute());
static_assert(static_cast<std::uint32_t>(MemoryMapFlag::SpecificAddress) == (1U << 0));
static_assert(static_cast<std::uint32_t>(MemoryMapFlag::GuardBelow) == (1U << 1));
static_assert(static_cast<std::uint32_t>(MemoryMapFlag::GuardAbove) == (1U << 2));
static_assert(static_cast<std::uint32_t>(MemoryMapFlag::RandomizeAslr) == (1U << 3));
static_assert(static_cast<std::uint32_t>(MemoryMapFlag::CopyOnWrite) == (1U << 4));
static_assert(static_cast<std::uint32_t>(MemoryMapFlag::NoOverwrite) == (1U << 5));

}  // namespace gbx::api::system
