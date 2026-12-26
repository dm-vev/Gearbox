/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Virtual File System)
 * Module: GbxKernelVfs
 * File:   BlockBufferCache.hpp
 *
 * Fixed-capacity block buffer cache with tiered writeback ordering (data,
 * allocation metadata, commit root) to keep removable-storage updates
 * crash-consistent. Indexed by generation-tagged block keys under SpinLock.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

#include "gbx/Kernel/Abi/VirtualFileSystem/DeviceControl.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/VfsTypes.h"
#include "gbx/Foundation/CheckedMath.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/FixedHashMap.hpp"
#include "gbx/Foundation/Hash.hpp"
#include "gbx/Foundation/IntrusiveList.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Hardware/Abstract/BlockStorageDevice.hpp"

namespace gbx::kernel::virtual_file_system {

/// Writeback ordering tiers guaranteeing crash-consistent storage updates without torn metadata:
///   1. DataPayload        flushes first (file clusters / data pages)
///   2. AllocationMetadata flushes second (allocation chains / directory tables / WAL frames)
///   3. CommitRoot         flushes last after prior tiers succeed (superblock commit)
enum class BlockDirtyOrderClass : std::uint8_t {
  DataPayload = 0,
  AllocationMetadata = 1,
  CommitRoot = 2,
};

struct BlockCacheKey {
  GbxMediaGeneration media_generation{GBX_MEDIA_GENERATION_NONE};
  std::uint64_t block_index{0};

  [[nodiscard]] constexpr bool operator==(const BlockCacheKey& other) const noexcept = default;
};

struct BlockCacheKeyHasher {
  [[nodiscard]] static constexpr std::uint64_t hash(const BlockCacheKey& key) noexcept {
    const std::uint64_t mixed =
        (static_cast<std::uint64_t>(key.media_generation) << 48U) ^ key.block_index;
    return foundation::hash_u64(mixed);
  }
};

struct BlockBufferLruTag {};

// Deterministic zero-heap sector & cluster cache sitting between FAT32/exFAT/LittleFS and slow
// shared-SPI microSD storage (T-Deck Plus shares SPI across ST7789, SX1262 LoRa, and microSD).
//
// Features:
//   - Optional external PSRAM payload backing (keeps SRAM footprint tiny while caching 32..256 KB)
//   - Sequential stream detector + bounded multi-block read-ahead burst prefetch
//   - Ordered dirty writeback (DataPayload -> AllocationMetadata -> CommitRoot, ascending LBA)
//   - Hardware barrier flush (`flush_barrier`)
//   - Strict `GbxMediaGeneration` fencing: if a user hot-swaps the microSD card while dirty blocks
//     are resident, stale dirty blocks are quarantined and dropped — NEVER written to the new card!
template <std::size_t MaxCachedBlocks = 64, std::size_t MaxBlockBytes = 512>
class BlockBufferCache {
  static_assert(MaxCachedBlocks >= 4 && ((MaxCachedBlocks & (MaxCachedBlocks - 1)) == 0),
                "MaxCachedBlocks must be a power of two >= 4");
  static_assert(MaxBlockBytes >= 512 && ((MaxBlockBytes & (MaxBlockBytes - 1)) == 0),
                "MaxBlockBytes must be a power of two >= 512");

 public:
  static constexpr std::size_t kHashCapacity = MaxCachedBlocks * 2;
  static constexpr std::size_t kMaxReadAheadBlocks = 4;

  BlockBufferCache() noexcept { initialize_slots(); }
  BlockBufferCache(const BlockBufferCache&) = delete;
  BlockBufferCache& operator=(const BlockBufferCache&) = delete;

  // Optionally redirects block payload storage into an external PSRAM arena slice
  // (must be at least MaxCachedBlocks * MaxBlockBytes bytes).
  [[nodiscard]] foundation::Status bind_external_payload_arena(
      std::span<std::uint8_t> psram_arena) noexcept {
    foundation::ScopedLock guard(lock_);
    if (psram_arena.size() < MaxCachedBlocks * MaxBlockBytes) {
      return foundation::StatusCode::BufferTooSmall;
    }
    external_arena_ = psram_arena;
    return foundation::Status::ok();
  }

