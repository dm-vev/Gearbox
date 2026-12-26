/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Virtual File System)
 * Module: GbxKernelVfs
 * File:   DirectoryEntryCache.hpp
 *
 * Fixed-size positive and negative directory-entry LRU cache accelerating
 * repeated path and dynamic-library lookups over slow storage buses. Keyed by
 * parent device/node/media generation and synchronized with a SpinLock.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

#include "gbx/Kernel/Abi/VirtualFileSystem/VfsTypes.h"
#include "gbx/Foundation/FixedHashMap.hpp"
#include "gbx/Foundation/Hash.hpp"
#include "gbx/Foundation/IntrusiveList.hpp"
#include "gbx/Foundation/ReferenceCounted.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Kernel/VirtualFileSystem/VirtualNode.hpp"

namespace gbx::kernel::virtual_file_system {

enum class DirectoryEntryState : std::uint8_t {
  Empty = 0,
  PositiveResolved = 1,
  NegativeMissing = 2,
};

struct DirectoryEntryLruTag {};

/// Descriptive DirectoryEntry record caching positive parent->child VirtualNode resolutions
/// and negative (NotFound) lookups to avoid redundant slow-bus probes.
struct DirectoryEntry : public foundation::IntrusiveListNode<DirectoryEntryLruTag> {
  std::uint32_t slot_index{0};
  DirectoryEntryState state{DirectoryEntryState::Empty};
  bool is_mountpoint_anchor{false};
  std::uint16_t pin_count{0};

  GbxFileSystemDeviceId parent_device_id{0};
  GbxVirtualNodeId parent_node_id{0};
  GbxMediaGeneration media_generation{GBX_MEDIA_GENERATION_NONE};
  foundation::MonotonicTime expires_at{};  // 0 = persistent until invalidated or LRU-evicted

  foundation::StaticString<GBX_VFS_MAX_NAME_BYTES - 1U> component_name{};
  foundation::ReferencePointer<VirtualNode> target_node{};
};

enum class DirectoryCacheHitKind : std::uint8_t {
  CacheMiss = 0,
  HitPositive = 1,
  HitNegativeNotFound = 2,
};

struct DirectoryCacheLookupResult {
  DirectoryCacheHitKind hit_kind{DirectoryCacheHitKind::CacheMiss};
  bool is_mountpoint_anchor{false};
  foundation::ReferencePointer<VirtualNode> node{};
};

struct DirectoryCacheTelemetry {
  std::uint32_t total_slots{0};
  std::uint32_t positive_entries{0};
  std::uint32_t negative_entries{0};
  std::uint64_t positive_hits{0};
  std::uint64_t negative_hits{0};
  std::uint64_t misses{0};
  std::uint64_t generation_invalidations{0};
};

// Zero-heap LRU positive & negative lookup cache with mountpoint-anchor tracking and O(1) instant
// invalidation whenever a removable storage device's `GbxMediaGeneration` changes.
template <std::size_t MaxEntries = 256>
class DirectoryEntryCache {
  static_assert(MaxEntries >= 16 && ((MaxEntries & (MaxEntries - 1)) == 0),
                "DirectoryEntryCache MaxEntries must be a power of two >= 16");

 public:
  static constexpr std::size_t kDeviceFenceSlots = 32;

  DirectoryEntryCache() noexcept {
    for (std::uint32_t i = 0; i < MaxEntries; ++i) {
      entries_[i].slot_index = i;
      lru_.push_back(entries_[i]);
    }
  }

  DirectoryEntryCache(const DirectoryEntryCache&) = delete;
  DirectoryEntryCache& operator=(const DirectoryEntryCache&) = delete;

  // Atomically updates the active `media_generation` fence for `device_id`.
  // Every cached positive or negative entry from an older generation becomes instantly invisible
  // in O(1) time without requiring an interrupt-disabling scan, and can also be eagerly purged.
  void set_device_media_generation(GbxFileSystemDeviceId device_id,
                                   GbxMediaGeneration active_generation,
                                   bool eager_purge = true) noexcept {
    foundation::ScopedLock guard(lock_);
    (void)device_generations_.insert_or_assign(device_id, active_generation);
    ++generation_invalidations_;
    if (eager_purge) {
      purge_stale_device_locked(device_id, active_generation);
    }
  }

