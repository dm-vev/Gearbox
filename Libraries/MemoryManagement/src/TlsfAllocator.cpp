#include "gbx/MemoryManagement/TlsfAllocator.hpp"

#include <bit>
#include <cstring>
#include <limits>

namespace gbx::memory {

namespace {

inline constexpr std::size_t kBlockFreeBit = std::size_t{1} << 0U;
inline constexpr std::size_t kPrevPhysicalFreeBit = std::size_t{1} << 1U;
inline constexpr std::size_t kFlagBitsMask = kBlockFreeBit | kPrevPhysicalFreeBit;
inline constexpr std::size_t kSizeMask = ~kFlagBitsMask;

inline constexpr std::size_t kLinearTierLimitBytes = 128U;  // fl = 0 covers [0 .. 128) in 8B steps
inline constexpr std::size_t kFirstLevelIndexShift = 6U;    // 128 = 2^7 -> fl = 7 - 6 = 1

[[nodiscard]] constexpr std::uintptr_t align_up_addr(std::uintptr_t value,
                                                     std::size_t alignment) noexcept {
  const std::size_t mask = alignment - 1U;
  return (value + mask) & ~static_cast<std::uintptr_t>(mask);
}

[[nodiscard]] constexpr std::size_t align_up_size(std::size_t value,
                                                  std::size_t alignment) noexcept {
  const std::size_t mask = alignment - 1U;
  if (value > (std::numeric_limits<std::size_t>::max() - mask)) {
    return 0U;
  }
  return (value + mask) & ~mask;
}

[[nodiscard]] constexpr std::size_t align_down_size(std::size_t value,
                                                    std::size_t alignment) noexcept {
  return value & ~(alignment - 1U);
}

[[nodiscard]] constexpr bool is_power_of_two(std::size_t value) noexcept {
  return value != 0U && (value & (value - 1U)) == 0U;
}

void mapping_insert(std::size_t block_size, std::size_t& out_fl, std::size_t& out_sl) noexcept {
  if (block_size < kLinearTierLimitBytes) {
    out_fl = 0U;
    out_sl = block_size / TlsfAllocator::kMinimumAlignment;
    if (out_sl >= TlsfAllocator::kSecondLevelIndexCount) {
      out_sl = TlsfAllocator::kSecondLevelIndexCount - 1U;
    }
    return;
  }

  const std::size_t msb = static_cast<std::size_t>(std::bit_width(block_size) - 1U);
  const std::size_t fl = msb - kFirstLevelIndexShift;
  if (fl >= TlsfAllocator::kFirstLevelIndexCount) {
    out_fl = TlsfAllocator::kFirstLevelIndexCount - 1U;
    out_sl = TlsfAllocator::kSecondLevelIndexCount - 1U;
    return;
  }
  out_fl = fl;
  out_sl = (block_size >> (msb - TlsfAllocator::kSecondLevelIndexLog2)) ^
           TlsfAllocator::kSecondLevelIndexCount;
}

void mapping_search(std::size_t requested_size, std::size_t& out_fl,
                    std::size_t& out_sl) noexcept {
  std::size_t rounded = requested_size;
  if (rounded >= kLinearTierLimitBytes) {
    const std::size_t msb = static_cast<std::size_t>(std::bit_width(rounded) - 1U);
    const std::size_t step_mask = (std::size_t{1} << (msb - TlsfAllocator::kSecondLevelIndexLog2)) - 1U;
    if (rounded <= (std::numeric_limits<std::size_t>::max() - step_mask)) {
      rounded += step_mask;
    }
  }
  mapping_insert(rounded, out_fl, out_sl);
}

}  // namespace

foundation::Status TlsfAllocator::initialize(std::uint8_t* initial_pool, std::size_t pool_bytes,
                                             std::size_t hard_quota_bytes) noexcept {
  if (initial_pool == nullptr) {
    return foundation::StatusCode::InvalidArgument;
  }

  static constexpr std::size_t kHeaderOverhead = offsetof(BlockHeader, next_free);
  static constexpr std::size_t kMinPayloadBytes = sizeof(BlockHeader) - kHeaderOverhead;
  static_assert((kHeaderOverhead % kMinimumAlignment) == 0U);
  static_assert((kMinPayloadBytes % kMinimumAlignment) == 0U);

  const std::uintptr_t raw_addr = reinterpret_cast<std::uintptr_t>(initial_pool);
  const std::uintptr_t aligned_addr = align_up_addr(raw_addr, kMinimumAlignment);
  const std::size_t lead_pad = static_cast<std::size_t>(aligned_addr - raw_addr);
  if (pool_bytes <= lead_pad) {
    return foundation::StatusCode::BufferTooSmall;
  }

  const std::size_t aligned_bytes = align_down_size(pool_bytes - lead_pad, kMinimumAlignment);
  const std::size_t min_required = (2U * kHeaderOverhead) + kMinPayloadBytes;
  if (aligned_bytes < min_required) {
    return foundation::StatusCode::BufferTooSmall;
  }

  foundation::ScopedLock guard(lock_);
  first_level_bitmap_ = 0U;
  second_level_bitmaps_.fill(0U);
  for (auto& sl_row : blocks_) {
    sl_row.fill(nullptr);
  }

  const std::size_t initial_payload_bytes = aligned_bytes - (2U * kHeaderOverhead);
  auto* first_block = reinterpret_cast<BlockHeader*>(aligned_addr);
  first_block->prev_physical = nullptr;
  first_block->size_and_flags = (initial_payload_bytes & kSizeMask) | kBlockFreeBit;
  first_block->next_free = nullptr;
  first_block->prev_free = nullptr;

  auto* sentinel = reinterpret_cast<BlockHeader*>(
      reinterpret_cast<std::uint8_t*>(first_block) + kHeaderOverhead + initial_payload_bytes);
  sentinel->prev_physical = first_block;
  sentinel->size_and_flags = kPrevPhysicalFreeBit;  // size == 0, allocated sentinel, prev is free

  std::size_t fl = 0U;
  std::size_t sl = 0U;
  mapping_insert(initial_payload_bytes, fl, sl);
  blocks_[fl][sl] = first_block;
  first_level_bitmap_ |= (std::uint32_t{1} << fl);
  second_level_bitmaps_[fl] |= (std::uint32_t{1} << sl);

  const std::size_t effective_quota =
      (hard_quota_bytes != 0U) ? hard_quota_bytes : initial_payload_bytes;
  stats_ = GbxHeapStats{
      sizeof(GbxHeapStats),
      static_cast<std::uint32_t>(
          (effective_quota > 0xFFFFFFFFU) ? 0xFFFFFFFFU : effective_quota),
      0U,
      0U,
      static_cast<std::uint32_t>(
          (initial_payload_bytes > 0xFFFFFFFFU) ? 0xFFFFFFFFU : initial_payload_bytes),
      static_cast<std::uint32_t>(
          (initial_payload_bytes > 0xFFFFFFFFU) ? 0xFFFFFFFFU : initial_payload_bytes),
      0U,
      0U,
  };
  return foundation::Status::ok();
}

foundation::Status TlsfAllocator::add_memory_pool(std::uint8_t* pool,
                                                  std::size_t pool_bytes) noexcept {
  if (pool == nullptr) {
    return foundation::StatusCode::InvalidArgument;
  }

  static constexpr std::size_t kHeaderOverhead = offsetof(BlockHeader, next_free);
  static constexpr std::size_t kMinPayloadBytes = sizeof(BlockHeader) - kHeaderOverhead;

  const std::uintptr_t raw_addr = reinterpret_cast<std::uintptr_t>(pool);
  const std::uintptr_t aligned_addr = align_up_addr(raw_addr, kMinimumAlignment);
  const std::size_t lead_pad = static_cast<std::size_t>(aligned_addr - raw_addr);
  if (pool_bytes <= lead_pad) {
    return foundation::StatusCode::BufferTooSmall;
  }

  const std::size_t aligned_bytes = align_down_size(pool_bytes - lead_pad, kMinimumAlignment);
  const std::size_t min_required = (2U * kHeaderOverhead) + kMinPayloadBytes;
  if (aligned_bytes < min_required) {
    return foundation::StatusCode::BufferTooSmall;
  }

  foundation::ScopedLock guard(lock_);
  const std::size_t payload_bytes = aligned_bytes - (2U * kHeaderOverhead);
  auto* block = reinterpret_cast<BlockHeader*>(aligned_addr);
  block->prev_physical = nullptr;
  block->size_and_flags = (payload_bytes & kSizeMask) | kBlockFreeBit;
  block->next_free = nullptr;
  block->prev_free = nullptr;

  auto* sentinel = reinterpret_cast<BlockHeader*>(
      reinterpret_cast<std::uint8_t*>(block) + kHeaderOverhead + payload_bytes);
  sentinel->prev_physical = block;
  sentinel->size_and_flags = kPrevPhysicalFreeBit;

  std::size_t fl = 0U;
  std::size_t sl = 0U;
  mapping_insert(payload_bytes, fl, sl);
  BlockHeader* old_head = blocks_[fl][sl];
  block->next_free = old_head;
  block->prev_free = nullptr;
  if (old_head != nullptr) {
    old_head->prev_free = block;
  }
  blocks_[fl][sl] = block;
  first_level_bitmap_ |= (std::uint32_t{1} << fl);
  second_level_bitmaps_[fl] |= (std::uint32_t{1} << sl);

  stats_.free_bytes += static_cast<std::uint32_t>(payload_bytes);
  if (payload_bytes > stats_.largest_free_block_bytes) {
    stats_.largest_free_block_bytes = static_cast<std::uint32_t>(payload_bytes);
  }
  return foundation::Status::ok();
}

void* TlsfAllocator::allocate(std::size_t bytes, std::size_t alignment) noexcept {
  static constexpr std::size_t kHeaderOverhead = offsetof(BlockHeader, next_free);
  static constexpr std::size_t kMinPayloadBytes = sizeof(BlockHeader) - kHeaderOverhead;
  static constexpr std::size_t kMinSplitBlockTotalBytes = kHeaderOverhead + kMinPayloadBytes;

  if (bytes == 0U || !is_power_of_two(alignment)) {
    return nullptr;
  }

  const std::size_t effective_align =
      (alignment < kMinimumAlignment) ? kMinimumAlignment : alignment;
  std::size_t adjusted = align_up_size(bytes, kMinimumAlignment);
  if (adjusted == 0U) {
    return nullptr;
  }
  if (adjusted < kMinPayloadBytes) {
    adjusted = kMinPayloadBytes;
  }

  std::size_t search_bytes = adjusted;
  if (effective_align > kMinimumAlignment) {
    const std::size_t extra = effective_align + kMinSplitBlockTotalBytes;
    if (adjusted > (std::numeric_limits<std::size_t>::max() - extra)) {
      return nullptr;
    }
    search_bytes = adjusted + extra;
  }

  foundation::ScopedLock guard(lock_);
  if (stats_.quota_bytes != 0U &&
      (adjusted > stats_.quota_bytes || stats_.used_bytes > (stats_.quota_bytes - adjusted))) {
    ++stats_.allocation_failures;
    return nullptr;
  }

  auto insert_free = [this](BlockHeader* blk) noexcept {
    const std::size_t bsize = blk->size_and_flags & kSizeMask;
    std::size_t fl = 0U;
    std::size_t sl = 0U;
    mapping_insert(bsize, fl, sl);
    BlockHeader* head = blocks_[fl][sl];
    blk->prev_free = nullptr;
    blk->next_free = head;
    if (head != nullptr) {
      head->prev_free = blk;
    }
    blocks_[fl][sl] = blk;
    first_level_bitmap_ |= (std::uint32_t{1} << fl);
    second_level_bitmaps_[fl] |= (std::uint32_t{1} << sl);
  };

  auto remove_free = [this](BlockHeader* blk, std::size_t fl, std::size_t sl) noexcept {
    BlockHeader* prev = blk->prev_free;
    BlockHeader* next = blk->next_free;
    if (next != nullptr) {
      next->prev_free = prev;
    }
    if (prev != nullptr) {
      prev->next_free = next;
    } else {
      blocks_[fl][sl] = next;
      if (next == nullptr) {
        second_level_bitmaps_[fl] &= ~(std::uint32_t{1} << sl);
        if (second_level_bitmaps_[fl] == 0U) {
          first_level_bitmap_ &= ~(std::uint32_t{1} << fl);
        }
      }
    }
    blk->prev_free = nullptr;
    blk->next_free = nullptr;
  };

  std::size_t fl = 0U;
  std::size_t sl = 0U;
  mapping_search(search_bytes, fl, sl);
  if (fl >= kFirstLevelIndexCount) {
    ++stats_.allocation_failures;
    return nullptr;
  }

  std::uint32_t sl_map = second_level_bitmaps_[fl] & (~std::uint32_t{0} << sl);
  if (sl_map == 0U) {
    const std::uint32_t fl_map =
        ((fl + 1U) < kFirstLevelIndexCount)
            ? (first_level_bitmap_ & (~std::uint32_t{0} << (fl + 1U)))
            : 0U;
    if (fl_map == 0U) {
      ++stats_.allocation_failures;
      return nullptr;
    }
    fl = static_cast<std::size_t>(std::countr_zero(fl_map));
    sl_map = second_level_bitmaps_[fl];
  }
  sl = static_cast<std::size_t>(std::countr_zero(sl_map));

  BlockHeader* candidate = blocks_[fl][sl];
  if (candidate == nullptr) {
    ++stats_.allocation_failures;
    return nullptr;
  }

  const std::size_t cand_size = candidate->size_and_flags & kSizeMask;

  // Pre-compute final payload size and check hard quota BEFORE splitting candidate so quota
  // rejection never leaves uncoalesced adjacent free blocks.
  std::size_t projected_size = cand_size;
  if (effective_align > kMinimumAlignment) {
    const std::uintptr_t raw_payload =
        reinterpret_cast<std::uintptr_t>(candidate) + kHeaderOverhead;
    if ((raw_payload & (effective_align - 1U)) != 0U) {
      const std::uintptr_t aligned_payload =
          align_up_addr(raw_payload + kMinSplitBlockTotalBytes, effective_align);
      projected_size = cand_size - static_cast<std::size_t>(aligned_payload - raw_payload);
    }
  }
  const std::size_t final_payload =
      (projected_size >= (adjusted + kMinSplitBlockTotalBytes)) ? adjusted : projected_size;
  if (stats_.quota_bytes != 0U &&
      (final_payload > stats_.quota_bytes ||
       stats_.used_bytes > (stats_.quota_bytes - final_payload))) {
    ++stats_.allocation_failures;
    return nullptr;
  }

  remove_free(candidate, fl, sl);
  const bool cand_prev_free = (candidate->size_and_flags & kPrevPhysicalFreeBit) != 0U;
  auto* cand_next_phys = reinterpret_cast<BlockHeader*>(
      reinterpret_cast<std::uint8_t*>(candidate) + kHeaderOverhead + cand_size);

  // Handle over-alignment by splitting a valid leading free block ahead of the aligned payload.
  BlockHeader* target = candidate;
  std::size_t target_size = cand_size;
  if (effective_align > kMinimumAlignment) {
    const std::uintptr_t raw_payload =
        reinterpret_cast<std::uintptr_t>(candidate) + kHeaderOverhead;
    if ((raw_payload & (effective_align - 1U)) != 0U) {
      std::uintptr_t aligned_payload =
          align_up_addr(raw_payload + kMinSplitBlockTotalBytes, effective_align);
      const std::size_t gap_bytes = static_cast<std::size_t>(aligned_payload - raw_payload);
      const std::size_t leading_payload = gap_bytes - kHeaderOverhead;
      const std::size_t trailing_payload = cand_size - gap_bytes;

      auto* aligned_blk = reinterpret_cast<BlockHeader*>(aligned_payload - kHeaderOverhead);
      candidate->size_and_flags =
          (leading_payload & kSizeMask) | kBlockFreeBit |
          (cand_prev_free ? kPrevPhysicalFreeBit : 0U);
      aligned_blk->prev_physical = candidate;
      aligned_blk->size_and_flags = (trailing_payload & kSizeMask) | kPrevPhysicalFreeBit;
      cand_next_phys->prev_physical = aligned_blk;

      insert_free(candidate);
      if (stats_.free_bytes >= kHeaderOverhead) {
        stats_.free_bytes -= static_cast<std::uint32_t>(kHeaderOverhead);
      }

      target = aligned_blk;
      target_size = trailing_payload;
    }
  }

  // Split trailing remainder if large enough for an independent free block.
  const bool target_prev_free = (target->size_and_flags & kPrevPhysicalFreeBit) != 0U;
  if (target_size >= (adjusted + kMinSplitBlockTotalBytes)) {
    const std::size_t rem_payload = target_size - adjusted - kHeaderOverhead;
    auto* rem_blk = reinterpret_cast<BlockHeader*>(
        reinterpret_cast<std::uint8_t*>(target) + kHeaderOverhead + adjusted);
    rem_blk->prev_physical = target;
    rem_blk->size_and_flags = (rem_payload & kSizeMask) | kBlockFreeBit;
    cand_next_phys->prev_physical = rem_blk;
    cand_next_phys->size_and_flags |= kPrevPhysicalFreeBit;

    target_size = adjusted;
    insert_free(rem_blk);
    if (stats_.free_bytes >= kHeaderOverhead) {
      stats_.free_bytes -= static_cast<std::uint32_t>(kHeaderOverhead);
    }
  } else {
    cand_next_phys->size_and_flags &= ~kPrevPhysicalFreeBit;
  }

  // Enforce hard quota against final allocated block payload size.
  if (stats_.quota_bytes != 0U &&
      (target_size > stats_.quota_bytes ||
       stats_.used_bytes > (stats_.quota_bytes - target_size))) {
    // Return block back to free pool cleanly.
    target->size_and_flags =
        (target_size & kSizeMask) | kBlockFreeBit |
        (target_prev_free ? kPrevPhysicalFreeBit : 0U);
    auto* next_p = reinterpret_cast<BlockHeader*>(
        reinterpret_cast<std::uint8_t*>(target) + kHeaderOverhead + target_size);
    next_p->size_and_flags |= kPrevPhysicalFreeBit;
    insert_free(target);
    ++stats_.allocation_failures;
    return nullptr;
  }

  target->size_and_flags =
      (target_size & kSizeMask) | (target_prev_free ? kPrevPhysicalFreeBit : 0U);

  stats_.used_bytes += static_cast<std::uint32_t>(target_size);
  if (stats_.used_bytes > stats_.peak_used_bytes) {
    stats_.peak_used_bytes = stats_.used_bytes;
  }
  if (stats_.free_bytes >= target_size) {
    stats_.free_bytes -= static_cast<std::uint32_t>(target_size);
  } else {
    stats_.free_bytes = 0U;
  }
  ++stats_.allocation_count;

  return reinterpret_cast<std::uint8_t*>(target) + kHeaderOverhead;
}

void* TlsfAllocator::reallocate(void* ptr, std::size_t new_bytes) noexcept {
  if (ptr == nullptr) {
    return allocate(new_bytes);
  }
  if (new_bytes == 0U) {
    (void)deallocate(ptr);
    return nullptr;
  }

  static constexpr std::size_t kHeaderOverhead = offsetof(BlockHeader, next_free);
  auto* old_blk = reinterpret_cast<BlockHeader*>(
      static_cast<std::uint8_t*>(ptr) - kHeaderOverhead);
  const std::size_t old_size = old_blk->size_and_flags & kSizeMask;
  if (new_bytes <= old_size) {
    return ptr;
  }

  void* fresh = allocate(new_bytes);
  if (fresh == nullptr) {
    return nullptr;
  }
  std::memcpy(fresh, ptr, old_size);
  (void)deallocate(ptr);
  return fresh;
}

foundation::Status TlsfAllocator::deallocate(void* ptr) noexcept {
  if (ptr == nullptr) {
    return foundation::StatusCode::InvalidArgument;
  }

  static constexpr std::size_t kHeaderOverhead = offsetof(BlockHeader, next_free);

  foundation::ScopedLock guard(lock_);
  auto* block = reinterpret_cast<BlockHeader*>(
      static_cast<std::uint8_t*>(ptr) - kHeaderOverhead);

  if ((block->size_and_flags & kBlockFreeBit) != 0U) {
    return foundation::StatusCode::DoubleFree;
  }

  auto remove_free = [this](BlockHeader* blk) noexcept {
    const std::size_t bsize = blk->size_and_flags & kSizeMask;
    std::size_t fl = 0U;
    std::size_t sl = 0U;
    mapping_insert(bsize, fl, sl);
    BlockHeader* prev = blk->prev_free;
    BlockHeader* next = blk->next_free;
    if (next != nullptr) {
      next->prev_free = prev;
    }
    if (prev != nullptr) {
      prev->next_free = next;
    } else {
      blocks_[fl][sl] = next;
      if (next == nullptr) {
        second_level_bitmaps_[fl] &= ~(std::uint32_t{1} << sl);
        if (second_level_bitmaps_[fl] == 0U) {
          first_level_bitmap_ &= ~(std::uint32_t{1} << fl);
        }
      }
    }
    blk->prev_free = nullptr;
    blk->next_free = nullptr;
  };

  auto insert_free = [this](BlockHeader* blk) noexcept {
    const std::size_t bsize = blk->size_and_flags & kSizeMask;
    std::size_t fl = 0U;
    std::size_t sl = 0U;
    mapping_insert(bsize, fl, sl);
    BlockHeader* head = blocks_[fl][sl];
    blk->prev_free = nullptr;
    blk->next_free = head;
    if (head != nullptr) {
      head->prev_free = blk;
    }
    blocks_[fl][sl] = blk;
    first_level_bitmap_ |= (std::uint32_t{1} << fl);
    second_level_bitmaps_[fl] |= (std::uint32_t{1} << sl);
  };

  std::size_t block_size = block->size_and_flags & kSizeMask;
  if (stats_.used_bytes >= block_size) {
    stats_.used_bytes -= static_cast<std::uint32_t>(block_size);
  } else {
    stats_.used_bytes = 0U;
  }
  stats_.free_bytes += static_cast<std::uint32_t>(block_size);
  if (stats_.allocation_count > 0U) {
    --stats_.allocation_count;
  }

  // Mark this block's own header free BEFORE coalescing backward so an immediate double-free
  // on the absorbed pointer still observes `kBlockFreeBit`.
  const bool prev_phys_free = (block->size_and_flags & kPrevPhysicalFreeBit) != 0U;
  block->size_and_flags |= kBlockFreeBit;

  // Coalesce with preceding physical block if free.
  if (prev_phys_free && block->prev_physical != nullptr) {
    BlockHeader* prev = block->prev_physical;
    remove_free(prev);
    const std::size_t prev_size = prev->size_and_flags & kSizeMask;
    const bool prev_prev_free = (prev->size_and_flags & kPrevPhysicalFreeBit) != 0U;
    block_size = prev_size + kHeaderOverhead + block_size;
    block = prev;
    block->size_and_flags =
        (block_size & kSizeMask) | kBlockFreeBit |
        (prev_prev_free ? kPrevPhysicalFreeBit : 0U);
    stats_.free_bytes += static_cast<std::uint32_t>(kHeaderOverhead);
  }

  // Coalesce with following physical block if free (sentinel has size 0 & free bit cleared).
  auto* next_phys = reinterpret_cast<BlockHeader*>(
      reinterpret_cast<std::uint8_t*>(block) + kHeaderOverhead + block_size);
  if ((next_phys->size_and_flags & kBlockFreeBit) != 0U) {
    remove_free(next_phys);
    const std::size_t next_size = next_phys->size_and_flags & kSizeMask;
    const bool keep_prev_free = (block->size_and_flags & kPrevPhysicalFreeBit) != 0U;
    block_size += kHeaderOverhead + next_size;
    block->size_and_flags =
        (block_size & kSizeMask) | kBlockFreeBit |
        (keep_prev_free ? kPrevPhysicalFreeBit : 0U);
    stats_.free_bytes += static_cast<std::uint32_t>(kHeaderOverhead);
    next_phys = reinterpret_cast<BlockHeader*>(
        reinterpret_cast<std::uint8_t*>(block) + kHeaderOverhead + block_size);
  }

  next_phys->prev_physical = block;
  next_phys->size_and_flags |= kPrevPhysicalFreeBit;
  insert_free(block);
  return foundation::Status::ok();
}

void TlsfAllocator::revoke_all() noexcept {
  foundation::ScopedLock guard(lock_);
  first_level_bitmap_ = 0U;
  second_level_bitmaps_.fill(0U);
  for (auto& sl_row : blocks_) {
    sl_row.fill(nullptr);
  }
  stats_ = GbxHeapStats{sizeof(GbxHeapStats), stats_.quota_bytes, 0U, 0U, 0U, 0U, 0U, 0U};
}

GbxHeapStats TlsfAllocator::stats() const noexcept {
  foundation::ScopedLock guard(lock_);
  GbxHeapStats copy = stats_;
  std::size_t largest = 0U;
  if (first_level_bitmap_ != 0U) {
    const std::size_t max_fl =
        static_cast<std::size_t>(std::bit_width(first_level_bitmap_) - 1U);
    if (max_fl < kFirstLevelIndexCount && second_level_bitmaps_[max_fl] != 0U) {
      const std::size_t max_sl =
          static_cast<std::size_t>(std::bit_width(second_level_bitmaps_[max_fl]) - 1U);
      for (const BlockHeader* cur = blocks_[max_fl][max_sl]; cur != nullptr;
           cur = cur->next_free) {
        const std::size_t sz = cur->size_and_flags & kSizeMask;
        if (sz > largest) {
          largest = sz;
        }
      }
    }
  }
  copy.largest_free_block_bytes =
      static_cast<std::uint32_t>((largest > 0xFFFFFFFFU) ? 0xFFFFFFFFU : largest);
  return copy;
}

foundation::Status TlsfAllocator::verify_integrity() const noexcept {
  static constexpr std::size_t kHeaderOverhead = offsetof(BlockHeader, next_free);

  foundation::ScopedLock guard(lock_);
  for (std::size_t fl = 0U; fl < kFirstLevelIndexCount; ++fl) {
    const bool fl_bit = (first_level_bitmap_ & (std::uint32_t{1} << fl)) != 0U;
    const bool sl_non_empty = (second_level_bitmaps_[fl] != 0U);
    if (fl_bit != sl_non_empty) {
      return foundation::StatusCode::IntegrityCheckFailed;
    }

    for (std::size_t sl = 0U; sl < kSecondLevelIndexCount; ++sl) {
      const bool sl_bit = (second_level_bitmaps_[fl] & (std::uint32_t{1} << sl)) != 0U;
      const BlockHeader* head = blocks_[fl][sl];
      if (sl_bit != (head != nullptr)) {
        return foundation::StatusCode::IntegrityCheckFailed;
      }

      const BlockHeader* prev = nullptr;
      for (const BlockHeader* cur = head; cur != nullptr; cur = cur->next_free) {
        if (cur->prev_free != prev) {
          return foundation::StatusCode::IntegrityCheckFailed;
        }
        if ((cur->size_and_flags & kBlockFreeBit) == 0U) {
          return foundation::StatusCode::IntegrityCheckFailed;
        }
        const std::size_t sz = cur->size_and_flags & kSizeMask;
        std::size_t expected_fl = 0U;
        std::size_t expected_sl = 0U;
        mapping_insert(sz, expected_fl, expected_sl);
        if (expected_fl != fl || expected_sl != sl) {
          return foundation::StatusCode::IntegrityCheckFailed;
        }
        const auto* next_phys = reinterpret_cast<const BlockHeader*>(
            reinterpret_cast<const std::uint8_t*>(cur) + kHeaderOverhead + sz);
        if (next_phys->prev_physical != cur ||
            (next_phys->size_and_flags & kPrevPhysicalFreeBit) == 0U) {
          return foundation::StatusCode::IntegrityCheckFailed;
        }
        prev = cur;
      }
    }
  }
  return foundation::Status::ok();
}

}  // namespace gbx::memory
