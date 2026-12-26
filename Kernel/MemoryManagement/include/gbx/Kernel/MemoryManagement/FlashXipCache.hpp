/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Memory Management)
 * Module: GbxKernelMemory
 * File:   FlashXipCache.hpp
 *
 * Content-addressed, wear-aware LRU cache over the internal Flash XIP cache
 * partition. Uses fixed static slot storage with an intrusive RB-tree index
 * and LRU list to minimize flash erases under SpinLock synchronization.
 */

#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/IntrusiveList.hpp"
#include "gbx/Foundation/IntrusiveRedBlackTree.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"

namespace gbx::kernel::memory {

/// Content-addressed lookup key uniquely identifying one cached Flash XIP page.
struct FlashXipCacheKey {
  std::uint64_t package_content_hash64{0};
  std::uint16_t segment_index{0};
  std::uint16_t page_in_segment{0};

  [[nodiscard]] constexpr auto operator<=>(const FlashXipCacheKey&) const noexcept = default;
};

struct FlashXipLruTag {};
struct FlashXipTreeTag {};

/// Static cache slot metadata tracking pin count, wear cycles, and validity.
struct FlashXipSlot : public foundation::IntrusiveListNode<FlashXipLruTag>,
                      public foundation::IntrusiveRedBlackNode<FlashXipTreeTag> {
  FlashXipCacheKey key{};
  std::uint16_t flash_slot_index{0};
  std::uint16_t active_pin_count{0};
  std::uint32_t erase_cycles{0};
  bool valid{false};
};

struct FlashXipSlotKeyExtractor {
  static const FlashXipCacheKey& key(const FlashXipSlot& slot) noexcept { return slot.key; }
};

/// Content-addressed wear-aware LRU cache over the internal Flash XIP cache partition.
/// Avoids unnecessary Flash erases when reloading frequently executed images and dynamic libraries.
class FlashXipCache {
 public:
  static constexpr std::size_t kMaxSlots = 140;  // 140 * 64 KB = ~8.75 MB

  [[nodiscard]] foundation::Status initialize(std::uint32_t partition_flash_offset,
                                              std::size_t slot_count) noexcept;
  [[nodiscard]] foundation::Expected<std::uint16_t> lookup_and_pin(
      const FlashXipCacheKey& key) noexcept;
  [[nodiscard]] foundation::Expected<std::uint16_t> acquire_victim_slot(
      const FlashXipCacheKey& new_key) noexcept;
  [[nodiscard]] foundation::Status release_pin(std::uint16_t slot_index) noexcept;

  /// Invalidates cached slots belonging to an updated or uninstalled package when unpinned.
  [[nodiscard]] std::size_t invalidate_package(std::uint64_t package_content_hash64) noexcept;

  [[nodiscard]] std::uint32_t partition_offset() const noexcept { return partition_offset_; }
  [[nodiscard]] std::size_t total_slot_count() const noexcept { return slot_count_; }
  [[nodiscard]] std::size_t used_slot_count() const noexcept {
    foundation::ScopedLock guard(lock_);
    return index_tree_.size();
  }
  [[nodiscard]] std::uint32_t cache_hits() const noexcept { return hits_; }
  [[nodiscard]] std::uint32_t cache_misses() const noexcept { return misses_; }

 private:
  mutable foundation::SpinLock lock_{};
  std::uint32_t partition_offset_{0};
  std::size_t slot_count_{0};
  FlashXipSlot slots_[kMaxSlots]{};
  foundation::IntrusiveList<FlashXipSlot, FlashXipLruTag> lru_list_{};
  foundation::IntrusiveRedBlackTree<FlashXipSlot, FlashXipSlotKeyExtractor, FlashXipTreeTag>
      index_tree_{};
  std::uint32_t hits_{0};
  std::uint32_t misses_{0};
};

}  // namespace gbx::kernel::memory