  // Invalidates every entry belonging to `device_id` (used on unmount or surprise SD removal).
  void invalidate_device(GbxFileSystemDeviceId device_id) noexcept {
    foundation::ScopedLock guard(lock_);
    (void)device_generations_.erase(device_id);
    ++generation_invalidations_;
    for (std::uint32_t i = 0; i < MaxEntries; ++i) {
      const DirectoryEntry& e = entries_[i];
      if (e.state != DirectoryEntryState::Empty &&
          (e.parent_device_id == device_id ||
           (e.target_node && e.target_node->device_id() == device_id))) {
        clear_slot_locked(i);
      }
    }
  }

  [[nodiscard]] DirectoryCacheLookupResult lookup(
      GbxFileSystemDeviceId parent_device_id, GbxVirtualNodeId parent_node_id,
      std::string_view component_name, GbxMediaGeneration expected_generation,
      foundation::MonotonicTime now = foundation::MonotonicTime{0}) noexcept {
    DirectoryCacheLookupResult result{};
    if (component_name.empty() || component_name.size() >= GBX_VFS_MAX_NAME_BYTES) {
      return result;
    }

    foundation::ScopedLock guard(lock_);
    if (!is_generation_valid_locked(parent_device_id, expected_generation)) {
      ++misses_;
      return result;
    }

    const std::uint32_t slot_idx =
        find_matching_slot_locked(parent_device_id, parent_node_id, component_name);
    if (slot_idx == kInvalidSlot) {
      ++misses_;
      return result;
    }

    DirectoryEntry& entry = entries_[slot_idx];
    const bool expired =
        (entry.expires_at.nanoseconds() != 0ULL) && (now >= entry.expires_at);
    const bool generation_mismatch =
        (expected_generation != GBX_MEDIA_GENERATION_NONE &&
         entry.media_generation != expected_generation) ||
        !is_generation_valid_locked(parent_device_id, entry.media_generation);
    const bool target_dead =
        (entry.state == DirectoryEntryState::PositiveResolved) &&
        (!entry.target_node || entry.target_node->is_dead());

    if (expired || generation_mismatch || target_dead) {
      clear_slot_locked(slot_idx);
      ++misses_;
      return result;
    }

    touch_lru_locked(entry);
    if (entry.state == DirectoryEntryState::PositiveResolved) {
      ++positive_hits_;
      result.hit_kind = DirectoryCacheHitKind::HitPositive;
      result.is_mountpoint_anchor = entry.is_mountpoint_anchor;
      result.node = entry.target_node;
      return result;
    }

    ++negative_hits_;
    result.hit_kind = DirectoryCacheHitKind::HitNegativeNotFound;
    return result;
  }

  void insert_positive(GbxFileSystemDeviceId parent_device_id, GbxVirtualNodeId parent_node_id,
                       std::string_view component_name,
                       foundation::ReferencePointer<VirtualNode> resolved_node,
                       GbxMediaGeneration media_generation, bool is_mountpoint_anchor = false,
                       foundation::MonotonicTime expires_at = foundation::MonotonicTime{0}) noexcept {
    if (!resolved_node || resolved_node->is_dead() || component_name.empty() ||
        component_name.size() >= GBX_VFS_MAX_NAME_BYTES) {
      return;
    }

    foundation::ScopedLock guard(lock_);
    if (!is_generation_valid_locked(parent_device_id, media_generation)) {
      return;
    }

    std::uint32_t slot_idx =
        find_matching_slot_locked(parent_device_id, parent_node_id, component_name);
    if (slot_idx == kInvalidSlot) {
      slot_idx = acquire_evictable_slot_locked();
      if (slot_idx == kInvalidSlot) {
        return;
      }
    } else {
      decrement_state_counter_locked(entries_[slot_idx].state);
    }

    DirectoryEntry& entry = entries_[slot_idx];
    entry.state = DirectoryEntryState::PositiveResolved;
    entry.is_mountpoint_anchor = is_mountpoint_anchor;
    entry.parent_device_id = parent_device_id;
    entry.parent_node_id = parent_node_id;
    entry.media_generation = media_generation;
    entry.expires_at = expires_at;
    entry.component_name.assign(component_name);
    entry.target_node = std::move(resolved_node);
    ++positive_count_;

    insert_bucket_link_locked(slot_idx);
    touch_lru_locked(entry);
  }

