/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Memory Management)
 * Module: GbxMemoryManagement
 * File:   TlsfSplitOps.hpp
 *
 * Aligned-prefix and trailing-remainder block splitting helpers for
 * `TlsfAllocator::allocate()`. Keeps free-list metadata, physical predecessor
 * links, and accounting statistics strictly synchronized.
 *
 * Concurrency:
 *   - Callers must hold the enclosing `TlsfAllocator` lock.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "gbx/Kernel/Abi/MemoryManagement/MemoryTypes.h"
#include "gbx/MemoryManagement/TlsfBitMath.hpp"
#include "gbx/MemoryManagement/TlsfBlockHeader.hpp"

namespace gbx::memory::detail
{

/// @brief Carves off an unaligned leading free fragment so payload satisfies `effAlign`.
template <typename BlockOps, typename BlockNode>
[[nodiscard]] BlockNode* SplitAlignedPrefix(BlockNode* target, BlockNode* nextPhys,
                                            std::size_t& targetSize, std::size_t effAlign,
                                            BucketTable<BlockNode>& buckets, std::uint32_t& flMap,
                                            std::array<std::uint32_t, kTlsfFirstLevelCount>& slMaps,
                                            GbxHeapStats& stats) noexcept
{
    if (effAlign <= kTlsfMinAlignment)
    {
        return target;
    }
    const auto rawPayload = reinterpret_cast<std::uintptr_t>(BlockOps::ToPayload(target));
    if ((rawPayload & (effAlign - 1U)) == 0U)
    {
        return target;
    }
    const std::uintptr_t alignedPayload =
        AlignUpAddress(rawPayload + BlockOps::kMinSplitBlockBytes, effAlign);
    const auto gap = static_cast<std::size_t>(alignedPayload - rawPayload);
    const std::size_t leadPayload = gap - BlockOps::kHeaderOverhead;
    const std::size_t trailPayload = targetSize - gap;
    const bool keepPrev = BlockOps::IsPrevPhysicalFree(target);
    auto* alignedBlk = reinterpret_cast<BlockNode*>(alignedPayload - BlockOps::kHeaderOverhead);
    target->size_and_flags =
        (leadPayload & kSizeMask) | kBlockFreeBit | (keepPrev ? kPrevPhysicalFreeBit : 0U);
    alignedBlk->prev_physical = target;
    alignedBlk->size_and_flags = (trailPayload & kSizeMask) | kPrevPhysicalFreeBit;
    nextPhys->prev_physical = alignedBlk;
    BlockOps::InsertFree(target, buckets, flMap, slMaps);
    if (stats.free_bytes >= BlockOps::kHeaderOverhead)
    {
        stats.free_bytes -= static_cast<std::uint32_t>(BlockOps::kHeaderOverhead);
    }
    targetSize = trailPayload;
    return alignedBlk;
}

template <typename BlockOps, typename BlockNode>
void SplitTrailingRemainder(BlockNode* target, BlockNode* nextPhys, std::size_t& targetSize,
                            std::size_t adjusted, BucketTable<BlockNode>& buckets,
                            std::uint32_t& flMap,
                            std::array<std::uint32_t, kTlsfFirstLevelCount>& slMaps,
                            GbxHeapStats& stats) noexcept
{
    if (targetSize < (adjusted + BlockOps::kMinSplitBlockBytes))
    {
        nextPhys->size_and_flags &= ~kPrevPhysicalFreeBit;
        return;
    }
    const std::size_t remPayload = targetSize - adjusted - BlockOps::kHeaderOverhead;
    auto* remBlk = reinterpret_cast<BlockNode*>(reinterpret_cast<std::uint8_t*>(target) +
                                                BlockOps::kHeaderOverhead + adjusted);
    remBlk->prev_physical = target;
    remBlk->size_and_flags = (remPayload & kSizeMask) | kBlockFreeBit;
    nextPhys->prev_physical = remBlk;
    nextPhys->size_and_flags |= kPrevPhysicalFreeBit;
    targetSize = adjusted;
    BlockOps::InsertFree(remBlk, buckets, flMap, slMaps);
    if (stats.free_bytes >= BlockOps::kHeaderOverhead)
    {
        stats.free_bytes -= static_cast<std::uint32_t>(BlockOps::kHeaderOverhead);
    }
}

} // namespace gbx::memory::detail
