/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Memory Management)
 * Module: GbxMemoryManagement
 * File:   TlsfBlockHeader.hpp
 *
 * Intrusive physical/free-list block header operations, pool formatting,
 * O(1) bucket insertion/removal, and integrity verification for TLSF arenas.
 *
 * Invariants:
 *   - Low 2 bits of `size_and_flags` encode block-free and prev-physical-free.
 *   - Every formatted pool terminates with a permanently-allocated sentinel
 *     header so coalescing never walks past pool bounds.
 *
 * Concurrency:
 *   - Callers must hold the enclosing `TlsfAllocator` lock.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "gbx/MemoryManagement/TlsfBitMath.hpp"

namespace gbx::memory::detail
{

inline constexpr std::size_t kBlockFreeBit = std::size_t{1} << 0U;        ///< Block is free.
inline constexpr std::size_t kPrevPhysicalFreeBit = std::size_t{1} << 1U; ///< Predecessor free.
inline constexpr std::size_t kFlagBitsMask = kBlockFreeBit | kPrevPhysicalFreeBit;
inline constexpr std::size_t kSizeMask = ~kFlagBitsMask; ///< Mask stripping header flag bits.

template <typename BlockNode>
using BucketTable = std::array<std::array<BlockNode*, kTlsfSecondLevelCount>, kTlsfFirstLevelCount>;

/// @brief Stateless header manipulation and invariant-checking ops for TLSF blocks.
template <typename BlockNode> struct TlsfBlockOps
{
    static_assert(std::is_standard_layout_v<BlockNode>, "BlockNode must have standard layout");
    static constexpr std::size_t kHeaderOverhead = offsetof(BlockNode, next_free);
    static constexpr std::size_t kMinPayloadBytes = sizeof(BlockNode) - kHeaderOverhead;
    static constexpr std::size_t kMinSplitBlockBytes = kHeaderOverhead + kMinPayloadBytes;

    [[nodiscard]] static std::size_t BlockSize(const BlockNode* block) noexcept
    {
        return block->size_and_flags & kSizeMask;
    }

    [[nodiscard]] static bool IsFree(const BlockNode* block) noexcept
    {
        return (block->size_and_flags & kBlockFreeBit) != 0U;
    }

    [[nodiscard]] static bool IsPrevPhysicalFree(const BlockNode* block) noexcept
    {
        return (block->size_and_flags & kPrevPhysicalFreeBit) != 0U;
    }

    [[nodiscard]] static BlockNode* NextPhysical(BlockNode* block) noexcept
    {
        return reinterpret_cast<BlockNode*>(reinterpret_cast<std::uint8_t*>(block) +
                                            kHeaderOverhead + BlockSize(block));
    }

    [[nodiscard]] static const BlockNode* NextPhysical(const BlockNode* block) noexcept
    {
        return reinterpret_cast<const BlockNode*>(reinterpret_cast<const std::uint8_t*>(block) +
                                                  kHeaderOverhead + BlockSize(block));
    }

    [[nodiscard]] static void* ToPayload(BlockNode* block) noexcept
    {
        return reinterpret_cast<std::uint8_t*>(block) + kHeaderOverhead;
    }

    [[nodiscard]] static BlockNode* FromPayload(void* payload) noexcept
    {
        return reinterpret_cast<BlockNode*>(static_cast<std::uint8_t*>(payload) - kHeaderOverhead);
    }

    static void InsertFree(BlockNode* block, BucketTable<BlockNode>& buckets,
                           std::uint32_t& firstLevelBitmap,
                           std::array<std::uint32_t, kTlsfFirstLevelCount>& secondBitmaps) noexcept
    {
        const TlsfBucketIndex idx = MappingInsert(BlockSize(block));
        BlockNode* head = buckets[idx.firstLevel][idx.secondLevel];
        block->prev_free = nullptr;
        block->next_free = head;
        if (head != nullptr)
        {
            head->prev_free = block;
        }
        buckets[idx.firstLevel][idx.secondLevel] = block;
        firstLevelBitmap |= (std::uint32_t{1} << idx.firstLevel);
        secondBitmaps[idx.firstLevel] |= (std::uint32_t{1} << idx.secondLevel);
    }

    static void RemoveFree(BlockNode* block, TlsfBucketIndex idx, BucketTable<BlockNode>& buckets,
                           std::uint32_t& firstLevelBitmap,
                           std::array<std::uint32_t, kTlsfFirstLevelCount>& secondBitmaps) noexcept
    {
        BlockNode* prev = block->prev_free;
        BlockNode* next = block->next_free;
        if (next != nullptr)
        {
            next->prev_free = prev;
        }
        if (prev != nullptr)
        {
            prev->next_free = next;
        }
        else
        {
            buckets[idx.firstLevel][idx.secondLevel] = next;
            if (next == nullptr)
            {
                secondBitmaps[idx.firstLevel] &= ~(std::uint32_t{1} << idx.secondLevel);
                if (secondBitmaps[idx.firstLevel] == 0U)
                {
                    firstLevelBitmap &= ~(std::uint32_t{1} << idx.firstLevel);
                }
            }
        }
        block->prev_free = nullptr;
        block->next_free = nullptr;
    }

    static void RemoveFree(BlockNode* block, BucketTable<BlockNode>& buckets,
                           std::uint32_t& firstLevelBitmap,
                           std::array<std::uint32_t, kTlsfFirstLevelCount>& secondBitmaps) noexcept
    {
        RemoveFree(block, MappingInsert(BlockSize(block)), buckets, firstLevelBitmap,
                   secondBitmaps);
    }

    [[nodiscard]] static BlockNode* FormatInitialPool(std::uint8_t* pool, std::size_t poolBytes,
                                                      std::size_t& outPayloadBytes) noexcept
    {
        const auto rawAddr = reinterpret_cast<std::uintptr_t>(pool);
        const std::uintptr_t alignedAddr = AlignUpAddress(rawAddr, kTlsfMinAlignment);
        const auto leadPad = static_cast<std::size_t>(alignedAddr - rawAddr);
        if (poolBytes <= leadPad)
        {
            return nullptr;
        }
        const std::size_t alignedBytes = AlignDownSize(poolBytes - leadPad, kTlsfMinAlignment);
        if (alignedBytes < ((2U * kHeaderOverhead) + kMinPayloadBytes))
        {
            return nullptr;
        }

        outPayloadBytes = alignedBytes - (2U * kHeaderOverhead);
        auto* firstBlock = reinterpret_cast<BlockNode*>(alignedAddr);
        firstBlock->prev_physical = nullptr;
        firstBlock->size_and_flags = (outPayloadBytes & kSizeMask) | kBlockFreeBit;
        firstBlock->next_free = nullptr;
        firstBlock->prev_free = nullptr;

        BlockNode* sentinel = NextPhysical(firstBlock);
        sentinel->prev_physical = firstBlock;
        sentinel->size_and_flags = kPrevPhysicalFreeBit;
        return firstBlock;
    }

    [[nodiscard]] static bool
    VerifyBuckets(const BucketTable<BlockNode>& buckets, std::uint32_t firstLevelBitmap,
                  const std::array<std::uint32_t, kTlsfFirstLevelCount>& secondBitmaps) noexcept
    {
        for (std::size_t fl = 0U; fl < kTlsfFirstLevelCount; ++fl)
        {
            const bool flSet = (firstLevelBitmap & (std::uint32_t{1} << fl)) != 0U;
            if (flSet != (secondBitmaps[fl] != 0U))
            {
                return false;
            }
            for (std::size_t sl = 0U; sl < kTlsfSecondLevelCount; ++sl)
            {
                const bool slSet = (secondBitmaps[fl] & (std::uint32_t{1} << sl)) != 0U;
                const BlockNode* head = buckets[fl][sl];
                if (slSet != (head != nullptr))
                {
                    return false;
                }
                if (!VerifyFreeChain(head, fl, sl))
                {
                    return false;
                }
            }
        }
        return true;
    }

    [[nodiscard]] static bool VerifyFreeChain(const BlockNode* head, std::size_t fl,
                                              std::size_t sl) noexcept
    {
        static constexpr std::size_t kMaxChainSteps = 65536U;
        const BlockNode* prev = nullptr;
        std::size_t steps = 0U;
        for (const BlockNode* cur = head; cur != nullptr; cur = cur->next_free)
        {
            if (++steps > kMaxChainSteps || cur->prev_free != prev || !IsFree(cur))
            {
                return false;
            }
            const TlsfBucketIndex expected = MappingInsert(BlockSize(cur));
            if (expected.firstLevel != fl || expected.secondLevel != sl)
            {
                return false;
            }
            const BlockNode* nextPhys = NextPhysical(cur);
            if (nextPhys == nullptr || nextPhys->prev_physical != cur ||
                !IsPrevPhysicalFree(nextPhys))
            {
                return false;
            }
            prev = cur;
        }
        return true;
    }
};

} // namespace gbx::memory::detail