  void insert_negative(GbxFileSystemDeviceId parent_device_id, GbxVirtualNodeId parent_node_id,
                       std::string_view component_name, GbxMediaGeneration media_generation,
                       foundation::MonotonicTime expires_at = foundation::MonotonicTime{0}) noexcept {
    if (component_name.empty() || component_name.size() >= GBX_VFS_MAX_NAME_BYTES) {
      return;
    }

    foundation::ScopedLock guard(lock_);
    if (!is_generation_valid_locked(parent_device_id, media_generation)) {
      return;
    }

    std::uint32_t slot_idx =
        find_matching_slot_locked(parent_device_id, parent_node_id, component_name);
    if (slot_idx == kInvalidSlot) {
      slot_idx = acquire_evictable_slot_locked();
      if (slot_idx == kInvalidSlot) {
        return;
      }
    } else {
      decrement_state_counter_locked(entries_[slot_idx].state);
    }

    DirectoryEntry& entry = entries_[slot_idx];
    entry.state = DirectoryEntryState::NegativeMissing;
    entry.is_mountpoint_anchor = false;
    entry.parent_device_id = parent_device_id;
    entry.parent_node_id = parent_node_id;
    entry.media_generation = media_generation;
    entry.expires_at = expires_at;
    entry.component_name.assign(component_name);
    entry.target_node.reset();
    ++negative_count_;

    insert_bucket_link_locked(slot_idx);
    touch_lru_locked(entry);
  }

  void invalidate_entry(GbxFileSystemDeviceId parent_device_id, GbxVirtualNodeId parent_node_id,
                        std::string_view component_name) noexcept {
    foundation::ScopedLock guard(lock_);
    const std::uint32_t slot_idx =
        find_matching_slot_locked(parent_device_id, parent_node_id, component_name);
    if (slot_idx != kInvalidSlot) {
      clear_slot_locked(slot_idx);
    }
  }

  void invalidate_children_of(GbxFileSystemDeviceId parent_device_id,
                              GbxVirtualNodeId parent_node_id) noexcept {
    foundation::ScopedLock guard(lock_);
    for (std::uint32_t i = 0; i < MaxEntries; ++i) {
      if (entries_[i].state != DirectoryEntryState::Empty &&
          entries_[i].parent_device_id == parent_device_id &&
          entries_[i].parent_node_id == parent_node_id) {
        clear_slot_locked(i);
      }
    }
  }

  // Marks or unmarks cached entries resolving to `(target_device_id, target_node_id)` as mountpoint
  // anchors so PathResolver knows a MountNamespace crossing may apply at that directory.
  void set_mountpoint_anchor(GbxFileSystemDeviceId target_device_id,
                             GbxVirtualNodeId target_node_id, bool anchored) noexcept {
    foundation::ScopedLock guard(lock_);
    for (std::uint32_t i = 0; i < MaxEntries; ++i) {
      DirectoryEntry& e = entries_[i];
      if (e.state == DirectoryEntryState::PositiveResolved && e.target_node &&
          e.target_node->device_id() == target_device_id &&
          e.target_node->node_id() == target_node_id) {
        e.is_mountpoint_anchor = anchored;
      }
    }
  }

  void clear() noexcept {
    foundation::ScopedLock guard(lock_);
    for (std::uint32_t i = 0; i < MaxEntries; ++i) {
      clear_slot_locked(i);
    }
  }

