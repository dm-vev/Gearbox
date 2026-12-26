/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Memory Management)
 * Module: GbxMemoryManagement
 * File:   TlsfBitMath.hpp
 *
 * O(1) Two-Level Segregated Fit (TLSF) bucket mapping, overflow-safe address
 * and size alignment helpers, and bitmap search primitives.
 *
 * Invariants:
 *   - Pure `constexpr` helpers; zero heap allocation, zero mutable state.
 *   - Power-of-two alignment checks prevent wrap-around UB in `AlignUp*`.
 */

#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace gbx::memory::detail
{

inline constexpr std::size_t kTlsfFirstLevelCount = 24U; ///< Coarse power-of-two size classes.
inline constexpr std::size_t kTlsfSecondLevelLog2 = 4U;  ///< 16 linear subdivisions per FL class.
inline constexpr std::size_t kTlsfSecondLevelCount = std::size_t{1} << kTlsfSecondLevelLog2;
inline constexpr std::size_t kTlsfMinAlignment = 8U;      ///< Minimum returned payload alignment.
inline constexpr std::size_t kTlsfLinearTierLimit = 128U; ///< Linear FL=0 tier ceiling (bytes).
inline constexpr std::size_t kTlsfFirstLevelShift = 6U;   ///< MSB offset mapping size to FL.

/// @brief Two-level `(firstLevel, secondLevel)` free-list bucket coordinates.
struct TlsfBucketIndex
{
    std::size_t firstLevel{0U};  ///< Coarse logarithmic class index.
    std::size_t secondLevel{0U}; ///< Fine linear subdivision index.
};

/// @brief Returns true iff `value` is a non-zero power of two.
[[nodiscard]] constexpr bool IsPowerOfTwo(std::size_t value) noexcept
{
    return value != 0U && (value & (value - 1U)) == 0U;
}

[[nodiscard]] constexpr std::uintptr_t AlignUpAddress(std::uintptr_t value,
                                                      std::size_t alignment) noexcept
{
    if (alignment == 0U)
    {
        return value;
    }
    const std::size_t mask = alignment - 1U;
    if (value > (std::numeric_limits<std::uintptr_t>::max() - mask))
    {
        return 0U;
    }
    return (value + mask) & ~static_cast<std::uintptr_t>(mask);
}

[[nodiscard]] constexpr std::size_t AlignUpSize(std::size_t value, std::size_t alignment) noexcept
{
    const std::size_t mask = alignment - 1U;
    if (value > (std::numeric_limits<std::size_t>::max() - mask))
    {
        return 0U;
    }
    return (value + mask) & ~mask;
}

[[nodiscard]] constexpr std::size_t AlignDownSize(std::size_t value, std::size_t alignment) noexcept
{
    return value & ~(alignment - 1U);
}

[[nodiscard]] constexpr std::uint32_t ClampToU32(std::size_t value) noexcept
{
#if SIZE_MAX > UINT32_MAX
    if (value > 0xFFFFFFFFULL)
    {
        return 0xFFFFFFFFU;
    }
#endif
    return static_cast<std::uint32_t>(value);
}

[[nodiscard]] constexpr std::uint32_t SaturatingAddU32(std::uint32_t lhs, std::size_t rhs) noexcept
{
    const std::uint32_t add = ClampToU32(rhs);
    return (add > (0xFFFFFFFFU - lhs)) ? 0xFFFFFFFFU : (lhs + add);
}

[[nodiscard]] constexpr TlsfBucketIndex MappingInsert(std::size_t blockSize) noexcept
{
    if (blockSize < kTlsfLinearTierLimit)
    {
        std::size_t sl = blockSize / kTlsfMinAlignment;
        if (sl >= kTlsfSecondLevelCount)
        {
            sl = kTlsfSecondLevelCount - 1U;
        }
        return TlsfBucketIndex{0U, sl};
    }
    const auto msb = static_cast<std::size_t>(std::bit_width(blockSize) - 1U);
    const std::size_t fl = msb - kTlsfFirstLevelShift;
    if (fl >= kTlsfFirstLevelCount)
    {
        return TlsfBucketIndex{kTlsfFirstLevelCount - 1U, kTlsfSecondLevelCount - 1U};
    }
    const std::size_t sl = (blockSize >> (msb - kTlsfSecondLevelLog2)) ^ kTlsfSecondLevelCount;
    return TlsfBucketIndex{fl, sl};
}

[[nodiscard]] constexpr TlsfBucketIndex MappingSearch(std::size_t requestedSize) noexcept
{
    std::size_t rounded = requestedSize;
    if (rounded >= kTlsfLinearTierLimit)
    {
        const auto msb = static_cast<std::size_t>(std::bit_width(rounded) - 1U);
        const std::size_t stepMask = (std::size_t{1} << (msb - kTlsfSecondLevelLog2)) - 1U;
        if (rounded <= (std::numeric_limits<std::size_t>::max() - stepMask))
        {
            rounded += stepMask;
        }
    }
    return MappingInsert(rounded);
}

[[nodiscard]] constexpr bool FindSuitableBucket(std::uint32_t firstLevelBitmap,
                                                const std::uint32_t* secondLevelBitmaps,
                                                TlsfBucketIndex searchStart,
                                                TlsfBucketIndex& outBucket) noexcept
{
    if (secondLevelBitmaps == nullptr || searchStart.firstLevel >= kTlsfFirstLevelCount ||
        searchStart.secondLevel >= kTlsfSecondLevelCount)
    {
        return false;
    }
    std::size_t fl = searchStart.firstLevel;
    std::uint32_t slMap = secondLevelBitmaps[fl] & (~std::uint32_t{0} << searchStart.secondLevel);
    if (slMap == 0U)
    {
        const std::uint32_t flMap = ((fl + 1U) < kTlsfFirstLevelCount)
                                        ? (firstLevelBitmap & (~std::uint32_t{0} << (fl + 1U)))
                                        : 0U;
        if (flMap == 0U)
        {
            return false;
        }
        fl = static_cast<std::size_t>(std::countr_zero(flMap));
        slMap = secondLevelBitmaps[fl];
    }
    outBucket = TlsfBucketIndex{fl, static_cast<std::size_t>(std::countr_zero(slMap))};
    return true;
}

} // namespace gbx::memory::detail
