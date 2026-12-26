/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   BinaryWriter.cpp
 *
 * Implementation of bounds-checked little-endian binary encoding with sticky
 * error propagation across chained write calls.
 */

#include "gbx/Foundation/BinaryWriter.hpp"

#include <cstring>

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::foundation
{

BinaryWriter::BinaryWriter(std::span<std::uint8_t> buffer) noexcept
    : m_buffer(buffer)
{
}

Status BinaryWriter::Reserve(std::size_t count) noexcept
{
    if (!m_status.is_ok())
    {
        return m_status;
    }
    if (count > (m_buffer.size() - m_offset))
    {
        m_status = StatusCode::BufferTooSmall;
        return m_status;
    }
    return Status::ok();
}

Status BinaryWriter::WriteU8(std::uint8_t value) noexcept
{
    const Status st = Reserve(1U);
    if (!st.is_ok())
    {
        return st;
    }
    m_buffer[m_offset] = value;
    m_offset += 1U;
    return Status::ok();
}

Status BinaryWriter::WriteU16(std::uint16_t value) noexcept
{
    const Status st = Reserve(2U);
    if (!st.is_ok())
    {
        return st;
    }
    write_little_endian_u16(m_buffer.data() + m_offset, value);
    m_offset += 2U;
    return Status::ok();
}

Status BinaryWriter::WriteU32(std::uint32_t value) noexcept
{
    const Status st = Reserve(4U);
    if (!st.is_ok())
    {
        return st;
    }
    write_little_endian_u32(m_buffer.data() + m_offset, value);
    m_offset += 4U;
    return Status::ok();
}

Status BinaryWriter::WriteU64(std::uint64_t value) noexcept
{
    const Status st = Reserve(8U);
    if (!st.is_ok())
    {
        return st;
    }
    write_little_endian_u64(m_buffer.data() + m_offset, value);
    m_offset += 8U;
    return Status::ok();
}

Status BinaryWriter::WriteBytes(std::span<const std::uint8_t> bytes) noexcept
{
    const Status st = Reserve(bytes.size());
    if (!st.is_ok())
    {
        return st;
    }
    if (!bytes.empty())
    {
        std::memcpy(m_buffer.data() + m_offset, bytes.data(), bytes.size());
        m_offset += bytes.size();
    }
    return Status::ok();
}

Status BinaryWriter::WriteLengthPrefixedString(std::string_view text) noexcept
{
    if (text.size() > 0xFFFFU)
    {
        if (m_status.is_ok())
        {
            m_status = StatusCode::OutOfRange;
        }
        return m_status;
    }
    if (const Status st = WriteU16(static_cast<std::uint16_t>(text.size())); !st.is_ok())
    {
        return st;
    }
    if (text.empty())
    {
        return Status::ok();
    }
    const auto bytes = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
    return WriteBytes(bytes);
}

std::size_t BinaryWriter::BytesWritten() const noexcept
{
    return m_offset;
}

std::size_t BinaryWriter::RemainingBytes() const noexcept
{
    return m_buffer.size() - m_offset;
}

Status BinaryWriter::GetStatus() const noexcept
{
    return m_status;
}

std::span<const std::uint8_t> BinaryWriter::WrittenSpan() const noexcept
{
    return m_buffer.subspan(0U, m_offset);
}

} // namespace gbx::foundation