  // Attaches or re-binds a physical block device with a fresh monotonic `media_generation`.
  // Any stale dirty buffers from an older generation are fenced and dropped without touching I/O.
  [[nodiscard]] foundation::Status attach_device(
      hardware::abstract::IBlockStorageDevice* storage_device,
      GbxMediaGeneration new_generation) noexcept {
    foundation::ScopedLock guard(lock_);
    if (storage_device == nullptr || new_generation == GBX_MEDIA_GENERATION_NONE) {
      return foundation::StatusCode::InvalidArgument;
    }
    const auto geom = storage_device->geometry();
    if (geom.block_size_bytes == 0 || geom.block_size_bytes > MaxBlockBytes) {
      return foundation::StatusCode::InvalidAlignment;
    }
    fence_and_reset_locked(new_generation);
    device_ = storage_device;
    active_block_bytes_ = geom.block_size_bytes;
    total_device_blocks_ = geom.total_blocks;
    read_only_device_ = geom.read_only;
    return foundation::Status::ok();
  }

  // Invoked immediately upon surprise microSD ejection or before USB Mass Storage export.
  // Bumps generation fence and discards stale buffers so a newly inserted card cannot be corrupted.
  void notify_media_removed(GbxMediaGeneration next_generation) noexcept {
    foundation::ScopedLock guard(lock_);
    fence_and_reset_locked(next_generation);
    device_ = nullptr;
    total_device_blocks_ = 0;
  }

  void set_read_ahead_blocks(std::size_t blocks) noexcept {
    foundation::ScopedLock guard(lock_);
    configured_read_ahead_ = (blocks > kMaxReadAheadBlocks) ? kMaxReadAheadBlocks : blocks;
  }

  [[nodiscard]] GbxMediaGeneration active_media_generation() const noexcept {
    foundation::ScopedLock guard(lock_);
    return active_generation_;
  }

  [[nodiscard]] std::uint32_t block_size_bytes() const noexcept {
    foundation::ScopedLock guard(lock_);
    return active_block_bytes_;
  }

  // Reads a single logical block, triggering sequential multi-block read-ahead when consecutive
  // accesses are observed. Fails with StatusCode::MediaRemoved if `expected_generation` is stale.
  [[nodiscard]] foundation::Status read_block(GbxMediaGeneration expected_generation,
                                              std::uint64_t block_index,
                                              std::span<std::uint8_t> destination) noexcept {
    foundation::ScopedLock guard(lock_);
    const auto check = validate_access_locked(expected_generation, block_index, false);
    if (!check.is_ok()) {
      return check;
    }
    if (destination.size() < active_block_bytes_) {
      return foundation::StatusCode::BufferTooSmall;
    }

    const BlockCacheKey key{expected_generation, block_index};
    if (const std::uint32_t* existing_idx = index_.find(key); existing_idx != nullptr) {
      Slot& hit_slot = slots_[*existing_idx];
      touch_lru_locked(hit_slot);
      ++cache_hits_;
      std::memcpy(destination.data(), slot_payload_locked(*existing_idx).data(),
                  active_block_bytes_);
      update_sequential_tracker_locked(block_index);
      return foundation::Status::ok();
    }

    ++cache_misses_;
    const bool is_sequential =
        has_previous_read_ && (block_index == last_read_block_ + 1ULL);
    update_sequential_tracker_locked(block_index);

    std::size_t burst_count = 1;
    if (is_sequential && configured_read_ahead_ > 0 && block_index + 1ULL < total_device_blocks_) {
      const std::uint64_t remaining_on_media = total_device_blocks_ - block_index;
      const std::size_t desired = 1U + configured_read_ahead_;
      burst_count = (remaining_on_media < desired)
                        ? static_cast<std::size_t>(remaining_on_media)
                        : desired;
      if (burst_count > 1U + kMaxReadAheadBlocks) {
        burst_count = 1U + kMaxReadAheadBlocks;
      }
    }

    return populate_burst_and_copy_first_locked(expected_generation, block_index, burst_count,
                                                destination);
  }

