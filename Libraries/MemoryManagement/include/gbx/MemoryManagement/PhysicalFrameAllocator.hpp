/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Memory Management)
 * Module: GbxMemoryManagement
 * File:   PhysicalFrameAllocator.hpp
 *
 * Portable fixed-frame physical memory allocator parameterized by runtime `frame_size_bytes`.
 * Tracks per-frame reference counts for Copy-on-Write sharing and supports contiguous runs.
 * Static bitmap storage (zero heap) protected by InterruptSafeSpinLock (SMP and ISR-safe).
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

#include "gbx/Foundation/BitSet.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Synchronization.hpp"

namespace gbx::memory
{

using PhysicalAddress = std::uintptr_t;

/// @brief Descriptor for an allocated physical memory frame or contiguous run start.
struct PhysicalFrame
{
    PhysicalAddress address{0};
    std::uint32_t frame_index{0};
    std::uint32_t frame_size_bytes{0};
};

/// @brief Portable fixed-frame physical allocator with runtime frame size and ref-counting.
template <std::size_t MaxFrames> class PhysicalFrameAllocator
{
public:
    /// @brief Initializes the managed physical range and clears all allocations and ref-counts.
    void initialize(PhysicalAddress base_address, std::size_t frame_size_bytes,
                    std::size_t frame_count) noexcept
    {
        foundation::ScopedInterruptLock guard(lock_);
        base_address_ = base_address;
        frame_size_bytes_ = frame_size_bytes;
        total_frames_ = (frame_count <= MaxFrames) ? frame_count : MaxFrames;
        allocated_mask_.reset_all();
        ref_counts_.fill(0);
        allocated_count_ = 0;
    }

    /// @brief Allocates a single free physical frame with initial reference count 1.
    [[nodiscard]] foundation::Expected<PhysicalFrame> allocate_one() noexcept
    {
        foundation::ScopedInterruptLock guard(lock_);
        const std::size_t idx = allocated_mask_.find_first_zero();
        if (idx == foundation::BitSet<MaxFrames>::kInvalidIndex || idx >= total_frames_)
        {
            return foundation::Status{foundation::StatusCode::OutOfMemory};
        }
        allocated_mask_.set(idx);
        ref_counts_[idx] = 1;
        ++allocated_count_;
        return PhysicalFrame{base_address_ + (idx * frame_size_bytes_),
                             static_cast<std::uint32_t>(idx),
                             static_cast<std::uint32_t>(frame_size_bytes_)};
    }

    /// @brief Allocates `frame_count` contiguous free physical frames (each ref-counted to 1).
    [[nodiscard]] foundation::Expected<PhysicalFrame>
    allocate_contiguous(std::size_t frame_count) noexcept
    {
        if (frame_count == 0 || frame_count > total_frames_)
        {
            return foundation::Status{foundation::StatusCode::InvalidArgument};
        }
        foundation::ScopedInterruptLock guard(lock_);
        std::size_t run_start = 0;
        std::size_t run_len = 0;
        for (std::size_t i = 0; i < total_frames_; ++i)
        {
            if (!allocated_mask_.test(i))
            {
                if (run_len == 0)
                {
                    run_start = i;
                }
                ++run_len;
                if (run_len == frame_count)
                {
                    for (std::size_t j = run_start; j < run_start + frame_count; ++j)
                    {
                        allocated_mask_.set(j);
                        ref_counts_[j] = 1;
                    }
                    allocated_count_ += frame_count;
                    return PhysicalFrame{base_address_ + (run_start * frame_size_bytes_),
                                         static_cast<std::uint32_t>(run_start),
                                         static_cast<std::uint32_t>(frame_size_bytes_)};
                }
            }
            else
            {
                run_len = 0;
            }
        }
        return foundation::Status{foundation::StatusCode::OutOfMemory};
    }

    /// @brief Increments physical frame share count for Copy-on-Write clones.
    [[nodiscard]] foundation::Status retain_frame(std::uint32_t frame_index) noexcept
    {
        if (frame_index >= total_frames_)
        {
            return foundation::StatusCode::OutOfRange;
        }
        foundation::ScopedInterruptLock guard(lock_);
        if (!allocated_mask_.test(frame_index) || ref_counts_[frame_index] == 0)
        {
            return foundation::StatusCode::InvalidState;
        }
        if (ref_counts_[frame_index] == std::numeric_limits<std::uint16_t>::max())
        {
            return foundation::StatusCode::OutOfRange;
        }
        ++ref_counts_[frame_index];
        return foundation::Status::ok();
    }

    [[nodiscard]] std::uint16_t frame_reference_count(std::uint32_t frame_index) const noexcept
    {
        if (frame_index >= total_frames_)
        {
            return 0;
        }
        foundation::ScopedInterruptLock guard(lock_);
        return ref_counts_[frame_index];
    }

    [[nodiscard]] foundation::Expected<PhysicalFrame>
    describe_frame(std::uint32_t frame_index) const noexcept
    {
        if (frame_index >= total_frames_)
        {
            return foundation::Status{foundation::StatusCode::OutOfRange};
        }
        foundation::ScopedInterruptLock guard(lock_);
        if (!allocated_mask_.test(frame_index))
        {
            return foundation::Status{foundation::StatusCode::InvalidState};
        }
        return PhysicalFrame{base_address_ +
                                 (static_cast<std::size_t>(frame_index) * frame_size_bytes_),
                             frame_index, static_cast<std::uint32_t>(frame_size_bytes_)};
    }

    /// @brief Decrements ref-counts and frees frames whose count reaches zero.
    [[nodiscard]] foundation::Status free_frames(std::uint32_t start_index,
                                                 std::size_t frame_count = 1) noexcept
    {
        if (frame_count == 0 || static_cast<std::size_t>(start_index) + frame_count > total_frames_)
        {
            return foundation::StatusCode::OutOfRange;
        }
        foundation::ScopedInterruptLock guard(lock_);
        for (std::size_t i = start_index; i < start_index + frame_count; ++i)
        {
            if (!allocated_mask_.test(i) || ref_counts_[i] == 0)
            {
                return foundation::StatusCode::DoubleFree;
            }
        }
        for (std::size_t i = start_index; i < start_index + frame_count; ++i)
        {
            --ref_counts_[i];
            if (ref_counts_[i] == 0)
            {
                allocated_mask_.clear(i);
                --allocated_count_;
            }
        }
        return foundation::Status::ok();
    }

    [[nodiscard]] std::size_t frame_size_bytes() const noexcept { return frame_size_bytes_; }
    [[nodiscard]] std::size_t total_frames() const noexcept { return total_frames_; }
    [[nodiscard]] std::size_t free_frame_count() const noexcept
    {
        return total_frames_ - allocated_count_;
    }

private:
    mutable foundation::InterruptSafeSpinLock lock_{};
    PhysicalAddress base_address_{0};
    std::size_t frame_size_bytes_{0};
    std::size_t total_frames_{0};
    std::size_t allocated_count_{0};
    foundation::BitSet<MaxFrames> allocated_mask_{};
    std::array<std::uint16_t, MaxFrames> ref_counts_{};
};

} // namespace gbx::memory
