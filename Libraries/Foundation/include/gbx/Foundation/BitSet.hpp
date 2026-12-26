/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   BitSet.hpp
 *
 * Fixed-size constexpr bitset backed by 32-bit words with hardware-accelerated
 * `find_first_set`, `find_highest_set`, and `find_first_zero` via `<bit>`. Zero heap;
 * not internally synchronized.
 */

#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>

namespace gbx::foundation
{

/// @brief Fixed-size bitset with hardware-accelerated bit scanning and zero heap allocation.
template <std::size_t BitCount> class BitSet
{
    static_assert(BitCount > 0);

public:
    static constexpr std::size_t kWordBits = 32;
    static constexpr std::size_t kWordCount = (BitCount + kWordBits - 1) / kWordBits;
    static constexpr std::size_t kInvalidIndex = static_cast<std::size_t>(-1);

    constexpr BitSet() noexcept = default;

    constexpr void reset_all() noexcept { words_.fill(0U); }

    constexpr void set_all() noexcept
    {
        words_.fill(0xFFFFFFFFU);
        mask_tail();
    }

    constexpr void set(std::size_t index) noexcept
    {
        if (index < BitCount)
        {
            words_[index / kWordBits] |= (1U << (index % kWordBits));
        }
    }

    constexpr void clear(std::size_t index) noexcept
    {
        if (index < BitCount)
        {
            words_[index / kWordBits] &= ~(1U << (index % kWordBits));
        }
    }

    [[nodiscard]] constexpr bool test(std::size_t index) const noexcept
    {
        if (index >= BitCount)
        {
            return false;
        }
        return (words_[index / kWordBits] & (1U << (index % kWordBits))) != 0U;
    }

    [[nodiscard]] constexpr bool any() const noexcept
    {
        for (std::uint32_t w : words_)
        {
            if (w != 0U)
            {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] constexpr bool none() const noexcept { return !any(); }

    [[nodiscard]] constexpr std::size_t count_set() const noexcept
    {
        std::size_t total = 0;
        for (std::uint32_t w : words_)
        {
            total += static_cast<std::size_t>(std::popcount(w));
        }
        return total;
    }

    /// @brief Returns the lowest set bit index, or `kInvalidIndex` if empty.
    [[nodiscard]] constexpr std::size_t find_first_set() const noexcept
    {
        for (std::size_t w = 0; w < kWordCount; ++w)
        {
            if (words_[w] != 0U)
            {
                const std::size_t idx =
                    w * kWordBits + static_cast<std::size_t>(std::countr_zero(words_[w]));
                return (idx < BitCount) ? idx : kInvalidIndex;
            }
        }
        return kInvalidIndex;
    }

    /// @brief Returns the highest set bit index, or `kInvalidIndex` if empty.
    [[nodiscard]] constexpr std::size_t find_highest_set() const noexcept
    {
        for (std::size_t w = kWordCount; w > 0; --w)
        {
            const std::uint32_t word = words_[w - 1];
            if (word != 0U)
            {
                const std::size_t bit = 31U - static_cast<std::size_t>(std::countl_zero(word));
                const std::size_t idx = (w - 1) * kWordBits + bit;
                if (idx < BitCount)
                {
                    return idx;
                }
            }
        }
        return kInvalidIndex;
    }

    /// @brief Returns the lowest cleared bit index, or `kInvalidIndex` if full.
    [[nodiscard]] constexpr std::size_t find_first_zero() const noexcept
    {
        for (std::size_t w = 0; w < kWordCount; ++w)
        {
            const std::uint32_t inverted = ~words_[w];
            if (inverted != 0U)
            {
                const std::size_t idx =
                    w * kWordBits + static_cast<std::size_t>(std::countr_zero(inverted));
                return (idx < BitCount) ? idx : kInvalidIndex;
            }
        }
        return kInvalidIndex;
    }

private:
    constexpr void mask_tail() noexcept
    {
        constexpr std::size_t tail_bits = BitCount % kWordBits;
        if constexpr (tail_bits != 0)
        {
            words_[kWordCount - 1] &= ((1U << tail_bits) - 1U);
        }
    }

    std::array<std::uint32_t, kWordCount> words_{};
};

} // namespace gbx::foundation