  [[nodiscard]] DirectoryCacheTelemetry telemetry() const noexcept {
    foundation::ScopedLock guard(lock_);
    DirectoryCacheTelemetry stats{};
    stats.total_slots = static_cast<std::uint32_t>(MaxEntries);
    stats.positive_entries = positive_count_;
    stats.negative_entries = negative_count_;
    stats.positive_hits = positive_hits_;
    stats.negative_hits = negative_hits_;
    stats.misses = misses_;
    stats.generation_invalidations = generation_invalidations_;
    return stats;
  }

 private:
  static constexpr std::uint32_t kInvalidSlot = static_cast<std::uint32_t>(-1);
  static constexpr std::size_t kBucketCount = MaxEntries * 2;
  static constexpr std::size_t kBucketMask = kBucketCount - 1U;

  [[nodiscard]] static constexpr std::size_t compute_bucket(
      GbxFileSystemDeviceId parent_dev, GbxVirtualNodeId parent_ino,
      std::string_view name) noexcept {
    const std::uint64_t h_name = foundation::hash_fnv1a_64(name);
    const std::uint64_t combined =
        foundation::hash_u64((static_cast<std::uint64_t>(parent_dev) << 32U) ^ parent_ino) ^
        h_name;
    return static_cast<std::size_t>(combined) & kBucketMask;
  }

  [[nodiscard]] bool is_generation_valid_locked(
      GbxFileSystemDeviceId device_id, GbxMediaGeneration entry_generation) const noexcept {
    if (entry_generation == GBX_MEDIA_GENERATION_NONE) {
      return true;
    }
    if (const GbxMediaGeneration* active = device_generations_.find(device_id);
        active != nullptr) {
      return *active == entry_generation;
    }
    return true;
  }

  void touch_lru_locked(DirectoryEntry& entry) noexcept {
    if (entry.is_linked()) {
      lru_.remove(entry);
    }
    lru_.push_back(entry);
  }

  void decrement_state_counter_locked(DirectoryEntryState prior_state) noexcept {
    if (prior_state == DirectoryEntryState::PositiveResolved && positive_count_ > 0) {
      --positive_count_;
    } else if (prior_state == DirectoryEntryState::NegativeMissing && negative_count_ > 0) {
      --negative_count_;
    }
  }

  void insert_bucket_link_locked(std::uint32_t slot_idx) noexcept {
    unlink_from_bucket_locked(slot_idx);
    const DirectoryEntry& e = entries_[slot_idx];
    const std::size_t bucket =
        compute_bucket(e.parent_device_id, e.parent_node_id, e.component_name.view());
    bucket_next_[slot_idx] = bucket_heads_[bucket];
    bucket_heads_[bucket] = slot_idx;
    in_bucket_[slot_idx] = true;
  }

  void unlink_from_bucket_locked(std::uint32_t slot_idx) noexcept {
    if (!in_bucket_[slot_idx]) {
      return;
    }
    const DirectoryEntry& e = entries_[slot_idx];
    const std::size_t bucket =
        compute_bucket(e.parent_device_id, e.parent_node_id, e.component_name.view());
    std::uint32_t cur = bucket_heads_[bucket];
    std::uint32_t prev = kInvalidSlot;
    while (cur != kInvalidSlot) {
      if (cur == slot_idx) {
        if (prev == kInvalidSlot) {
          bucket_heads_[bucket] = bucket_next_[cur];
        } else {
          bucket_next_[prev] = bucket_next_[cur];
        }
        break;
      }
      prev = cur;
      cur = bucket_next_[cur];
    }
    bucket_next_[slot_idx] = kInvalidSlot;
    in_bucket_[slot_idx] = false;
  }

