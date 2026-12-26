/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiCompanion
 * File:   CborMiniCodec.cpp
 *
 * Minimal zero-heap RFC 8949 CBOR codec implementation. Uses sticky error
 * propagation in CborWriter and bounded recursion depth in CborReader::SkipValue.
 */

#include "gbx/Api/Companion/CborMiniCodec.hpp"

#include <cstring>
#include <limits>

namespace gbx::api::companion
{
namespace
{

using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;
using foundation::unexpected;

constexpr std::uint8_t kSimpleFalse = 0xF4U;
constexpr std::uint8_t kSimpleTrue = 0xF5U;
constexpr std::uint8_t kSimpleNull = 0xF6U;
constexpr std::uint64_t kMaxInt64 =
    static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());

[[nodiscard]] constexpr Status Malformed() noexcept
{
    return Status{StatusCode::MalformedPayload};
}

[[nodiscard]] constexpr std::size_t ArgWidth(std::uint8_t addInfo) noexcept
{
    return (addInfo >= 24U && addInfo <= 27U) ? (std::size_t{1U} << (addInfo - 24U)) : 0U;
}

} // namespace

CborWriter::CborWriter(std::span<std::uint8_t> destination) noexcept
    : m_destination(destination)
{
}

Status CborWriter::WriteRawByte(std::uint8_t byte) noexcept
{
    if (!m_status.is_ok() || m_offset >= m_destination.size())
    {
        return !m_status.is_ok() ? m_status : (m_status = StatusCode::BufferTooSmall);
    }
    m_destination[m_offset++] = byte;
    return Status::ok();
}

Status CborWriter::WriteRawBytes(std::span<const std::uint8_t> data) noexcept
{
    if (!m_status.is_ok() || data.size() > (m_destination.size() - m_offset))
    {
        return !m_status.is_ok() ? m_status : (m_status = StatusCode::BufferTooSmall);
    }
    if (!data.empty())
    {
        std::memcpy(m_destination.data() + m_offset, data.data(), data.size());
        m_offset += data.size();
    }
    return Status::ok();
}

Status CborWriter::WriteHead(CborMajorType major, std::uint64_t argument) noexcept
{
    // Emit the shortest deterministic big-endian argument encoding per RFC 8949 §4.2.1.
    const auto pfx = static_cast<std::uint8_t>(static_cast<std::uint8_t>(major) << 5U);
    if (argument < 24ULL)
    {
        return WriteRawByte(static_cast<std::uint8_t>(pfx | argument));
    }
    const std::uint8_t ai = (argument <= 0xFFULL)         ? 24U
                            : (argument <= 0xFFFFULL)     ? 25U
                            : (argument <= 0xFFFFFFFFULL) ? 26U
                                                          : 27U;
    Status st = WriteRawByte(static_cast<std::uint8_t>(pfx | ai));
    for (std::size_t i = ArgWidth(ai); st.is_ok() && i > 0U; --i)
    {
        st = WriteRawByte(static_cast<std::uint8_t>((argument >> ((i - 1U) * 8U)) & 0xFFULL));
    }
    return st;
}

Status CborWriter::WriteNegInt(std::int64_t value) noexcept
{
    return (value >= 0)
               ? (m_status = StatusCode::InvalidArgument)
               : WriteHead(CborMajorType::Negative, static_cast<std::uint64_t>(-(value + 1)));
}

Status CborWriter::WriteBytes(std::span<const std::uint8_t> value) noexcept
{
    const Status st = WriteHead(CborMajorType::ByteString, value.size());
    return st.is_ok() ? WriteRawBytes(value) : st;
}

Status CborWriter::WriteText(std::string_view value) noexcept
{
    const Status st = WriteHead(CborMajorType::TextString, value.size());
    return st.is_ok()
               ? WriteRawBytes({reinterpret_cast<const std::uint8_t*>(value.data()), value.size()})
               : st;
}

CborReader::CborReader(std::span<const std::uint8_t> source) noexcept
    : m_source(source)
{
}

Expected<std::uint8_t> CborReader::PeekByte() const noexcept
{
    if (IsAtEnd())
    {
        return unexpected(Malformed());
    }
    return m_source[m_offset];
}

Expected<CborMajorType> CborReader::PeekMajor() const noexcept
{
    const auto b = PeekByte();
    const auto raw = static_cast<std::uint8_t>(b.value_or(0xFFU) >> 5U);
    if (!b.has_value() || (raw > 5U && raw != 7U))
    {
        return unexpected(b.has_value() ? Malformed() : b.error());
    }
    return static_cast<CborMajorType>(raw);
}

Expected<std::span<const std::uint8_t>> CborReader::SliceBytes(std::size_t count) noexcept
{
    if (count > Remaining())
    {
        return unexpected(Malformed());
    }
    const auto slice = m_source.subspan(m_offset, count);
    m_offset += count;
    return slice;
}