  // Stages or updates a dirty block in cache under strict `expected_generation` fencing.
  [[nodiscard]] foundation::Status write_block(
      GbxMediaGeneration expected_generation, std::uint64_t block_index,
      std::span<const std::uint8_t> source,
      BlockDirtyOrderClass order_class = BlockDirtyOrderClass::DataPayload,
      bool write_through = false) noexcept {
    foundation::ScopedLock guard(lock_);
    const auto check = validate_access_locked(expected_generation, block_index, true);
    if (!check.is_ok()) {
      return check;
    }
    if (source.size() < active_block_bytes_) {
      return foundation::StatusCode::InvalidArgument;
    }

    const BlockCacheKey key{expected_generation, block_index};
    std::uint32_t target_idx = 0;
    if (const std::uint32_t* existing_idx = index_.find(key); existing_idx != nullptr) {
      target_idx = *existing_idx;
      ++cache_hits_;
    } else {
      ++cache_misses_;
      auto victim = acquire_slot_locked(expected_generation);
      if (!victim.has_value()) {
        return victim.error();
      }
      target_idx = victim.value();
      Slot& fresh = slots_[target_idx];
      fresh.valid = true;
      fresh.media_generation = expected_generation;
      fresh.block_index = block_index;
      (void)index_.insert_or_assign(key, target_idx);
    }

    Slot& slot = slots_[target_idx];
    std::memcpy(slot_payload_locked(target_idx).data(), source.data(), active_block_bytes_);
    if (!slot.dirty) {
      slot.dirty = true;
      slot.order_class = order_class;
      slot.dirty_sequence = ++dirty_sequence_counter_;
      ++dirty_count_;
    } else if (static_cast<std::uint8_t>(order_class) >
               static_cast<std::uint8_t>(slot.order_class)) {
      slot.order_class = order_class;
    }
    touch_lru_locked(slot);

    if (write_through) {
      return writeback_single_slot_locked(target_idx);
    }
    return foundation::Status::ok();
  }

  // Byte-granularity read spanning arbitrary sub-sector offsets and multiple blocks.
  [[nodiscard]] foundation::Status read_bytes(GbxMediaGeneration expected_generation,
                                              std::uint64_t byte_offset,
                                              std::span<std::uint8_t> destination) noexcept {
    if (destination.empty()) {
      return foundation::Status::ok();
    }
    const std::uint32_t blk_size = block_size_bytes();
    if (blk_size == 0) {
      return foundation::StatusCode::MediaRemoved;
    }

    std::array<std::uint8_t, MaxBlockBytes> scratch{};
    std::size_t copied = 0;
    std::uint64_t cursor = byte_offset;
    while (copied < destination.size()) {
      const std::uint64_t blk_idx = cursor / blk_size;
      const std::size_t offset_in_blk = static_cast<std::size_t>(cursor % blk_size);
      const std::size_t avail = blk_size - offset_in_blk;
      const std::size_t chunk =
          (destination.size() - copied < avail) ? (destination.size() - copied) : avail;

      const auto st = read_block(expected_generation, blk_idx,
                                 std::span<std::uint8_t>{scratch.data(), blk_size});
      if (!st.is_ok()) {
        return st;
      }
      std::memcpy(destination.data() + copied, scratch.data() + offset_in_blk, chunk);
      copied += chunk;
      cursor += chunk;
    }
    return foundation::Status::ok();
  }

