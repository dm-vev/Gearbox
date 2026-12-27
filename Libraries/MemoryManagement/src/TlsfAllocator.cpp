/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Memory Management)
 * Module: GbxMemoryManagement
 * File:   TlsfAllocator.cpp
 *
 * Implementation of the bounded-time O(1) TLSF arena allocator with hard quota
 * enforcement, aligned allocations, immediate physical coalescing, and
 * free-list integrity auditing.
 */

#include "gbx/MemoryManagement/TlsfAllocator.hpp"

#include <bit>
#include <cstring>
#include <limits>

#include "gbx/MemoryManagement/TlsfBitMath.hpp"
#include "gbx/MemoryManagement/TlsfBlockHeader.hpp"
#include "gbx/MemoryManagement/TlsfSplitOps.hpp"

namespace gbx::memory
{

namespace
{

[[nodiscard]] bool ExceedsQuota(const GbxHeapStats& stats, std::size_t bytes) noexcept
{
    return stats.quota_bytes != 0U &&
           (bytes > stats.quota_bytes || stats.used_bytes > (stats.quota_bytes - bytes));
}

template <typename BlockOps, typename BlockNode>
[[nodiscard]] bool ComputeProjectedPayload(BlockNode* candidate, std::size_t adjusted,
                                           std::size_t effAlign, std::size_t& outPayload) noexcept
{
    std::size_t projected = BlockOps::BlockSize(candidate);
    if (effAlign > detail::kTlsfMinAlignment)
    {
        const auto rawPayload = reinterpret_cast<std::uintptr_t>(BlockOps::ToPayload(candidate));
        if ((rawPayload & (effAlign - 1U)) != 0U)
        {
            if (rawPayload >
                (std::numeric_limits<std::uintptr_t>::max() - BlockOps::kMinSplitBlockBytes))
            {
                return false;
            }
            const std::uintptr_t aligned =
                detail::AlignUpAddress(rawPayload + BlockOps::kMinSplitBlockBytes, effAlign);
            if (aligned == 0U || (aligned - rawPayload) > projected)
            {
                return false;
            }
            projected -= static_cast<std::size_t>(aligned - rawPayload);
        }
    }
    if (projected < adjusted)
    {
        return false;
    }
    outPayload = ((projected - adjusted) >= BlockOps::kMinSplitBlockBytes) ? adjusted : projected;
    return true;
}

} // namespace

foundation::Status TlsfAllocator::initialize(std::uint8_t* initialPool, std::size_t poolBytes,
                                             std::size_t hardQuotaBytes) noexcept
{
    using Ops = detail::TlsfBlockOps<BlockHeader>;
    if (initialPool == nullptr)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    std::size_t payloadBytes = 0U;
    BlockHeader* firstBlock = Ops::FormatInitialPool(initialPool, poolBytes, payloadBytes);
    if (firstBlock == nullptr)
    {
        return foundation::StatusCode::BufferTooSmall;
    }
    foundation::ScopedLock guard(lock_);
    first_level_bitmap_ = 0U;
    second_level_bitmaps_.fill(0U);
    for (auto& slRow : blocks_)
    {
        slRow.fill(nullptr);
    }
    Ops::InsertFree(firstBlock, blocks_, first_level_bitmap_, second_level_bitmaps_);
    const std::size_t quota = (hardQuotaBytes != 0U) ? hardQuotaBytes : payloadBytes;
    stats_ = GbxHeapStats{sizeof(GbxHeapStats),
                          detail::ClampToU32(quota),
                          0U,
                          0U,
                          detail::ClampToU32(payloadBytes),
                          detail::ClampToU32(payloadBytes),
                          0U,
                          0U};
    return foundation::Status::ok();
}

foundation::Status TlsfAllocator::add_memory_pool(std::uint8_t* pool,
                                                  std::size_t poolBytes) noexcept
{
    using Ops = detail::TlsfBlockOps<BlockHeader>;
    if (pool == nullptr)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    std::size_t payloadBytes = 0U;
    BlockHeader* block = Ops::FormatInitialPool(pool, poolBytes, payloadBytes);
    if (block == nullptr)
    {
        return foundation::StatusCode::BufferTooSmall;
    }
    foundation::ScopedLock guard(lock_);
    Ops::InsertFree(block, blocks_, first_level_bitmap_, second_level_bitmaps_);
    stats_.free_bytes = detail::SaturatingAddU32(stats_.free_bytes, payloadBytes);
    return foundation::Status::ok();
}

void* TlsfAllocator::allocate(std::size_t bytes, std::size_t alignment) noexcept
{
    using Ops = detail::TlsfBlockOps<BlockHeader>;
    if (bytes == 0U || !detail::IsPowerOfTwo(alignment))
    {
        return nullptr;
    }
    const std::size_t effAlign = (alignment < kMinimumAlignment) ? kMinimumAlignment : alignment;
    std::size_t adjusted = detail::AlignUpSize(bytes, kMinimumAlignment);
    if (adjusted == 0U)
    {
        return nullptr;
    }
    adjusted = (adjusted < Ops::kMinPayloadBytes) ? Ops::kMinPayloadBytes : adjusted;
    std::size_t searchBytes = adjusted;
    if (effAlign > kMinimumAlignment)
    {
        const std::size_t extra = effAlign + Ops::kMinSplitBlockBytes;
        if (adjusted > (std::numeric_limits<std::size_t>::max() - extra))
        {
            return nullptr;
        }
        searchBytes = adjusted + extra;
    }
    foundation::ScopedLock guard(lock_);
    detail::TlsfBucketIndex bucket{};
    if (ExceedsQuota(stats_, adjusted) ||
        !detail::FindSuitableBucket(first_level_bitmap_, second_level_bitmaps_.data(),
                                    detail::MappingSearch(searchBytes), bucket))
    {
        ++stats_.allocation_failures;
        return nullptr;
    }
    BlockHeader* target = blocks_[bucket.firstLevel][bucket.secondLevel];
    std::size_t projected = 0U;
    if (target == nullptr || !ComputeProjectedPayload<Ops>(target, adjusted, effAlign, projected) ||
        ExceedsQuota(stats_, projected))
    {
        ++stats_.allocation_failures;
        return nullptr;
    }
    Ops::RemoveFree(target, bucket, blocks_, first_level_bitmap_, second_level_bitmaps_);
    BlockHeader* nextPhys = Ops::NextPhysical(target);
    std::size_t targetSize = Ops::BlockSize(target);
    target = detail::SplitAlignedPrefix<Ops>(target, nextPhys, targetSize, effAlign, blocks_,
                                             first_level_bitmap_, second_level_bitmaps_, stats_);
    const bool keepPrev = Ops::IsPrevPhysicalFree(target);
    detail::SplitTrailingRemainder<Ops>(target, nextPhys, targetSize, adjusted, blocks_,
                                        first_level_bitmap_, second_level_bitmaps_, stats_);
    target->size_and_flags =
        (targetSize & detail::kSizeMask) | (keepPrev ? detail::kPrevPhysicalFreeBit : 0U);
    stats_.used_bytes = detail::SaturatingAddU32(stats_.used_bytes, targetSize);
    stats_.peak_used_bytes =
        (stats_.used_bytes > stats_.peak_used_bytes) ? stats_.used_bytes : stats_.peak_used_bytes;
    stats_.free_bytes = (stats_.free_bytes >= targetSize)
                            ? static_cast<std::uint32_t>(stats_.free_bytes - targetSize)
                            : 0U;
    ++stats_.allocation_count;
    return Ops::ToPayload(target);
}

void* TlsfAllocator::reallocate(void* ptr, std::size_t newBytes) noexcept
{
    using Ops = detail::TlsfBlockOps<BlockHeader>;
    if (ptr == nullptr)
    {
        return allocate(newBytes);
    }
    if (newBytes == 0U)
    {
        return deallocate(ptr).is_ok() ? nullptr : nullptr;
    }
    std::size_t oldSize = 0U;
    {
        foundation::ScopedLock guard(lock_);
        BlockHeader* block = Ops::FromPayload(ptr);
        if (Ops::IsFree(block))
        {
            return nullptr;
        }
        oldSize = Ops::BlockSize(block);
    }
    if (newBytes <= oldSize)
    {
        return ptr;
    }
    void* fresh = allocate(newBytes);
    if (fresh == nullptr)
    {
        return nullptr;
    }
    std::memcpy(fresh, ptr, oldSize);
    if (!deallocate(ptr).is_ok())
    {
        return fresh;
    }
    return fresh;
}

foundation::Status TlsfAllocator::deallocate(void* ptr) noexcept
{
    using Ops = detail::TlsfBlockOps<BlockHeader>;
    if (ptr == nullptr)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    foundation::ScopedLock guard(lock_);
    BlockHeader* block = Ops::FromPayload(ptr);
    if (Ops::IsFree(block))
    {
        return foundation::StatusCode::DoubleFree;
    }
    std::size_t blockSize = Ops::BlockSize(block);
    stats_.used_bytes = (stats_.used_bytes >= blockSize)
                            ? static_cast<std::uint32_t>(stats_.used_bytes - blockSize)
                            : 0U;
    stats_.free_bytes = detail::SaturatingAddU32(stats_.free_bytes, blockSize);
    stats_.allocation_count -= (stats_.allocation_count > 0U) ? 1U : 0U;
    const bool prevFree = Ops::IsPrevPhysicalFree(block);
    block->size_and_flags |= detail::kBlockFreeBit;
    if (prevFree && block->prev_physical != nullptr)
    {
        BlockHeader* prev = block->prev_physical;
        Ops::RemoveFree(prev, blocks_, first_level_bitmap_, second_level_bitmaps_);
        const bool keepPrev = Ops::IsPrevPhysicalFree(prev);
        blockSize += Ops::BlockSize(prev) + Ops::kHeaderOverhead;
        block = prev;
        block->size_and_flags = (blockSize & detail::kSizeMask) | detail::kBlockFreeBit |
                                (keepPrev ? detail::kPrevPhysicalFreeBit : 0U);
        stats_.free_bytes = detail::SaturatingAddU32(stats_.free_bytes, Ops::kHeaderOverhead);
    }
    BlockHeader* nextPhys = Ops::NextPhysical(block);
    if (Ops::IsFree(nextPhys))
    {
        Ops::RemoveFree(nextPhys, blocks_, first_level_bitmap_, second_level_bitmaps_);
        const bool keepPrev = Ops::IsPrevPhysicalFree(block);
        blockSize += Ops::kHeaderOverhead + Ops::BlockSize(nextPhys);
        block->size_and_flags = (blockSize & detail::kSizeMask) | detail::kBlockFreeBit |
                                (keepPrev ? detail::kPrevPhysicalFreeBit : 0U);
        stats_.free_bytes = detail::SaturatingAddU32(stats_.free_bytes, Ops::kHeaderOverhead);
        nextPhys = Ops::NextPhysical(block);
    }
    nextPhys->prev_physical = block;
    nextPhys->size_and_flags |= detail::kPrevPhysicalFreeBit;
    Ops::InsertFree(block, blocks_, first_level_bitmap_, second_level_bitmaps_);
    return foundation::Status::ok();
}

void TlsfAllocator::revoke_all() noexcept
{
    foundation::ScopedLock guard(lock_);
    first_level_bitmap_ = 0U;
    second_level_bitmaps_.fill(0U);
    for (auto& slRow : blocks_)
    {
        slRow.fill(nullptr);
    }
    stats_ = GbxHeapStats{sizeof(GbxHeapStats), stats_.quota_bytes, 0U, 0U, 0U, 0U, 0U, 0U};
}

GbxHeapStats TlsfAllocator::stats() const noexcept
{
    using Ops = detail::TlsfBlockOps<BlockHeader>;
    foundation::ScopedLock guard(lock_);
    GbxHeapStats copy = stats_;
    std::size_t largest = 0U;
    if (first_level_bitmap_ != 0U)
    {
        const auto maxFl = static_cast<std::size_t>(std::bit_width(first_level_bitmap_) - 1U);
        if (maxFl < kFirstLevelIndexCount && second_level_bitmaps_[maxFl] != 0U)
        {
            const auto maxSl =
                static_cast<std::size_t>(std::bit_width(second_level_bitmaps_[maxFl]) - 1U);
            for (const BlockHeader* cur = blocks_[maxFl][maxSl]; cur != nullptr;
                 cur = cur->next_free)
            {
                largest = (Ops::BlockSize(cur) > largest) ? Ops::BlockSize(cur) : largest;
            }
        }
    }
    copy.largest_free_block_bytes = detail::ClampToU32(largest);
    return copy;
}

foundation::Status TlsfAllocator::verify_integrity() const noexcept
{
    using Ops = detail::TlsfBlockOps<BlockHeader>;
    foundation::ScopedLock guard(lock_);
    return Ops::VerifyBuckets(blocks_, first_level_bitmap_, second_level_bitmaps_)
               ? foundation::Status::ok()
               : foundation::Status{foundation::StatusCode::IntegrityCheckFailed};
}

} // namespace gbx::memory
