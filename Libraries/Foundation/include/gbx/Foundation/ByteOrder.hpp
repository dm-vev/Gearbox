/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   ByteOrder.hpp
 *
 * Constexpr alignment helpers, unaligned-safe little-/big-endian integer codecs,
 * byte-swap utilities, and IEEE CRC-32 calculation. Zero heap, pure freestanding,
 * thread- and ISR-safe.
 */

#pragma once

#include <cstddef>
#include <cstdint>

namespace gbx::foundation
{

/// @brief Returns true if `value` is a nonzero power of two.
[[nodiscard]] constexpr bool is_power_of_two(std::size_t value) noexcept
{
    return value != 0 && ((value & (value - 1)) == 0);
}

[[nodiscard]] constexpr std::size_t align_up(std::size_t value, std::size_t alignment) noexcept
{
    return (value + (alignment - 1)) & ~(alignment - 1);
}

[[nodiscard]] constexpr std::size_t align_down(std::size_t value, std::size_t alignment) noexcept
{
    return value & ~(alignment - 1);
}

[[nodiscard]] constexpr bool is_aligned(std::size_t value, std::size_t alignment) noexcept
{
    return (value & (alignment - 1)) == 0;
}

[[nodiscard]] constexpr std::uint16_t read_little_endian_u16(const std::uint8_t* src) noexcept
{
    return static_cast<std::uint16_t>(static_cast<std::uint16_t>(src[0]) |
                                      (static_cast<std::uint16_t>(src[1]) << 8U));
}

[[nodiscard]] constexpr std::uint32_t read_little_endian_u32(const std::uint8_t* src) noexcept
{
    return static_cast<std::uint32_t>(src[0]) | (static_cast<std::uint32_t>(src[1]) << 8U) |
           (static_cast<std::uint32_t>(src[2]) << 16U) |
           (static_cast<std::uint32_t>(src[3]) << 24U);
}

[[nodiscard]] constexpr std::uint64_t read_little_endian_u64(const std::uint8_t* src) noexcept
{
    return static_cast<std::uint64_t>(read_little_endian_u32(src)) |
           (static_cast<std::uint64_t>(read_little_endian_u32(src + 4)) << 32U);
}

constexpr void write_little_endian_u16(std::uint8_t* dst, std::uint16_t val) noexcept
{
    dst[0] = static_cast<std::uint8_t>(val & 0xFFU);
    dst[1] = static_cast<std::uint8_t>((val >> 8U) & 0xFFU);
}

constexpr void write_little_endian_u32(std::uint8_t* dst, std::uint32_t val) noexcept
{
    dst[0] = static_cast<std::uint8_t>(val & 0xFFU);
    dst[1] = static_cast<std::uint8_t>((val >> 8U) & 0xFFU);
    dst[2] = static_cast<std::uint8_t>((val >> 16U) & 0xFFU);
    dst[3] = static_cast<std::uint8_t>((val >> 24U) & 0xFFU);
}

constexpr void write_little_endian_u64(std::uint8_t* dst, std::uint64_t val) noexcept
{
    write_little_endian_u32(dst, static_cast<std::uint32_t>(val & 0xFFFFFFFFULL));
    write_little_endian_u32(dst + 4, static_cast<std::uint32_t>((val >> 32U) & 0xFFFFFFFFULL));
}

[[nodiscard]] constexpr std::uint16_t byte_swap_u16(std::uint16_t val) noexcept
{
    return static_cast<std::uint16_t>((val >> 8U) | (val << 8U));
}

[[nodiscard]] constexpr std::uint32_t byte_swap_u32(std::uint32_t val) noexcept
{
    return ((val & 0x000000FFU) << 24U) | ((val & 0x0000FF00U) << 8U) |
           ((val & 0x00FF0000U) >> 8U) | ((val & 0xFF000000U) >> 24U);
}

[[nodiscard]] constexpr std::uint64_t byte_swap_u64(std::uint64_t val) noexcept
{
    return (static_cast<std::uint64_t>(byte_swap_u32(static_cast<std::uint32_t>(val))) << 32U) |
           static_cast<std::uint64_t>(byte_swap_u32(static_cast<std::uint32_t>(val >> 32U)));
}

[[nodiscard]] constexpr std::uint16_t read_big_endian_u16(const std::uint8_t* src) noexcept
{
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(src[0]) << 8U) |
                                      static_cast<std::uint16_t>(src[1]));
}

[[nodiscard]] constexpr std::uint32_t read_big_endian_u32(const std::uint8_t* src) noexcept
{
    return (static_cast<std::uint32_t>(src[0]) << 24U) |
           (static_cast<std::uint32_t>(src[1]) << 16U) |
           (static_cast<std::uint32_t>(src[2]) << 8U) | static_cast<std::uint32_t>(src[3]);
}

[[nodiscard]] constexpr std::uint64_t read_big_endian_u64(const std::uint8_t* src) noexcept
{
    return (static_cast<std::uint64_t>(read_big_endian_u32(src)) << 32U) |
           static_cast<std::uint64_t>(read_big_endian_u32(src + 4));
}

constexpr void write_big_endian_u16(std::uint8_t* dst, std::uint16_t val) noexcept
{
    dst[0] = static_cast<std::uint8_t>((val >> 8U) & 0xFFU);
    dst[1] = static_cast<std::uint8_t>(val & 0xFFU);
}

constexpr void write_big_endian_u32(std::uint8_t* dst, std::uint32_t val) noexcept
{
    dst[0] = static_cast<std::uint8_t>((val >> 24U) & 0xFFU);
    dst[1] = static_cast<std::uint8_t>((val >> 16U) & 0xFFU);
    dst[2] = static_cast<std::uint8_t>((val >> 8U) & 0xFFU);
    dst[3] = static_cast<std::uint8_t>(val & 0xFFU);
}

constexpr void write_big_endian_u64(std::uint8_t* dst, std::uint64_t val) noexcept
{
    write_big_endian_u32(dst, static_cast<std::uint32_t>((val >> 32U) & 0xFFFFFFFFULL));
    write_big_endian_u32(dst + 4, static_cast<std::uint32_t>(val & 0xFFFFFFFFULL));
}

/// @brief Computes IEEE 802.3 CRC-32 over `[data, data + length)`.
[[nodiscard]] constexpr std::uint32_t crc32_ieee(const std::uint8_t* data, std::size_t length,
                                                 std::uint32_t initial = 0xFFFFFFFFU) noexcept
{
    std::uint32_t crc = initial;
    for (std::size_t i = 0; i < length; ++i)
    {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit)
        {
            const std::uint32_t mask = 0U - (crc & 1U);
            crc = (crc >> 1U) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

} // namespace gbx::foundation