  // Byte-granularity read-modify-write spanning sub-sector boundaries and full blocks.
  [[nodiscard]] foundation::Status write_bytes(
      GbxMediaGeneration expected_generation, std::uint64_t byte_offset,
      std::span<const std::uint8_t> source,
      BlockDirtyOrderClass order_class = BlockDirtyOrderClass::DataPayload) noexcept {
    if (source.empty()) {
      return foundation::Status::ok();
    }
    const std::uint32_t blk_size = block_size_bytes();
    if (blk_size == 0) {
      return foundation::StatusCode::MediaRemoved;
    }

    std::array<std::uint8_t, MaxBlockBytes> scratch{};
    std::size_t written = 0;
    std::uint64_t cursor = byte_offset;
    while (written < source.size()) {
      const std::uint64_t blk_idx = cursor / blk_size;
      const std::size_t offset_in_blk = static_cast<std::size_t>(cursor % blk_size);
      const std::size_t avail = blk_size - offset_in_blk;
      const std::size_t chunk =
          (source.size() - written < avail) ? (source.size() - written) : avail;

      if (offset_in_blk != 0 || chunk != blk_size) {
        const auto rd = read_block(expected_generation, blk_idx,
                                   std::span<std::uint8_t>{scratch.data(), blk_size});
        if (!rd.is_ok()) {
          return rd;
        }
      }
      std::memcpy(scratch.data() + offset_in_blk, source.data() + written, chunk);
      const auto wr = write_block(expected_generation, blk_idx,
                                  std::span<const std::uint8_t>{scratch.data(), blk_size},
                                  order_class, false);
      if (!wr.is_ok()) {
        return wr;
      }
      written += chunk;
      cursor += chunk;
    }
    return foundation::Status::ok();
  }

  // Writes back all dirty blocks in deterministic crash-safe order:
  //   tier 0 (DataPayload) -> tier 1 (AllocationMetadata) -> tier 2 (CommitRoot),
  //   ordered by ascending block_index within each tier to minimize SD flash controller wear.
  [[nodiscard]] foundation::Status flush_ordered_dirty(
      GbxMediaGeneration expected_generation) noexcept {
    foundation::ScopedLock guard(lock_);
    if (expected_generation == GBX_MEDIA_GENERATION_NONE ||
        expected_generation != active_generation_ || device_ == nullptr ||
        !device_->is_media_present()) {
      quarantine_stale_dirty_locked();
      return foundation::StatusCode::MediaRemoved;
    }
    if (dirty_count_ == 0) {
      return foundation::Status::ok();
    }

    static constexpr BlockDirtyOrderClass kTiers[3] = {
        BlockDirtyOrderClass::DataPayload,
        BlockDirtyOrderClass::AllocationMetadata,
        BlockDirtyOrderClass::CommitRoot,
    };

    for (BlockDirtyOrderClass tier : kTiers) {
      for (;;) {
        std::uint32_t chosen_idx = kInvalidSlot;
        std::uint64_t lowest_block = ~static_cast<std::uint64_t>(0);
        for (std::uint32_t i = 0; i < MaxCachedBlocks; ++i) {
          const Slot& s = slots_[i];
          if (s.valid && s.dirty && s.media_generation == expected_generation &&
              s.order_class == tier && s.block_index < lowest_block) {
            lowest_block = s.block_index;
            chosen_idx = i;
          }
        }
        if (chosen_idx == kInvalidSlot) {
          break;
        }
        const auto st = writeback_single_slot_locked(chosen_idx);
        if (!st.is_ok()) {
          return st;
        }
      }
    }
    return foundation::Status::ok();
  }

  // Ordered writeback followed by a hardware storage controller flush barrier.
  [[nodiscard]] foundation::Status flush_barrier(
      GbxMediaGeneration expected_generation) noexcept {
    const auto st = flush_ordered_dirty(expected_generation);
    if (!st.is_ok()) {
      return st;
    }
    foundation::ScopedLock guard(lock_);
    if (expected_generation != active_generation_ || device_ == nullptr ||
        !device_->is_media_present()) {
      return foundation::StatusCode::MediaRemoved;
    }
    return device_->flush();
  }

