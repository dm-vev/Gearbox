/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Memory Management)
 * Module: GbxMemoryManagement
 * File:   SlabCache.hpp
 *
 * O(1) static SRAM slab allocator backed by an intrusive freelist with high-watermark
 * telemetry and bounds-checked deallocation. Zero heap; InterruptSafeSpinLock-protected
 * (SMP and ISR-safe).
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"

namespace gbx::memory
{

/// @brief Usage and failure counters reported by `SlabCache::telemetry()`.
struct SlabCacheTelemetry
{
    std::size_t block_size_bytes{0};
    std::size_t capacity_blocks{0};
    std::size_t active_blocks{0};
    std::size_t peak_active_blocks{0};
    std::uint64_t total_allocations{0};
    std::uint64_t allocation_failures{0};
};

/// @brief O(1) static SRAM slab pool with intrusive freelist and IRQ safety.
template <std::size_t BlockSize, std::size_t BlockCount> class SlabCache
{
    static_assert(BlockSize >= sizeof(void*) && (BlockSize % alignof(std::max_align_t)) == 0,
                  "SlabCache BlockSize must be a multiple of max_align_t");
    static_assert(BlockCount > 0);

public:
    SlabCache() noexcept { reset(); }
    SlabCache(const SlabCache&) = delete;
    SlabCache& operator=(const SlabCache&) = delete;

    /// @brief Rebuilds the freelist and resets telemetry counters to zero.
    void reset() noexcept
    {
        foundation::ScopedInterruptLock guard(lock_);
        free_head_ = nullptr;
        for (std::size_t i = BlockCount; i > 0; --i)
        {
            auto* node = reinterpret_cast<FreeNode*>(storage_[i - 1].data());
            node->next = free_head_;
            free_head_ = node;
        }
        telemetry_ = SlabCacheTelemetry{BlockSize, BlockCount, 0, 0, 0, 0};
    }

    /// @brief Pops one aligned block in O(1); returns nullptr when exhausted.
    [[nodiscard]] void* allocate() noexcept
    {
        foundation::ScopedInterruptLock guard(lock_);
        if (free_head_ == nullptr)
        {
            ++telemetry_.allocation_failures;
            return nullptr;
        }
        FreeNode* node = free_head_;
        free_head_ = node->next;
        ++telemetry_.active_blocks;
        ++telemetry_.total_allocations;
        if (telemetry_.active_blocks > telemetry_.peak_active_blocks)
        {
            telemetry_.peak_active_blocks = telemetry_.active_blocks;
        }
        return static_cast<void*>(node);
    }

    /// @brief Validates pointer alignment and bounds, then returns the block to the freelist.
    [[nodiscard]] foundation::Status deallocate(void* ptr) noexcept
    {
        if (ptr == nullptr)
        {
            return foundation::StatusCode::InvalidArgument;
        }
        const auto base = reinterpret_cast<std::uintptr_t>(storage_.data());
        const auto addr = reinterpret_cast<std::uintptr_t>(ptr);
        const std::size_t span = BlockSize * BlockCount;
        if (addr < base || addr >= base + span || ((addr - base) % BlockSize) != 0)
        {
            return foundation::StatusCode::OutOfRange;
        }
        foundation::ScopedInterruptLock guard(lock_);
        auto* node = static_cast<FreeNode*>(ptr);
        node->next = free_head_;
        free_head_ = node;
        if (telemetry_.active_blocks > 0)
        {
            --telemetry_.active_blocks;
        }
        return foundation::Status::ok();
    }

    [[nodiscard]] bool owns(const void* ptr) const noexcept
    {
        const auto base = reinterpret_cast<std::uintptr_t>(storage_.data());
        const auto addr = reinterpret_cast<std::uintptr_t>(ptr);
        return addr >= base && addr < base + (BlockSize * BlockCount);
    }

    [[nodiscard]] SlabCacheTelemetry telemetry() const noexcept
    {
        foundation::ScopedInterruptLock guard(lock_);
        return telemetry_;
    }

private:
    struct FreeNode
    {
        FreeNode* next{nullptr};
    };

    mutable foundation::InterruptSafeSpinLock lock_{};
    alignas(
        std::max_align_t) std::array<std::array<std::uint8_t, BlockSize>, BlockCount> storage_{};
    FreeNode* free_head_{nullptr};
    SlabCacheTelemetry telemetry_{};
};

} // namespace gbx::memory