  [[nodiscard]] std::uint32_t find_matching_slot_locked(
      GbxFileSystemDeviceId parent_dev, GbxVirtualNodeId parent_ino,
      std::string_view name) const noexcept {
    const std::size_t bucket = compute_bucket(parent_dev, parent_ino, name);
    std::uint32_t cur = bucket_heads_[bucket];
    while (cur != kInvalidSlot) {
      const DirectoryEntry& e = entries_[cur];
      if (e.state != DirectoryEntryState::Empty && e.parent_device_id == parent_dev &&
          e.parent_node_id == parent_ino && e.component_name.view() == name) {
        return cur;
      }
      cur = bucket_next_[cur];
    }
    return kInvalidSlot;
  }

  void clear_slot_locked(std::uint32_t slot_idx) noexcept {
    DirectoryEntry& e = entries_[slot_idx];
    if (e.state == DirectoryEntryState::Empty) {
      return;
    }
    unlink_from_bucket_locked(slot_idx);
    decrement_state_counter_locked(e.state);
    e.state = DirectoryEntryState::Empty;
    e.is_mountpoint_anchor = false;
    e.parent_device_id = 0;
    e.parent_node_id = 0;
    e.media_generation = GBX_MEDIA_GENERATION_NONE;
    e.expires_at = foundation::MonotonicTime{0};
    e.component_name.clear();
    e.target_node.reset();
    if (e.is_linked()) {
      lru_.remove(e);
    }
    lru_.push_front(e);
  }

  [[nodiscard]] std::uint32_t acquire_evictable_slot_locked() noexcept {
    for (auto& candidate : lru_) {
      if (candidate.pin_count == 0) {
        const std::uint32_t idx = candidate.slot_index;
        clear_slot_locked(idx);
        return idx;
      }
    }
    return kInvalidSlot;
  }

  void purge_stale_device_locked(GbxFileSystemDeviceId device_id,
                                 GbxMediaGeneration active_gen) noexcept {
    for (std::uint32_t i = 0; i < MaxEntries; ++i) {
      const DirectoryEntry& e = entries_[i];
      if (e.state == DirectoryEntryState::Empty) {
        continue;
      }
      const bool touches_device =
          (e.parent_device_id == device_id) ||
          (e.target_node && e.target_node->device_id() == device_id);
      if (touches_device && e.media_generation != active_gen) {
        clear_slot_locked(i);
      }
    }
  }

  struct BucketHeadArray {
    std::array<std::uint32_t, kBucketCount> data;
    constexpr BucketHeadArray() noexcept : data{} { data.fill(kInvalidSlot); }
    [[nodiscard]] constexpr std::uint32_t& operator[](std::size_t idx) noexcept {
      return data[idx];
    }
    [[nodiscard]] constexpr std::uint32_t operator[](std::size_t idx) const noexcept {
      return data[idx];
    }
  };

  struct NextLinkArray {
    std::array<std::uint32_t, MaxEntries> data;
    constexpr NextLinkArray() noexcept : data{} { data.fill(kInvalidSlot); }
    [[nodiscard]] constexpr std::uint32_t& operator[](std::size_t idx) noexcept {
      return data[idx];
    }
    [[nodiscard]] constexpr std::uint32_t operator[](std::size_t idx) const noexcept {
      return data[idx];
    }
  };

  mutable foundation::SpinLock lock_{};
  std::array<DirectoryEntry, MaxEntries> entries_{};
  BucketHeadArray bucket_heads_{};
  NextLinkArray bucket_next_{};
  std::array<bool, MaxEntries> in_bucket_{};
  foundation::IntrusiveList<DirectoryEntry, DirectoryEntryLruTag> lru_{};
  foundation::FixedHashMap<GbxFileSystemDeviceId, GbxMediaGeneration, kDeviceFenceSlots>
      device_generations_{};

  std::uint32_t positive_count_{0};
  std::uint32_t negative_count_{0};
  std::uint64_t positive_hits_{0};
  std::uint64_t negative_hits_{0};
  std::uint64_t misses_{0};
  std::uint64_t generation_invalidations_{0};
};

}  // namespace gbx::kernel::virtual_file_system

namespace gbx::kernel {
namespace filesystem = virtual_file_system;
}  // namespace gbx::kernel