  // Discards cached blocks in [first_block, first_block + block_count) upon file truncation/TRIM.
  [[nodiscard]] foundation::Status discard_range(GbxMediaGeneration expected_generation,
                                                 std::uint64_t first_block,
                                                 std::uint64_t block_count) noexcept {
    foundation::ScopedLock guard(lock_);
    if (expected_generation != active_generation_) {
      return foundation::StatusCode::MediaRemoved;
    }
    const auto sum = foundation::checked_add(first_block, block_count);
    const std::uint64_t end_block =
        sum.has_value() ? sum.value() : ~static_cast<std::uint64_t>(0);
    for (std::uint32_t i = 0; i < MaxCachedBlocks; ++i) {
      Slot& s = slots_[i];
      if (s.valid && s.media_generation == expected_generation && s.block_index >= first_block &&
          s.block_index < end_block && s.pin_count == 0) {
        evict_clean_or_drop_locked(i);
      }
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] GbxBlockBufferCacheTelemetry telemetry() const noexcept {
    foundation::ScopedLock guard(lock_);
    GbxBlockBufferCacheTelemetry out{};
    out.struct_size = sizeof(GbxBlockBufferCacheTelemetry);
    out.active_media_generation = active_generation_;
    out.total_cache_slots = static_cast<std::uint32_t>(MaxCachedBlocks);
    out.resident_clean_slots = static_cast<std::uint32_t>(valid_count_ - dirty_count_);
    out.resident_dirty_slots = static_cast<std::uint32_t>(dirty_count_);
    out.cache_hits = cache_hits_;
    out.cache_misses = cache_misses_;
    out.read_ahead_prefetches = read_ahead_prefetches_;
    out.dirty_writebacks = dirty_writebacks_;
    out.fenced_stale_generation_drops = fenced_stale_drops_;
    return out;
  }

 private:
  static constexpr std::uint32_t kInvalidSlot = static_cast<std::uint32_t>(-1);

  struct Slot : public foundation::IntrusiveListNode<BlockBufferLruTag> {
    std::uint32_t slot_index{0};
    GbxMediaGeneration media_generation{GBX_MEDIA_GENERATION_NONE};
    std::uint64_t block_index{0};
    std::uint64_t dirty_sequence{0};
    std::uint16_t pin_count{0};
    BlockDirtyOrderClass order_class{BlockDirtyOrderClass::DataPayload};
    bool valid{false};
    bool dirty{false};
  };

  void initialize_slots() noexcept {
    for (std::uint32_t i = 0; i < MaxCachedBlocks; ++i) {
      slots_[i].slot_index = i;
      lru_.push_back(slots_[i]);
    }
  }

  [[nodiscard]] std::span<std::uint8_t> slot_payload_locked(std::uint32_t idx) noexcept {
    const std::size_t byte_offset = static_cast<std::size_t>(idx) * MaxBlockBytes;
    if (!external_arena_.empty()) {
      return external_arena_.subspan(byte_offset, MaxBlockBytes);
    }
    return std::span<std::uint8_t>{inline_payloads_.data() + byte_offset, MaxBlockBytes};
  }

  void touch_lru_locked(Slot& slot) noexcept {
    if (slot.is_linked()) {
      lru_.remove(slot);
    }
    lru_.push_back(slot);
  }

  void quarantine_stale_dirty_locked() noexcept {
    for (std::uint32_t i = 0; i < MaxCachedBlocks; ++i) {
      Slot& s = slots_[i];
      if (s.valid && s.dirty && s.media_generation != active_generation_) {
        s.dirty = false;
        if (dirty_count_ > 0) {
          --dirty_count_;
        }
        ++fenced_stale_drops_;
      }
    }
  }

  void fence_and_reset_locked(GbxMediaGeneration next_generation) noexcept {
    for (std::uint32_t i = 0; i < MaxCachedBlocks; ++i) {
      Slot& s = slots_[i];
      if (s.valid) {
        if (s.dirty) {
          ++fenced_stale_drops_;
        }
        s.valid = false;
        s.dirty = false;
        s.pin_count = 0;
        s.media_generation = GBX_MEDIA_GENERATION_NONE;
      }
    }
    index_.clear();
    valid_count_ = 0;
    dirty_count_ = 0;
    has_previous_read_ = false;
    active_generation_ = next_generation;
  }

  void evict_clean_or_drop_locked(std::uint32_t slot_idx) noexcept {
    Slot& s = slots_[slot_idx];
    if (!s.valid) {
      return;
    }
    (void)index_.erase(BlockCacheKey{s.media_generation, s.block_index});
    if (s.dirty && dirty_count_ > 0) {
      --dirty_count_;
    }
    if (valid_count_ > 0) {
      --valid_count_;
    }
    s.valid = false;
    s.dirty = false;
    s.media_generation = GBX_MEDIA_GENERATION_NONE;
    if (s.is_linked()) {
      lru_.remove(s);
    }
    lru_.push_front(s);
  }

  [[nodiscard]] foundation::Status validate_access_locked(
      GbxMediaGeneration expected_generation, std::uint64_t block_index,
      bool write_intent) noexcept {
    if (device_ == nullptr || expected_generation == GBX_MEDIA_GENERATION_NONE ||
        expected_generation != active_generation_ || !device_->is_media_present()) {
      quarantine_stale_dirty_locked();
      return foundation::StatusCode::MediaRemoved;
    }
    if (write_intent && read_only_device_) {
      return foundation::StatusCode::ReadOnlyFileSystem;
    }
    if (block_index >= total_device_blocks_) {
      return foundation::StatusCode::OutOfRange;
    }
    return foundation::Status::ok();
  }

  void update_sequential_tracker_locked(std::uint64_t block_index) noexcept {
    has_previous_read_ = true;
    last_read_block_ = block_index;
  }

  [[nodiscard]] foundation::Status writeback_single_slot_locked(std::uint32_t slot_idx) noexcept {
    Slot& s = slots_[slot_idx];
    if (!s.valid || !s.dirty) {
      return foundation::Status::ok();
    }
    // Critical media_generation fence: NEVER write a block belonging to a previous SD card!
    if (s.media_generation != active_generation_ || device_ == nullptr ||
        !device_->is_media_present()) {
      s.dirty = false;
      if (dirty_count_ > 0) {
        --dirty_count_;
      }
      ++fenced_stale_drops_;
      evict_clean_or_drop_locked(slot_idx);
      return foundation::StatusCode::MediaRemoved;
    }

    const auto payload = slot_payload_locked(slot_idx).subspan(0, active_block_bytes_);
    const auto st = device_->write_blocks(
        s.block_index, 1U, std::span<const std::uint8_t>{payload.data(), payload.size()});
    if (!st.is_ok()) {
      return st;
    }
    s.dirty = false;
    if (dirty_count_ > 0) {
      --dirty_count_;
    }
    ++dirty_writebacks_;
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Expected<std::uint32_t> acquire_slot_locked(
      GbxMediaGeneration current_gen) noexcept {
    // Pass 1: prefer unused or stale-generation clean slots from the LRU front.
    for (auto& candidate : lru_) {
      if (candidate.pin_count != 0) {
        continue;
      }
      if (!candidate.valid) {
        ++valid_count_;
        return candidate.slot_index;
      }
      if (candidate.media_generation != current_gen) {
        if (candidate.dirty) {
          ++fenced_stale_drops_;
          candidate.dirty = false;
          if (dirty_count_ > 0) {
            --dirty_count_;
          }
        }
        evict_clean_or_drop_locked(candidate.slot_index);
        ++valid_count_;
        return candidate.slot_index;
      }
      if (!candidate.dirty) {
        evict_clean_or_drop_locked(candidate.slot_index);
        ++valid_count_;
        return candidate.slot_index;
      }
    }

    // Pass 2: all unpinned slots are dirty for the current generation — flush the LRU dirty slot.
    for (auto& candidate : lru_) {
      if (candidate.pin_count == 0 && candidate.valid && candidate.dirty) {
        const std::uint32_t idx = candidate.slot_index;
        const auto st = writeback_single_slot_locked(idx);
        if (!st.is_ok()) {
          return st;
        }
        evict_clean_or_drop_locked(idx);
        ++valid_count_;
        return idx;
      }
    }
    return foundation::Status{foundation::StatusCode::Busy};
  }

  [[nodiscard]] foundation::Status populate_burst_and_copy_first_locked(
      GbxMediaGeneration expected_generation, std::uint64_t start_block,
      std::size_t requested_burst, std::span<std::uint8_t> first_destination) noexcept {
    // Trim burst at the first block already resident in cache so dirty resident blocks are never
    // overwritten by stale on-disk data.
    std::size_t actual_burst = 1;
    while (actual_burst < requested_burst) {
      const BlockCacheKey probe{expected_generation, start_block + actual_burst};
      if (index_.find(probe) != nullptr) {
        break;
      }
      ++actual_burst;
    }

    std::array<std::uint8_t, (1U + kMaxReadAheadBlocks) * MaxBlockBytes> burst_staging{};
    const std::size_t total_bytes = actual_burst * active_block_bytes_;
    const auto io_status = device_->read_blocks(
        start_block, actual_burst, std::span<std::uint8_t>{burst_staging.data(), total_bytes});
    if (!io_status.is_ok()) {
      return io_status;
    }

    std::memcpy(first_destination.data(), burst_staging.data(), active_block_bytes_);
    if (actual_burst > 1U) {
      read_ahead_prefetches_ += (actual_burst - 1U);
    }

    for (std::size_t offset_blk = 0; offset_blk < actual_burst; ++offset_blk) {
      const std::uint64_t blk_num = start_block + offset_blk;
      const BlockCacheKey key{expected_generation, blk_num};
      if (index_.find(key) != nullptr) {
        continue;
      }
      auto slot_res = acquire_slot_locked(expected_generation);
      if (!slot_res.has_value()) {
        // First block was already copied into `first_destination`; stop optional prefetch caching.
        break;
      }
      const std::uint32_t slot_idx = slot_res.value();
      Slot& s = slots_[slot_idx];
      s.valid = true;
      s.dirty = false;
      s.media_generation = expected_generation;
      s.block_index = blk_num;
      std::memcpy(slot_payload_locked(slot_idx).data(),
                  burst_staging.data() + (offset_blk * active_block_bytes_), active_block_bytes_);
      (void)index_.insert_or_assign(key, slot_idx);
      touch_lru_locked(s);
    }
    return foundation::Status::ok();
  }

  mutable foundation::SpinLock lock_{};
  hardware::abstract::IBlockStorageDevice* device_{nullptr};
  GbxMediaGeneration active_generation_{GBX_MEDIA_GENERATION_NONE};
  std::uint32_t active_block_bytes_{512};
  std::uint64_t total_device_blocks_{0};
  bool read_only_device_{false};

  std::size_t configured_read_ahead_{kMaxReadAheadBlocks};
  bool has_previous_read_{false};
  std::uint64_t last_read_block_{0};

  std::size_t valid_count_{0};
  std::size_t dirty_count_{0};
  std::uint64_t dirty_sequence_counter_{0};

  std::uint64_t cache_hits_{0};
  std::uint64_t cache_misses_{0};
  std::uint64_t read_ahead_prefetches_{0};
  std::uint64_t dirty_writebacks_{0};
  std::uint64_t fenced_stale_drops_{0};

  std::span<std::uint8_t> external_arena_{};
  std::array<std::uint8_t, MaxCachedBlocks * MaxBlockBytes> inline_payloads_{};
  std::array<Slot, MaxCachedBlocks> slots_{};
  foundation::IntrusiveList<Slot, BlockBufferLruTag> lru_{};
  foundation::FixedHashMap<BlockCacheKey, std::uint32_t, kHashCapacity, BlockCacheKeyHasher>
      index_{};
};

}  // namespace gbx::kernel::virtual_file_system

namespace gbx::kernel {
namespace filesystem = virtual_file_system;
}  // namespace gbx::kernel
