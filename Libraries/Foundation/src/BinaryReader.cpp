/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   BinaryReader.cpp
 *
 * Implementation of bounds-checked little-endian scalar, byte-span, and
 * length-prefixed string decoding over a caller-owned buffer.
 */

#include "gbx/Foundation/BinaryReader.hpp"

#include <cstring>

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::foundation
{

BinaryReader::BinaryReader(std::span<const std::uint8_t> buffer) noexcept
    : m_buffer(buffer)
{
}

bool BinaryReader::HasBytes(std::size_t count) const noexcept
{
    return count <= (m_buffer.size() - m_offset);
}

Expected<std::uint8_t> BinaryReader::ReadU8() noexcept
{
    if (!HasBytes(1U))
    {
        return unexpected(Status{StatusCode::MalformedPayload});
    }
    const std::uint8_t value = m_buffer[m_offset];
    m_offset += 1U;
    return value;
}

Expected<std::uint16_t> BinaryReader::ReadU16() noexcept
{
    if (!HasBytes(2U))
    {
        return unexpected(Status{StatusCode::MalformedPayload});
    }
    const std::uint16_t value = read_little_endian_u16(m_buffer.data() + m_offset);
    m_offset += 2U;
    return value;
}

Expected<std::uint32_t> BinaryReader::ReadU32() noexcept
{
    if (!HasBytes(4U))
    {
        return unexpected(Status{StatusCode::MalformedPayload});
    }
    const std::uint32_t value = read_little_endian_u32(m_buffer.data() + m_offset);
    m_offset += 4U;
    return value;
}

Expected<std::uint64_t> BinaryReader::ReadU64() noexcept
{
    if (!HasBytes(8U))
    {
        return unexpected(Status{StatusCode::MalformedPayload});
    }
    const std::uint64_t value = read_little_endian_u64(m_buffer.data() + m_offset);
    m_offset += 8U;
    return value;
}

Status BinaryReader::ReadBytes(std::span<std::uint8_t> destination) noexcept
{
    if (!HasBytes(destination.size()))
    {
        return StatusCode::MalformedPayload;
    }
    if (!destination.empty())
    {
        std::memcpy(destination.data(), m_buffer.data() + m_offset, destination.size());
        m_offset += destination.size();
    }
    return Status::ok();
}

Expected<std::span<const std::uint8_t>> BinaryReader::SliceBytes(std::size_t count) noexcept
{
    if (!HasBytes(count))
    {
        return unexpected(Status{StatusCode::MalformedPayload});
    }
    const auto slice = m_buffer.subspan(m_offset, count);
    m_offset += count;
    return slice;
}

Expected<std::string_view> BinaryReader::ReadLengthPrefixedString() noexcept
{
    const auto length = ReadU16();
    if (!length.has_value())
    {
        return unexpected(length.error());
    }
    const auto slice = SliceBytes(length.value());
    if (!slice.has_value())
    {
        return unexpected(slice.error());
    }
    return std::string_view{reinterpret_cast<const char*>(slice.value().data()),
                            slice.value().size()};
}

std::size_t BinaryReader::BytesRead() const noexcept
{
    return m_offset;
}

std::size_t BinaryReader::RemainingBytes() const noexcept
{
    return m_buffer.size() - m_offset;
}

bool BinaryReader::IsAtEnd() const noexcept
{
    return m_offset == m_buffer.size();
}

} // namespace gbx::foundation
