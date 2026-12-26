/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   FlacInternal.hpp
 *
 * Internal bit-reader and subframe decode declarations shared between
 * `FlacDecoder.cpp` and `FlacSubframe.cpp`.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace gbx::environment::audio_mixer_service::flac_detail
{

/// @brief Compact MSB-first bitstream reader with bounds safety.
class FlacBitReader
{
public:
    explicit FlacBitReader(std::span<const std::uint8_t> data) noexcept
        : m_data(data)
    {
    }

    [[nodiscard]] bool ReadBit(std::uint32_t& out) noexcept
    {
        if (m_bytePos >= m_data.size())
            return false;
        out = (m_data[m_bytePos] >> (7U - m_bitPos)) & 1U;
        if (++m_bitPos == 8U)
        {
            m_bitPos = 0U;
            m_bytePos += 1U;
        }
        return true;
    }

    [[nodiscard]] bool ReadUnsigned(std::uint32_t bits, std::uint32_t& out) noexcept
    {
        std::uint32_t v = 0U;
        for (std::uint32_t i = 0U; i < bits; ++i)
        {
            std::uint32_t b = 0U;
            if (!ReadBit(b))
                return false;
            v = (v << 1U) | b;
        }
        out = v;
        return true;
    }

    [[nodiscard]] bool ReadSigned(std::uint32_t bits, std::int32_t& out) noexcept
    {
        if (bits == 0U || bits > 32U)
            return false;
        std::uint32_t u = 0U;
        if (!ReadUnsigned(bits, u))
            return false;
        if (bits < 32U && (u & (1U << (bits - 1U))) != 0U)
        {
            u |= ~((1U << bits) - 1U);
        }
        out = static_cast<std::int32_t>(u);
        return true;
    }

    [[nodiscard]] bool ReadUtf8Number(std::uint64_t& out) noexcept
    {
        std::uint32_t first = 0U;
        if (!ReadUnsigned(8U, first))
            return false;
        if ((first & 0x80U) == 0U)
        {
            out = first;
            return true;
        }
        std::uint32_t extra = 0U;
        std::uint32_t mask = 0x40U;
        while ((first & mask) != 0U && extra < 6U)
        {
            extra += 1U;
            mask >>= 1U;
        }
        std::uint64_t val = first & (mask - 1U);
        for (std::uint32_t i = 0U; i < extra; ++i)
        {
            std::uint32_t c = 0U;
            if (!ReadUnsigned(8U, c) || (c & 0xC0U) != 0x80U)
                return false;
            val = (val << 6U) | (c & 0x3FU);
        }
        out = val;
        return true;
    }

    void AlignToByte() noexcept
    {
        if (m_bitPos != 0U)
        {
            m_bitPos = 0U;
            m_bytePos += 1U;
        }
    }

    [[nodiscard]] std::size_t ByteOffset() const noexcept { return m_bytePos; }

private:
    std::span<const std::uint8_t> m_data{};
    std::size_t m_bytePos{0U};
    std::uint8_t m_bitPos{0U};
};

[[nodiscard]] bool DecodeSubframe(FlacBitReader& br, std::size_t blockSize, std::uint32_t bps,
                                  std::span<std::int32_t> out) noexcept;

} // namespace gbx::environment::audio_mixer_service::flac_detail
