/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   BitField.hpp
 *
 * Portable compile-time bitfield descriptor and unaligned-safe, endian-explicit wire value
 * wrappers (`LittleEndianValue`, `BigEndianValue`). Pure constexpr, zero heap, trivially
 * copyable, and immune to C bitfield ordering hazards.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::foundation
{

/// @brief Portable compile-time bitfield descriptor avoiding C bitfield ordering hazards.
template <typename StorageUint, std::size_t BitOffset, std::size_t BitWidth,
          typename ValueType = StorageUint>
struct BitField
{
    static_assert(std::is_unsigned_v<StorageUint>, "BitField requires an unsigned StorageUint");
    static_assert(BitWidth > 0 && (BitOffset + BitWidth) <= (sizeof(StorageUint) * 8U),
                  "BitField range exceeds StorageUint bit width");

    static constexpr std::size_t kOffset = BitOffset;
    static constexpr std::size_t kWidth = BitWidth;
    static constexpr StorageUint kUnshiftedMask =
        (BitWidth == sizeof(StorageUint) * 8U)
            ? ~static_cast<StorageUint>(0)
            : static_cast<StorageUint>((static_cast<StorageUint>(1U) << BitWidth) - 1U);
    static constexpr StorageUint kShiftedMask =
        static_cast<StorageUint>(kUnshiftedMask << BitOffset);

    [[nodiscard]] static constexpr ValueType extract(StorageUint raw_word) noexcept
    {
        return static_cast<ValueType>((raw_word >> BitOffset) & kUnshiftedMask);
    }

    [[nodiscard]] static constexpr StorageUint encode(ValueType field_val) noexcept
    {
        return static_cast<StorageUint>((static_cast<StorageUint>(field_val) & kUnshiftedMask)
                                        << BitOffset);
    }

    [[nodiscard]] static constexpr StorageUint insert(StorageUint raw_word,
                                                      ValueType field_val) noexcept
    {
        return static_cast<StorageUint>((raw_word & ~kShiftedMask) | encode(field_val));
    }

    [[nodiscard]] static constexpr StorageUint clear(StorageUint raw_word) noexcept
    {
        return static_cast<StorageUint>(raw_word & ~kShiftedMask);
    }
};

/// @brief Unaligned-safe little-endian wire value wrapper for binary containers and protocols.
template <typename UintType>
    requires(std::is_unsigned_v<UintType> &&
             (sizeof(UintType) == 2 || sizeof(UintType) == 4 || sizeof(UintType) == 8))
class LittleEndianValue
{
public:
    constexpr LittleEndianValue() noexcept = default;
    constexpr explicit LittleEndianValue(UintType host_value) noexcept { store(host_value); }

    [[nodiscard]] constexpr UintType load() const noexcept
    {
        if constexpr (sizeof(UintType) == 2)
        {
            return read_little_endian_u16(bytes_.data());
        }
        else if constexpr (sizeof(UintType) == 4)
        {
            return read_little_endian_u32(bytes_.data());
        }
        else
        {
            return read_little_endian_u64(bytes_.data());
        }
    }

    constexpr void store(UintType host_value) noexcept
    {
        if constexpr (sizeof(UintType) == 2)
        {
            write_little_endian_u16(bytes_.data(), host_value);
        }
        else if constexpr (sizeof(UintType) == 4)
        {
            write_little_endian_u32(bytes_.data(), host_value);
        }
        else
        {
            write_little_endian_u64(bytes_.data(), host_value);
        }
    }

    [[nodiscard]] constexpr const std::uint8_t* raw_bytes() const noexcept { return bytes_.data(); }
    [[nodiscard]] constexpr bool operator==(const LittleEndianValue&) const noexcept = default;

private:
    std::array<std::uint8_t, sizeof(UintType)> bytes_{};
};

/// @brief Unaligned-safe big-endian wire value wrapper for binary containers and protocols.
template <typename UintType>
    requires(std::is_unsigned_v<UintType> &&
             (sizeof(UintType) == 2 || sizeof(UintType) == 4 || sizeof(UintType) == 8))
class BigEndianValue
{
public:
    constexpr BigEndianValue() noexcept = default;
    constexpr explicit BigEndianValue(UintType host_value) noexcept { store(host_value); }

    [[nodiscard]] constexpr UintType load() const noexcept
    {
        if constexpr (sizeof(UintType) == 2)
        {
            return read_big_endian_u16(bytes_.data());
        }
        else if constexpr (sizeof(UintType) == 4)
        {
            return read_big_endian_u32(bytes_.data());
        }
        else
        {
            return read_big_endian_u64(bytes_.data());
        }
    }

    constexpr void store(UintType host_value) noexcept
    {
        if constexpr (sizeof(UintType) == 2)
        {
            write_big_endian_u16(bytes_.data(), host_value);
        }
        else if constexpr (sizeof(UintType) == 4)
        {
            write_big_endian_u32(bytes_.data(), host_value);
        }
        else
        {
            write_big_endian_u64(bytes_.data(), host_value);
        }
    }

    [[nodiscard]] constexpr const std::uint8_t* raw_bytes() const noexcept { return bytes_.data(); }
    [[nodiscard]] constexpr bool operator==(const BigEndianValue&) const noexcept = default;

private:
    std::array<std::uint8_t, sizeof(UintType)> bytes_{};
};

static_assert(std::is_trivially_copyable_v<LittleEndianValue<std::uint16_t>>);
static_assert(std::is_trivially_copyable_v<LittleEndianValue<std::uint32_t>>);
static_assert(std::is_trivially_copyable_v<LittleEndianValue<std::uint64_t>>);
static_assert(std::is_trivially_copyable_v<BigEndianValue<std::uint16_t>>);
static_assert(std::is_trivially_copyable_v<BigEndianValue<std::uint32_t>>);
static_assert(std::is_trivially_copyable_v<BigEndianValue<std::uint64_t>>);

} // namespace gbx::foundation
