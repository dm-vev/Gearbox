/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Memory Management)
 * Module: GbxKernelMemory
 * File:   VirtualMemoryObject.hpp
 *
 * Reference-counted VirtualMemoryObject representing physical frame collections,
 * zero-copy shared slices, or Copy-on-Write clones. Enforces monotonic sealing
 * and bounded DMA scatter-gather pinning under SpinLock synchronization.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/DirectMemoryAccess.h"
#include "gbx/Kernel/Abi/MemoryManagement/MemoryOperations.h"
#include "gbx/Kernel/Abi/MemoryManagement/MemoryTypes.h"
#include "gbx/Foundation/BitSet.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/FixedVector.hpp"
#include "gbx/Foundation/ReferenceCounted.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Kernel/MemoryManagement/MemoryPager.hpp"
#include "gbx/MemoryManagement/PhysicalFrameAllocator.hpp"

namespace gbx::kernel::memory {

/// Reference-counted VirtualMemoryObject representing physical frames, zero-copy shared slices,
/// or Copy-on-Write clones. Enforces monotonic shared-memory sealing and bounded DMA pinning.
class VirtualMemoryObject : public foundation::ReferenceCounted<VirtualMemoryObject> {
 public:
  static constexpr std::size_t kMaxFramesPerObject = 64;  // Up to 4 MB single object at 64 KB pages

  VirtualMemoryObject(GbxKernelObjectId object_id, std::size_t size_bytes,
                      GbxMemoryBackingKind backing_kind, GbxCachePolicy cache_policy,
                      std::uint16_t creation_flags = GBX_MEM_OBJ_FLAG_NONE) noexcept
      : object_id_(object_id),
        size_bytes_(size_bytes),
        backing_kind_(backing_kind),
        cache_policy_(cache_policy),
        creation_flags_(creation_flags) {}

  [[nodiscard]] GbxKernelObjectId object_id() const noexcept { return object_id_; }
  [[nodiscard]] std::size_t size_bytes() const noexcept {
    foundation::ScopedLock guard(lock_);
    return size_bytes_;
  }
  [[nodiscard]] std::size_t committed_page_count() const noexcept {
    foundation::ScopedLock guard(lock_);
    return frames_.size();
  }
  [[nodiscard]] GbxMemoryBackingKind backing_kind() const noexcept { return backing_kind_; }
  [[nodiscard]] GbxCachePolicy cache_policy() const noexcept { return cache_policy_; }
  [[nodiscard]] std::uint16_t creation_flags() const noexcept { return creation_flags_; }

  /// Shared memory sealing: monotonically adds `requested_seals`.
  /// Rejects GBX_MEM_SEAL_WRITE with StatusCode::Busy if any writable mapping is currently active,
  /// and rejects new seals with StatusCode::MemoryObjectSealed once GBX_MEM_SEAL_FUTURE_SEAL is set.
  [[nodiscard]] foundation::Status seal(
      GbxMemorySealFlags requested_seals = GBX_MEM_SEAL_ALL_IMMUTABLE) noexcept;

  [[nodiscard]] GbxMemorySealFlags seal_flags() const noexcept {
    foundation::ScopedLock guard(lock_);
    return seal_flags_;
  }

  [[nodiscard]] bool has_seal(GbxMemorySealFlags mask) const noexcept {
    foundation::ScopedLock guard(lock_);
    return (seal_flags_ & mask) == mask;
  }

  [[nodiscard]] bool is_sealed() const noexcept {
    foundation::ScopedLock guard(lock_);
    return seal_flags_ != GBX_MEM_SEAL_NONE;
  }

  // Mapping accounting enforcing seal invariants across AddressSpaces.
  [[nodiscard]] foundation::Status register_mapping(bool writable, bool executable) noexcept;
  void unregister_mapping(bool writable) noexcept;
  [[nodiscard]] std::uint32_t active_mapping_count() const noexcept {
    foundation::ScopedLock guard(lock_);
    return active_mappings_;
  }
  [[nodiscard]] std::uint32_t active_writable_mapping_count() const noexcept {
    foundation::ScopedLock guard(lock_);
    return active_writable_mappings_;
  }

  // Copy-on-Write (`clone_cow`) and zero-copy shared slicing.
  [[nodiscard]] foundation::Expected<foundation::ReferencePointer<VirtualMemoryObject>>
  create_shared_slice(GbxKernelObjectId child_object_id, std::size_t offset_bytes,
                      std::size_t length_bytes) noexcept;

  [[nodiscard]] foundation::Expected<foundation::ReferencePointer<VirtualMemoryObject>> clone_cow(
      GbxKernelObjectId child_object_id, std::size_t offset_bytes, std::size_t length_bytes,
      gbx::memory::PhysicalFrameAllocator<128>& frame_allocator) noexcept;

  [[nodiscard]] bool is_copy_on_write_clone() const noexcept {
    return backing_kind_ == GBX_BACKING_COPY_ON_WRITE;
  }

  [[nodiscard]] bool is_page_copy_on_write(std::size_t page_index) const noexcept {
    foundation::ScopedLock guard(lock_);
    return cow_shared_pages_.test(page_index);
  }

