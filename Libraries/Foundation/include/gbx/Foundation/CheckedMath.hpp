/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   CheckedMath.hpp
 *
 * Overflow-checked unsigned integer arithmetic, checked power-of-two alignment, and
 * container bounds validation for untrusted syscall pointers, offsets, and headers.
 * Pure constexpr, zero heap, thread- and ISR-safe.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>

#include "gbx/Foundation/Optional.hpp"

namespace gbx::foundation
{

/// @brief Returns `a + b`, or `kNullOpt` on unsigned overflow.
template <typename UnsignedInt>
    requires(std::is_unsigned_v<UnsignedInt>)
[[nodiscard]] constexpr Optional<UnsignedInt> checked_add(UnsignedInt a, UnsignedInt b) noexcept
{
    if (std::numeric_limits<UnsignedInt>::max() - a < b)
    {
        return kNullOpt;
    }
    return Optional<UnsignedInt>{static_cast<UnsignedInt>(a + b)};
}

/// @brief Returns `a - b`, or `kNullOpt` on unsigned underflow.
template <typename UnsignedInt>
    requires(std::is_unsigned_v<UnsignedInt>)
[[nodiscard]] constexpr Optional<UnsignedInt> checked_sub(UnsignedInt a, UnsignedInt b) noexcept
{
    if (a < b)
    {
        return kNullOpt;
    }
    return Optional<UnsignedInt>{static_cast<UnsignedInt>(a - b)};
}

/// @brief Returns `a * b`, or `kNullOpt` on unsigned overflow.
template <typename UnsignedInt>
    requires(std::is_unsigned_v<UnsignedInt>)
[[nodiscard]] constexpr Optional<UnsignedInt> checked_mul(UnsignedInt a, UnsignedInt b) noexcept
{
    if (a == 0 || b == 0)
    {
        return Optional<UnsignedInt>{static_cast<UnsignedInt>(0)};
    }
    if (std::numeric_limits<UnsignedInt>::max() / a < b)
    {
        return kNullOpt;
    }
    return Optional<UnsignedInt>{static_cast<UnsignedInt>(a * b)};
}

[[nodiscard]] constexpr Optional<std::size_t> checked_align_up(std::size_t value,
                                                               std::size_t alignment) noexcept
{
    if (alignment == 0 || (alignment & (alignment - 1)) != 0)
    {
        return kNullOpt;
    }
    const auto sum = checked_add(value, alignment - 1);
    if (!sum)
    {
        return kNullOpt;
    }
    return Optional<std::size_t>{(*sum) & ~(alignment - 1)};
}

/// @brief Returns true if `[offset, offset + length)` fits inside `container_size` without
/// overflow.
[[nodiscard]] constexpr bool range_within_bounds(std::size_t offset, std::size_t length,
                                                 std::size_t container_size) noexcept
{
    const auto end = checked_add(offset, length);
    return end.has_value() && (*end <= container_size);
}

} // namespace gbx::foundation