Expected<std::uint64_t> CborReader::ReadArgument(std::uint8_t addInfo) noexcept
{
    if (addInfo < 24U)
    {
        return static_cast<std::uint64_t>(addInfo);
    }
    const std::size_t width = ArgWidth(addInfo);
    const auto bytes = (width == 0U)
                           ? Expected<std::span<const std::uint8_t>>{unexpected(Malformed())}
                           : SliceBytes(width);
    if (!bytes.has_value())
    {
        return unexpected(bytes.error());
    }
    std::uint64_t val = 0ULL;
    for (const std::uint8_t b : bytes.value())
    {
        val = (val << 8U) | b;
    }
    return val;
}

Expected<std::uint64_t> CborReader::ReadHead(CborMajorType expectedMajor) noexcept
{
    const auto first = SliceBytes(1U);
    if (!first.has_value() || (first.value()[0] >> 5U) != static_cast<std::uint8_t>(expectedMajor))
    {
        return unexpected(first.has_value() ? Malformed() : first.error());
    }
    return ReadArgument(static_cast<std::uint8_t>(first.value()[0] & 0x1FU));
}

Expected<std::int64_t> CborReader::ReadNegInt() noexcept
{
    const auto arg = ReadHead(CborMajorType::Negative);
    if (!arg.has_value() || arg.value() > kMaxInt64)
    {
        return unexpected(arg.has_value() ? Status{StatusCode::OutOfRange} : arg.error());
    }
    return -1 - static_cast<std::int64_t>(arg.value());
}

Expected<std::int64_t> CborReader::ReadInt() noexcept
{
    const auto major = PeekMajor();
    if (!major.has_value())
    {
        return unexpected(major.error());
    }
    if (major.value() == CborMajorType::Negative)
    {
        return ReadNegInt();
    }
    const auto u = ReadUInt();
    if (!u.has_value() || u.value() > kMaxInt64)
    {
        return unexpected(u.has_value() ? Status{StatusCode::OutOfRange} : u.error());
    }
    return static_cast<std::int64_t>(u.value());
}

Expected<std::span<const std::uint8_t>>
CborReader::ReadPrefixedSlice(CborMajorType expectedMajor) noexcept
{
    const auto len = ReadHead(expectedMajor);
    if (!len.has_value() || len.value() > Remaining())
    {
        return unexpected(len.has_value() ? Malformed() : len.error());
    }
    return SliceBytes(static_cast<std::size_t>(len.value()));
}

Expected<std::string_view> CborReader::ReadText() noexcept
{
    const auto s = ReadPrefixedSlice(CborMajorType::TextString);
    return s.has_value() ? Expected<std::string_view>{std::string_view{
                               reinterpret_cast<const char*>(s.value().data()), s.value().size()}}
                         : Expected<std::string_view>{unexpected(s.error())};
}

Expected<std::size_t> CborReader::ReadContainerHeader(CborMajorType expectedMajor,
                                                      std::size_t itemWeight) noexcept
{
    // Guard against forged huge counts using remaining bytes (1 byte/item for array, 2 for map).
    const auto n = ReadHead(expectedMajor);
    if (!n.has_value() || n.value() > (Remaining() / itemWeight))
    {
        return unexpected(n.has_value() ? Malformed() : n.error());
    }
    return static_cast<std::size_t>(n.value());
}

Expected<bool> CborReader::ReadBool() noexcept
{
    const auto b = SliceBytes(1U);
    if (!b.has_value() || (b.value()[0] != kSimpleTrue && b.value()[0] != kSimpleFalse))
    {
        return unexpected(b.has_value() ? Malformed() : b.error());
    }
    return b.value()[0] == kSimpleTrue;
}

Status CborReader::ReadNull() noexcept
{
    const auto b = SliceBytes(1U);
    return !b.has_value() ? b.error() : (b.value()[0] == kSimpleNull ? Status::ok() : Malformed());
}

Status CborReader::SkipValue(std::uint8_t maxDepth) noexcept
{
    const auto major = PeekMajor();
    if (!major.has_value())
    {
        return major.error();
    }
    switch (major.value())
    {
    case CborMajorType::Unsigned:
        return ReadUInt().has_value() ? Status::ok() : Malformed();
    case CborMajorType::Negative:
        return ReadHead(CborMajorType::Negative).has_value() ? Status::ok() : Malformed();
    case CborMajorType::ByteString:
        return ReadBytes().has_value() ? Status::ok() : Malformed();
    case CborMajorType::TextString:
        return ReadText().has_value() ? Status::ok() : Malformed();
    case CborMajorType::Simple:
        return (PeekByte().value_or(0U) == kSimpleNull)
                   ? ReadNull()
                   : (ReadBool().has_value() ? Status::ok() : Malformed());
    case CborMajorType::Array:
    case CborMajorType::Map:
    {
        if (maxDepth == 0U)
        {
            return StatusCode::OutOfRange;
        }
        const bool isMap = major.value() == CborMajorType::Map;
        const auto count = isMap ? ReadMapHeader() : ReadArrayHeader();
        if (!count.has_value())
        {
            return count.error();
        }
        for (std::size_t i = 0U; i < (isMap ? count.value() * 2U : count.value()); ++i)
        {
            if (const Status st = SkipValue(static_cast<std::uint8_t>(maxDepth - 1U)); !st.is_ok())
            {
                return st;
            }
        }
        return Status::ok();
    }
    }
    return Malformed();
}

} // namespace gbx::api::companion