  void mark_page_copy_on_write(std::size_t page_index) noexcept {
    foundation::ScopedLock guard(lock_);
    cow_shared_pages_.set(page_index);
  }

  /// Replaces a shared CoW frame at `page_index` with a newly copied private frame (or promotes
  /// in-place if physical frame refcount is already 1).
  [[nodiscard]] foundation::Status resolve_copy_on_write_page(
      std::size_t page_index, gbx::memory::PhysicalFrame private_frame,
      gbx::memory::PhysicalFrameAllocator<128>& frame_allocator) noexcept;

  [[nodiscard]] const foundation::ReferencePointer<VirtualMemoryObject>& parent_object()
      const noexcept {
    return parent_slice_;
  }
  [[nodiscard]] std::size_t slice_offset_bytes() const noexcept { return slice_offset_bytes_; }

  // DMA scatter-gather pinning with strict alignment, segment count, and byte-quota enforcement.
  [[nodiscard]] foundation::Expected<GbxDmaPinInfo> pin_for_dma(std::size_t offset_bytes,
                                                                std::size_t length_bytes) noexcept;

  [[nodiscard]] foundation::Expected<GbxDmaPinInfo> pin_for_dma_checked(
      const GbxDmaPinRequest& request, std::size_t max_pinned_bytes_limit) noexcept;

  [[nodiscard]] foundation::Status unpin_for_dma(std::size_t released_bytes = 0) noexcept;

  [[nodiscard]] bool is_pinned() const noexcept {
    foundation::ScopedLock guard(lock_);
    return pin_count_ > 0;
  }
  [[nodiscard]] std::uint32_t pin_count() const noexcept {
    foundation::ScopedLock guard(lock_);
    return pin_count_;
  }
  [[nodiscard]] std::size_t pinned_bytes() const noexcept {
    foundation::ScopedLock guard(lock_);
    return pinned_bytes_;
  }

  // Direct object size, data, and residency management.
  [[nodiscard]] foundation::Status resize(
      std::size_t new_size_bytes,
      gbx::memory::PhysicalFrameAllocator<128>& frame_allocator) noexcept;

  [[nodiscard]] foundation::Status read_bytes(std::size_t offset_bytes,
                                              std::span<std::uint8_t> destination) const noexcept;

  [[nodiscard]] foundation::Status write_bytes(std::size_t offset_bytes,
                                               std::span<const std::uint8_t> source) noexcept;

  [[nodiscard]] foundation::Status commit_range(
      std::size_t offset_bytes, std::size_t length_bytes,
      gbx::memory::PhysicalFrameAllocator<128>& frame_allocator) noexcept;

  [[nodiscard]] foundation::Status decommit_range(
      std::size_t offset_bytes, std::size_t length_bytes,
      gbx::memory::PhysicalFrameAllocator<128>& frame_allocator) noexcept;

  [[nodiscard]] foundation::Status zero_range(std::size_t offset_bytes,
                                              std::size_t length_bytes) noexcept;

  void release_all_frames(gbx::memory::PhysicalFrameAllocator<128>& frame_allocator) noexcept;

  void attach_pager(IMemoryPager* pager_backend) noexcept {
    foundation::ScopedLock guard(lock_);
    pager_ = pager_backend;
  }
  [[nodiscard]] IMemoryPager* pager() const noexcept {
    foundation::ScopedLock guard(lock_);
    return pager_;
  }

  void set_debug_name(std::string_view new_name) noexcept {
    foundation::ScopedLock guard(lock_);
    debug_name_.assign(new_name);
  }
  [[nodiscard]] std::string_view debug_name() const noexcept { return debug_name_.view(); }

  [[nodiscard]] foundation::Status attach_frame(gbx::memory::PhysicalFrame frame) noexcept;
  [[nodiscard]] foundation::Expected<gbx::memory::PhysicalFrame> frame_at(
      std::size_t page_index) const noexcept;

  [[nodiscard]] GbxMemoryObjectInfo query_info() const noexcept;
  void destroy_self() noexcept;

 private:
  mutable foundation::SpinLock lock_{};
  GbxKernelObjectId object_id_{0};
  std::size_t size_bytes_{0};
  GbxMemoryBackingKind backing_kind_{GBX_BACKING_PSRAM_PAGED};
  GbxCachePolicy cache_policy_{GBX_CACHE_WRITE_BACK};
  std::uint16_t creation_flags_{GBX_MEM_OBJ_FLAG_NONE};
  GbxMemorySealFlags seal_flags_{GBX_MEM_SEAL_NONE};
  std::uint32_t pin_count_{0};
  std::size_t pinned_bytes_{0};
  std::uint32_t active_mappings_{0};
  std::uint32_t active_writable_mappings_{0};
  foundation::ReferencePointer<VirtualMemoryObject> parent_slice_{};
  std::size_t slice_offset_bytes_{0};
  IMemoryPager* pager_{nullptr};
  foundation::StaticString<23> debug_name_{};
  foundation::BitSet<kMaxFramesPerObject> cow_shared_pages_{};
  foundation::FixedVector<gbx::memory::PhysicalFrame, kMaxFramesPerObject> frames_{};
};

}  // namespace gbx::kernel::memory
