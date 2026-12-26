/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSystem
 * File:   SharedMemory.hpp
 *
 * Layer 2 process, thread, clock, event loop, and shared-memory API header for shared memory.
 * Primary types: MemoryPlacement, MemoryCachePolicy, CacheFlushMode, MemoryPressureLevel.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::system {

// Physical backing classification for a kernel SharedMemory object (`VirtualMemoryObject`).
// Encodings match frozen `GbxMemoryBackingKind` (`Kernel/Abi/MemoryManagement/MemoryTypes.h`)
// 1-to-1; World0 internal SRAM is strictly isolated and never exposed to World1 VMOs.
enum class MemoryPlacement : std::uint8_t {
  PsramDefault = 0,          // GBX_BACKING_PSRAM_PAGED (MMU-paged external PSRAM, 64 KB on ESP32-S3)
  PsramPaged = 0,            // Exact ABI alias for GBX_BACKING_PSRAM_PAGED
  DmaContiguous = 1,         // GBX_BACKING_PSRAM_CONTIGUOUS_DMA (physically contiguous DMA frames)
  FlashXipCache = 2,         // GBX_BACKING_FLASH_XIP_SLOT (read-only Flash XIP LRU cache slot)
  SliceClone = 3,            // GBX_BACKING_SLICE_CLONE (zero-copy shared sub-range slice)
  DemandPagedEvictable = 4,  // GBX_BACKING_PAGER_EVICTABLE (evictable VFS pager-backed cache)
  PhysicalMmio = 5,          // GBX_BACKING_PHYSICAL_MMIO (capability-gated peripheral aperture)
  CopyOnWrite = 6,           // GBX_BACKING_COPY_ON_WRITE (private CoW clone sharing parent frames)
};

enum class MemoryCachePolicy : std::uint8_t {
  WriteBack = 0,
  WriteThrough = 1,
  UncachedDma = 2,
};

// CPU data-cache maintenance opcodes matching `GbxMemoryCommitOp` (`4..6`).
enum class CacheFlushMode : std::uint8_t {
  WriteBackData = 4,            // GBX_MEM_OP_CACHE_CLEAN (flush CPU D-cache to RAM before DMA TX)
  InvalidateData = 5,           // GBX_MEM_OP_CACHE_INVALIDATE (invalidate CPU D-cache after DMA RX)
  WriteBackInvalidateData = 6,  // GBX_MEM_OP_CACHE_CLEAN_INV (clean + invalidate CPU D-cache)
};

// System-wide PSRAM OOM reclamation pressure levels (`GbxMemoryPressureLevel`).
enum class MemoryPressureLevel : std::uint8_t {
  Normal = 0,
  Warning = 1,
  Critical = 2,
};

struct MemoryPressureSnapshot {
  MemoryPressureLevel level{MemoryPressureLevel::Normal};
  std::uint32_t free_ram_bytes{0};
  std::uint32_t target_reclaim_bytes{0};

  [[nodiscard]] constexpr bool should_trim_caches() const noexcept {
    return level != MemoryPressureLevel::Normal;
  }
};

enum class SharedMemoryFlag : std::uint32_t {
  None = 0U,
  Resizable = (1U << 0),
  ZeroOnCommit = (1U << 1),
  EvictableCache = (1U << 2),
};

using SharedMemoryFlags = foundation::Flags<SharedMemoryFlag>;

[[nodiscard]] constexpr SharedMemoryFlags operator|(SharedMemoryFlag lhs,
                                                    SharedMemoryFlag rhs) noexcept {
  return SharedMemoryFlags{lhs} | SharedMemoryFlags{rhs};
}

// DMA scatter-gather pinning flags matching `GbxDmaPinFlags` (`MemoryOperations.h`).
enum class DmaPinFlag : std::uint32_t {
  None = 0U,
  DeviceToMemory = (1U << 0),      // GBX_DMA_PIN_DEVICE_TO_MEMORY (DMA RX into RAM)
  MemoryToDevice = (1U << 1),      // GBX_DMA_PIN_MEMORY_TO_DEVICE (DMA TX from RAM)
  ContiguousRequired = (1U << 2),  // GBX_DMA_PIN_CONTIGUOUS_REQUIRED
};

using DmaPinFlags = foundation::Flags<DmaPinFlag>;

[[nodiscard]] constexpr DmaPinFlags operator|(DmaPinFlag lhs, DmaPinFlag rhs) noexcept {
  return DmaPinFlags{lhs} | DmaPinFlags{rhs};
}

struct PhysicalDmaSegment {
  std::uintptr_t physical_address{0};
  std::size_t length_bytes{0};
};

struct DmaPinResult {
  static constexpr std::size_t kMaxScatterSegments = 16U;

  std::uint32_t segment_count{0};
  std::array<PhysicalDmaSegment, kMaxScatterSegments> segments{};

  [[nodiscard]] std::span<const PhysicalDmaSegment> active_segments() const noexcept {
    const std::size_t clamped =
        (segment_count <= kMaxScatterSegments) ? segment_count : kMaxScatterSegments;
    return std::span<const PhysicalDmaSegment>{segments.data(), clamped};
  }

  [[nodiscard]] constexpr std::size_t total_pinned_bytes() const noexcept {
    const std::size_t clamped =
        (segment_count <= kMaxScatterSegments) ? segment_count : kMaxScatterSegments;
    std::size_t sum = 0U;
    for (std::size_t i = 0U; i < clamped; ++i) {
      sum += segments[i].length_bytes;
    }
    return sum;
  }
};

struct DmaPinOptions {
  std::size_t offset_bytes{0};
  std::size_t length_bytes{0};  // 0 = full remaining size of SharedMemory from offset_bytes
  std::uint32_t required_alignment_bytes{4};
  std::uint32_t max_scatter_segments{
      static_cast<std::uint32_t>(DmaPinResult::kMaxScatterSegments)};
  DmaPinFlags flags{DmaPinFlag::MemoryToDevice};
};

// Monotonic sealing bits preventing mutation, resizing, or executable remapping before zero-copy
// SharedMemory handoff across isolated World1 processes.
enum class SealPermission : std::uint32_t {
  None = 0U,
  Write = (1U << 0),              // Forbids all future writes and writable mappings
  Shrink = (1U << 1),             // Forbids shrinking object size
  Grow = (1U << 2),               // Forbids growing object size
  ExecutableMapping = (1U << 3),  // Forbids mapping with `MapProtection::Execute`
  FutureSeal = (1U << 4),         // Freezes the seal mask itself against further additions
};

class SealPermissions : public foundation::Flags<SealPermission> {
 public:
  using Base = foundation::Flags<SealPermission>;
  using Base::Base;

  constexpr SealPermissions() noexcept = default;
  constexpr SealPermissions(Base base_flags) noexcept : Base(base_flags) {}

  static constexpr SealPermission None = SealPermission::None;
  static constexpr SealPermission Write = SealPermission::Write;
  static constexpr SealPermission Shrink = SealPermission::Shrink;
  static constexpr SealPermission Grow = SealPermission::Grow;
  static constexpr SealPermission ExecutableMapping = SealPermission::ExecutableMapping;
  static constexpr SealPermission FutureSeal = SealPermission::FutureSeal;

  [[nodiscard]] static constexpr SealPermissions all_immutable() noexcept {
    return SealPermissions{SealPermission::Write} | SealPermissions{SealPermission::Shrink} |
           SealPermissions{SealPermission::Grow} |
           SealPermissions{SealPermission::ExecutableMapping} |
           SealPermissions{SealPermission::FutureSeal};
  }

  [[nodiscard]] static constexpr SealPermissions immutable_executable_image() noexcept {
    return SealPermissions{SealPermission::Write} | SealPermissions{SealPermission::Shrink} |
           SealPermissions{SealPermission::Grow} | SealPermissions{SealPermission::FutureSeal};
  }

  [[nodiscard]] constexpr SealPermissions operator|(SealPermissions rhs) const noexcept {
    return SealPermissions{static_cast<Base>(*this) | static_cast<Base>(rhs)};
  }

  [[nodiscard]] constexpr SealPermissions operator&(SealPermissions rhs) const noexcept {
    return SealPermissions{static_cast<Base>(*this) & static_cast<Base>(rhs)};
  }

  [[nodiscard]] constexpr SealPermissions operator~() const noexcept {
    return SealPermissions{~static_cast<Base>(*this)};
  }

  constexpr SealPermissions& operator|=(SealPermissions rhs) noexcept {
    static_cast<Base&>(*this) |= static_cast<Base>(rhs);
    return *this;
  }

  constexpr SealPermissions& operator&=(SealPermissions rhs) noexcept {
    static_cast<Base&>(*this) &= static_cast<Base>(rhs);
    return *this;
  }

  [[nodiscard]] constexpr bool operator==(const SealPermissions&) const noexcept = default;
};

[[nodiscard]] constexpr SealPermissions operator|(SealPermission lhs,
                                                  SealPermission rhs) noexcept {
  return SealPermissions{lhs} | SealPermissions{rhs};
}

[[nodiscard]] constexpr SealPermissions operator|(SealPermissions lhs,
                                                  SealPermission rhs) noexcept {
  return lhs | SealPermissions{rhs};
}

[[nodiscard]] constexpr SealPermissions operator|(SealPermission lhs,
                                                  SealPermissions rhs) noexcept {
  return SealPermissions{lhs} | rhs;
}

struct MemorySystemGeometry {
  std::size_t page_size_bytes{65536};
  std::uintptr_t user_code_window_base{0};
  std::uintptr_t user_data_window_base{0};
  std::uint32_t external_ram_frame_count{0};
  std::uint32_t xip_cache_slot_count{0};
};

struct SharedMemorySnapshot {
  KernelObjectId object_id{};
  std::size_t size_bytes{0};
  std::uint32_t committed_pages{0};
  MemoryPlacement placement{MemoryPlacement::PsramDefault};
  MemoryCachePolicy cache_policy{MemoryCachePolicy::WriteBack};
  SealPermissions seals{};
  bool is_sealed{false};
  bool is_dma_pinned{false};
};

class ScopedDmaPin;

// Move-only RAII user-space handle to a kernel SharedMemory object (`VirtualMemoryObject`)
// supporting zero-copy slicing, Copy-on-Write cloning, page commit/decommit for OOM cache trimming,
// DMA scatter-gather pinning, cache maintenance, monotonic sealing, and direct scatter I/O.
class SharedMemory {
 public:
  static constexpr std::size_t kMaxDebugNameLength = 23;

  SharedMemory() noexcept = default;
  SharedMemory(DescriptorHandle owned_handle, std::size_t initial_size_bytes,
               MemoryPlacement placement = MemoryPlacement::PsramDefault) noexcept
      : handle_(std::move(owned_handle)),
        cached_size_bytes_(initial_size_bytes),
        placement_(placement) {}

  SharedMemory(const SharedMemory&) = delete;
  SharedMemory& operator=(const SharedMemory&) = delete;

  SharedMemory(SharedMemory&& other) noexcept
      : handle_(std::move(other.handle_)),
        cached_size_bytes_(std::exchange(other.cached_size_bytes_, 0)),
        placement_(other.placement_) {}

  SharedMemory& operator=(SharedMemory&& other) noexcept {
    if (this != &other) {
      handle_ = std::move(other.handle_);
      cached_size_bytes_ = std::exchange(other.cached_size_bytes_, 0);
      placement_ = other.placement_;
    }
    return *this;
  }

  ~SharedMemory() noexcept = default;

  [[nodiscard]] static foundation::Expected<SharedMemory> create(
      std::size_t size_bytes,
      MemoryPlacement placement = MemoryPlacement::PsramDefault,
      SharedMemoryFlags flags = SharedMemoryFlags{SharedMemoryFlag::ZeroOnCommit},
      MemoryCachePolicy cache_policy = MemoryCachePolicy::WriteBack) noexcept;

  [[nodiscard]] static foundation::Expected<SharedMemory> adopt_handle(
      DescriptorHandle raw_memory_handle) noexcept;

  [[nodiscard]] static foundation::Expected<MemorySystemGeometry> query_geometry() noexcept;

  // Queries current system PSRAM pressure (`GBX_SYSCALL_MEMORY_PRESSURE_QUERY`).
  [[nodiscard]] static foundation::Expected<MemoryPressureSnapshot>
  query_memory_pressure() noexcept;

  // Acknowledges completion of an app-level cache-trim cycle (`GBX_SYSCALL_MEMORY_CACHE_TRIM_COMPLETE`).
  [[nodiscard]] static foundation::Status notify_cache_trim_complete(
      std::size_t reclaimed_bytes) noexcept;

  [[nodiscard]] static foundation::Status unpin_dma_handle(BorrowedHandle memory_handle) noexcept;

  [[nodiscard]] static foundation::Status flush_cache_handle(
      BorrowedHandle memory_handle, CacheFlushMode mode, std::size_t offset_bytes,
      std::size_t length_bytes) noexcept;

  [[nodiscard]] bool is_valid() const noexcept { return handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_valid(); }
  [[nodiscard]] BorrowedHandle handle() const noexcept { return handle_.borrow(); }
  [[nodiscard]] DescriptorHandle release_handle() noexcept {
    cached_size_bytes_ = 0;
    return std::move(handle_);
  }

  [[nodiscard]] std::size_t size_bytes() const noexcept { return cached_size_bytes_; }
  [[nodiscard]] MemoryPlacement placement() const noexcept { return placement_; }

  // Creates a zero-copy shared sub-range view `[offset_bytes, offset_bytes + length_bytes)`.
  [[nodiscard]] foundation::Expected<SharedMemory> create_slice(
      std::size_t offset_bytes, std::size_t length_bytes) const noexcept;

  // Creates a private Copy-on-Write clone sharing physical frames until either side mutates them.
  // Passing `length_bytes == 0` clones from `offset_bytes` through `size_bytes()`.
  [[nodiscard]] foundation::Expected<SharedMemory> clone_copy_on_write(
      std::size_t offset_bytes = 0, std::size_t length_bytes = 0) const noexcept;

  // Resizes a `SharedMemoryFlag::Resizable` object when not sealed against `Grow`/`Shrink`.
  [[nodiscard]] foundation::Status resize(std::size_t new_size_bytes) noexcept;

  // Monotonically applies `permissions_to_seal`. Cannot be undone once applied.
  [[nodiscard]] foundation::Status seal(
      SealPermissions permissions_to_seal = SealPermissions::all_immutable()) const noexcept;

  // Ensures physical PSRAM frames back `[offset_bytes, offset_bytes + length_bytes)`
  // (`GBX_MEM_OP_COMMIT` over `GBX_SYSCALL_MEMORY_OBJECT_COMMIT_OP`).
  [[nodiscard]] foundation::Status commit_range(std::size_t offset_bytes,
                                                std::size_t length_bytes) const noexcept;

  // Releases physical backing frames for `[offset_bytes, offset_bytes + length_bytes)` without
  // destroying the VMO (`GBX_MEM_OP_DECOMMIT`, used to trim tile/glyph/image caches under OOM).
  [[nodiscard]] foundation::Status decommit_range(std::size_t offset_bytes,
                                                  std::size_t length_bytes) const noexcept;

  [[nodiscard]] foundation::Status zero_range(std::size_t offset_bytes,
                                              std::size_t length_bytes) const noexcept;

  [[nodiscard]] foundation::Status flush_cache_range(CacheFlushMode mode, std::size_t offset_bytes,
                                                     std::size_t length_bytes) const noexcept {
    return flush_cache_handle(handle_.borrow(), mode, offset_bytes, length_bytes);
  }

  // Pins physical scatter-gather DMA segments (`GBX_SYSCALL_MEMORY_OBJECT_PIN_DMA`; requires
  // `HandleRight::PinDma` and `ProcessCapability::MemoryPinDma`).
  [[nodiscard]] foundation::Expected<DmaPinResult> pin_dma(
      const DmaPinOptions& options = {}) const noexcept;

  [[nodiscard]] foundation::Expected<ScopedDmaPin> pin_dma_scoped(
      const DmaPinOptions& options = {}) const noexcept;

  // Releases active DMA pin count on this VMO (`GBX_SYSCALL_MEMORY_OBJECT_UNPIN_DMA`).
  [[nodiscard]] foundation::Status unpin_dma() const noexcept {
    return unpin_dma_handle(handle_.borrow());
  }

  // Direct unmapped byte reads and writes across the Call Gate (useful for small headers/frames
  // without consuming a 64 KB ESP32-S3 virtual address window).
  [[nodiscard]] foundation::Status read_bytes(
      std::size_t offset_bytes, std::span<std::uint8_t> destination) const noexcept;

  [[nodiscard]] foundation::Status read_bytes(
      std::size_t offset_bytes, std::span<std::byte> destination) const noexcept {
    return read_bytes(
        offset_bytes,
        std::span<std::uint8_t>{reinterpret_cast<std::uint8_t*>(destination.data()),
                                destination.size()});
  }

  [[nodiscard]] foundation::Status write_bytes(
      std::size_t offset_bytes, std::span<const std::uint8_t> source) const noexcept;

  [[nodiscard]] foundation::Status write_bytes(
      std::size_t offset_bytes, std::span<const std::byte> source) const noexcept {
    return write_bytes(
        offset_bytes,
        std::span<const std::uint8_t>{reinterpret_cast<const std::uint8_t*>(source.data()),
                                      source.size()});
  }

  [[nodiscard]] foundation::Status set_debug_name(std::string_view debug_name) const noexcept;

  [[nodiscard]] foundation::Expected<SharedMemorySnapshot> inspect_memory() const noexcept;

 private:
  DescriptorHandle handle_{};
  std::size_t cached_size_bytes_{0};
  MemoryPlacement placement_{MemoryPlacement::PsramDefault};
};

// Move-only RAII guard automatically unpinning a DMA-pinned `SharedMemory` range on scope exit.
class ScopedDmaPin {
 public:
  ScopedDmaPin() noexcept = default;
  ScopedDmaPin(BorrowedHandle pinned_handle, const DmaPinResult& pin_info) noexcept
      : handle_(pinned_handle), info_(pin_info) {}

  ScopedDmaPin(const ScopedDmaPin&) = delete;
  ScopedDmaPin& operator=(const ScopedDmaPin&) = delete;

  ScopedDmaPin(ScopedDmaPin&& other) noexcept
      : handle_(std::exchange(other.handle_, BorrowedHandle::invalid())),
        info_(std::exchange(other.info_, DmaPinResult{})) {}

  ScopedDmaPin& operator=(ScopedDmaPin&& other) noexcept {
    if (this != &other) {
      (void)unpin();
      handle_ = std::exchange(other.handle_, BorrowedHandle::invalid());
      info_ = std::exchange(other.info_, DmaPinResult{});
    }
    return *this;
  }

  ~ScopedDmaPin() noexcept { (void)unpin(); }

  [[nodiscard]] bool is_pinned() const noexcept { return handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_pinned(); }
  [[nodiscard]] const DmaPinResult& pin_info() const noexcept { return info_; }
  [[nodiscard]] std::span<const PhysicalDmaSegment> segments() const noexcept {
    return info_.active_segments();
  }

  foundation::Status unpin() noexcept {
    if (!handle_.is_valid()) {
      return foundation::Status::ok();
    }
    const BorrowedHandle target = std::exchange(handle_, BorrowedHandle::invalid());
    info_ = DmaPinResult{};
    return SharedMemory::unpin_dma_handle(target);
  }

 private:
  BorrowedHandle handle_{};
  DmaPinResult info_{};
};

inline foundation::Expected<ScopedDmaPin> SharedMemory::pin_dma_scoped(
    const DmaPinOptions& options) const noexcept {
  const auto res = pin_dma(options);
  if (!res.has_value()) {
    return foundation::unexpected(res.error());
  }
  return ScopedDmaPin{handle_.borrow(), res.value()};
}

static_assert(static_cast<std::uint8_t>(MemoryPlacement::PsramDefault) == 0U);
static_assert(static_cast<std::uint8_t>(MemoryPlacement::DmaContiguous) == 1U);
static_assert(static_cast<std::uint8_t>(MemoryPlacement::FlashXipCache) == 2U);
static_assert(static_cast<std::uint8_t>(MemoryPlacement::SliceClone) == 3U);
static_assert(static_cast<std::uint8_t>(MemoryPlacement::DemandPagedEvictable) == 4U);
static_assert(static_cast<std::uint8_t>(MemoryPlacement::PhysicalMmio) == 5U);
static_assert(static_cast<std::uint8_t>(MemoryPlacement::CopyOnWrite) == 6U);
static_assert(static_cast<std::uint8_t>(CacheFlushMode::WriteBackData) == 4U);
static_assert(static_cast<std::uint8_t>(CacheFlushMode::InvalidateData) == 5U);
static_assert(static_cast<std::uint8_t>(CacheFlushMode::WriteBackInvalidateData) == 6U);

}  // namespace gbx::api::system
