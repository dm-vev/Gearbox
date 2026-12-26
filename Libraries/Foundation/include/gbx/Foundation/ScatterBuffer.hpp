/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   ScatterBuffer.hpp
 *
 * Scatter-gather buffer descriptors (`ScatterBuffer`, `ConstScatterBuffer`) and sequential
 * cursors (`ScatterCursor`, `ConstScatterCursor`) for zero-copy IPC and vectored I/O.
 * Binary-compatible with `GbxScatterBuffer`; zero heap, not internally synchronized.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace gbx::foundation
{

using ByteSpan = std::span<std::uint8_t>;
using ConstByteSpan = std::span<const std::uint8_t>;

/// @brief Mutable scatter-gather segment descriptor (ABI-compatible with `GbxScatterBuffer`).
struct ScatterBuffer
{
    std::uint8_t* data{nullptr};
    std::size_t length{0};
};

struct ConstScatterBuffer
{
    const std::uint8_t* data{nullptr};
    std::size_t length{0};
};

/// @brief Sequential read/write cursor over a span of mutable `ScatterBuffer` segments.
class ScatterCursor
{
public:
    constexpr ScatterCursor(std::span<const ScatterBuffer> segments) noexcept
        : segments_(segments)
    {
    }

    [[nodiscard]] constexpr std::size_t total_bytes() const noexcept
    {
        std::size_t sum = 0;
        for (const auto& s : segments_)
        {
            sum += s.length;
        }
        return sum;
    }

    [[nodiscard]] constexpr std::size_t remaining_bytes() const noexcept
    {
        if (segment_index_ >= segments_.size())
        {
            return 0;
        }
        std::size_t rem = segments_[segment_index_].length - offset_in_segment_;
        for (std::size_t i = segment_index_ + 1; i < segments_.size(); ++i)
        {
            rem += segments_[i].length;
        }
        return rem;
    }

    std::size_t copy_from(ConstByteSpan src) noexcept
    {
        std::size_t copied = 0;
        while (copied < src.size() && segment_index_ < segments_.size())
        {
            const auto& seg = segments_[segment_index_];
            const std::size_t avail = seg.length - offset_in_segment_;
            if (avail == 0)
            {
                ++segment_index_;
                offset_in_segment_ = 0;
                continue;
            }
            const std::size_t chunk = (src.size() - copied < avail) ? (src.size() - copied) : avail;
            std::memcpy(seg.data + offset_in_segment_, src.data() + copied, chunk);
            copied += chunk;
            offset_in_segment_ += chunk;
            if (offset_in_segment_ == seg.length)
            {
                ++segment_index_;
                offset_in_segment_ = 0;
            }
        }
        return copied;
    }

    std::size_t copy_to(ByteSpan dst) noexcept
    {
        std::size_t copied = 0;
        while (copied < dst.size() && segment_index_ < segments_.size())
        {
            const auto& seg = segments_[segment_index_];
            const std::size_t avail = seg.length - offset_in_segment_;
            if (avail == 0)
            {
                ++segment_index_;
                offset_in_segment_ = 0;
                continue;
            }
            const std::size_t chunk = (dst.size() - copied < avail) ? (dst.size() - copied) : avail;
            std::memcpy(dst.data() + copied, seg.data + offset_in_segment_, chunk);
            copied += chunk;
            offset_in_segment_ += chunk;
            if (offset_in_segment_ == seg.length)
            {
                ++segment_index_;
                offset_in_segment_ = 0;
            }
        }
        return copied;
    }

private:
    std::span<const ScatterBuffer> segments_;
    std::size_t segment_index_{0};
    std::size_t offset_in_segment_{0};
};

/// @brief Read-only sequential cursor over a span of `ConstScatterBuffer` segments.
class ConstScatterCursor
{
public:
    constexpr explicit ConstScatterCursor(std::span<const ConstScatterBuffer> segments) noexcept
        : segments_(segments)
    {
    }

    [[nodiscard]] constexpr std::size_t total_bytes() const noexcept
    {
        std::size_t sum = 0;
        for (const auto& seg : segments_)
        {
            sum += seg.length;
        }
        return sum;
    }

    [[nodiscard]] constexpr std::size_t remaining_bytes() const noexcept
    {
        if (segment_index_ >= segments_.size())
        {
            return 0;
        }
        std::size_t rem = segments_[segment_index_].length - offset_in_segment_;
        for (std::size_t idx = segment_index_ + 1; idx < segments_.size(); ++idx)
        {
            rem += segments_[idx].length;
        }
        return rem;
    }

    std::size_t copy_to(ByteSpan dst) noexcept
    {
        std::size_t copied = 0;
        while (copied < dst.size() && segment_index_ < segments_.size())
        {
            const auto& seg = segments_[segment_index_];
            const std::size_t avail = seg.length - offset_in_segment_;
            if (avail == 0)
            {
                ++segment_index_;
                offset_in_segment_ = 0;
                continue;
            }
            const std::size_t chunk = (dst.size() - copied < avail) ? (dst.size() - copied) : avail;
            std::memcpy(dst.data() + copied, seg.data + offset_in_segment_, chunk);
            copied += chunk;
            offset_in_segment_ += chunk;
            if (offset_in_segment_ == seg.length)
            {
                ++segment_index_;
                offset_in_segment_ = 0;
            }
        }
        return copied;
    }

private:
    std::span<const ConstScatterBuffer> segments_;
    std::size_t segment_index_{0};
    std::size_t offset_in_segment_{0};
};

} // namespace gbx::foundation
