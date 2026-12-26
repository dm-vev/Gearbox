/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Memory Management)
 * Module: GbxKernelMemory
 * File:   MemoryPager.hpp
 *
 * Demand-paging backend interface (IMemoryPager) and Stage-1 global LRU page
 * frame reclaimer. Tracks clean/dirty/pinned residency with intrusive list
 * nodes under SpinLock protection to avoid heap allocation during OOM.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/IntrusiveList.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/MemoryManagement/PhysicalFrameAllocator.hpp"

namespace gbx::kernel::memory {

class VirtualMemoryObject;

enum class PageResidencyState : std::uint8_t {
  Uncommitted = 0,
  CleanEvictable = 1,  // Can be reclaimed immediately under PSRAM pressure (ROMs, maps, books, XIP)
  DirtyWriteback = 2,  // Must be flushed via IMemoryPager::writeback_page before eviction
  PinnedDma = 3,       // Non-evictable while hardware DMA or kernel lock is active
};

struct DirtyPageRange {
  std::size_t offset_bytes{0};
  std::size_t length_bytes{0};
};

/// Backing provider for demand-paged / memory-mapped files on removable storage or user pagers.
class IMemoryPager {
 public:
  virtual ~IMemoryPager() = default;

  [[nodiscard]] virtual foundation::Status populate_page(
      GbxKernelObjectId memory_object_id, std::size_t page_offset_bytes,
      std::span<std::uint8_t> destination_frame) noexcept = 0;

  [[nodiscard]] virtual foundation::Status writeback_page(
      GbxKernelObjectId memory_object_id, std::size_t page_offset_bytes,
      std::span<const std::uint8_t> dirty_frame) noexcept = 0;

  virtual void fail_page_range([[maybe_unused]] GbxKernelObjectId memory_object_id,
                               [[maybe_unused]] std::size_t offset_bytes,
                               [[maybe_unused]] std::size_t length_bytes,
                               [[maybe_unused]] foundation::Status failure_reason) noexcept {}

  virtual void on_memory_object_detached(
      [[maybe_unused]] GbxKernelObjectId memory_object_id) noexcept {}
};

struct PageReclaimWatermarks {
  std::size_t warning_free_frames{12};
  std::size_t critical_free_frames{4};
  std::size_t emergency_reserve_frames{2};
};

struct ReclaimablePageLruTag {};

struct EvictablePageRecord : public foundation::IntrusiveListNode<ReclaimablePageLruTag> {
  VirtualMemoryObject* owner_memory_object{nullptr};
  std::uint32_t page_index_in_object{0};
  std::uint32_t physical_frame_index{0};
  PageResidencyState state{PageResidencyState::Uncommitted};
};

/// Stage-1 OOM global LRU page reclaimer freeing CleanEvictable / DirtyWriteback frames
/// before escalating to app cache-trim signals or LRU Process checkpointing.
class PageFrameReclaimer {
 public:
  constexpr PageFrameReclaimer() noexcept = default;
  PageFrameReclaimer(const PageFrameReclaimer&) = delete;
  PageFrameReclaimer& operator=(const PageFrameReclaimer&) = delete;

  void configure_watermarks(const PageReclaimWatermarks& watermarks) noexcept {
    foundation::ScopedLock guard(lock_);
    watermarks_ = watermarks;
  }

  [[nodiscard]] PageReclaimWatermarks watermarks() const noexcept {
    foundation::ScopedLock guard(lock_);
    return watermarks_;
  }

  void register_evictable_page(EvictablePageRecord& record) noexcept;
  void touch_page(EvictablePageRecord& record) noexcept;
  void mark_page_dirty(EvictablePageRecord& record) noexcept;
  void mark_page_pinned(EvictablePageRecord& record) noexcept;
  void unpin_page(EvictablePageRecord& record, bool was_modified) noexcept;
  void unregister_page(EvictablePageRecord& record) noexcept;
  void purge_for_memory_object(const VirtualMemoryObject& owner_object) noexcept;

  /// Flushes up to `max_pages` DirtyWriteback pages via their owner VMO's IMemoryPager.
  [[nodiscard]] std::size_t flush_dirty_pages(std::size_t max_pages) noexcept;

  /// Attempts to reclaim up to `target_frames` clean/writeback frames back into `frame_allocator`.
  [[nodiscard]] std::size_t reclaim_frames(
      std::size_t target_frames,
      gbx::memory::PhysicalFrameAllocator<128>& frame_allocator) noexcept;

  [[nodiscard]] std::size_t evictable_count() const noexcept {
    foundation::ScopedLock guard(lock_);
    return lru_pages_.size();
  }

  [[nodiscard]] std::size_t dirty_count() const noexcept {
    foundation::ScopedLock guard(lock_);
    return dirty_page_count_;
  }

  [[nodiscard]] std::uint64_t total_reclaimed_frames() const noexcept {
    foundation::ScopedLock guard(lock_);
    return total_reclaimed_frames_;
  }

 private:
  mutable foundation::SpinLock lock_{};
  PageReclaimWatermarks watermarks_{};
  foundation::IntrusiveList<EvictablePageRecord, ReclaimablePageLruTag> lru_pages_{};
  std::size_t dirty_page_count_{0};
  std::uint64_t total_reclaimed_frames_{0};
};

}  // namespace gbx::kernel::memory
