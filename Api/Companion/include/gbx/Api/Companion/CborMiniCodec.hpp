/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiCompanion
 * File:   CborMiniCodec.hpp
 *
 * Zero-heap RFC 8949 deterministic CBOR reader/writer matching the companion
 * bridge wire format. Bounds-checks all lengths, container counts, and
 * recursion depth before returning slices into the caller's buffer.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::companion
{

/// @brief Supported RFC 8949 CBOR major types (tag type 6 is intentionally omitted).
enum class CborMajorType : std::uint8_t
{
    Unsigned = 0U,   ///< Unsigned integer (0..2^64-1).
    Negative = 1U,   ///< Negative integer (-1..-2^64).
    ByteString = 2U, ///< Raw byte string.
    TextString = 3U, ///< UTF-8 text string.
    Array = 4U,      ///< Definite-length array.
    Map = 5U,        ///< Definite-length key/value map.
    Simple = 7U,     ///< Simple values (bool, null).
};

/// @brief Zero-heap RFC 8949 deterministic CBOR encoder matching CompanionBridge/cbor_codec.py.
class CborWriter
{
public:
    explicit CborWriter(std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] foundation::Status WriteUInt(std::uint64_t value) noexcept
    {
        return WriteHead(CborMajorType::Unsigned, value);
    }
    [[nodiscard]] foundation::Status WriteNegInt(std::int64_t value) noexcept;
    [[nodiscard]] foundation::Status WriteInt(std::int64_t value) noexcept
    {
        return value >= 0 ? WriteUInt(static_cast<std::uint64_t>(value)) : WriteNegInt(value);
    }
    [[nodiscard]] foundation::Status WriteBytes(std::span<const std::uint8_t> value) noexcept;
    [[nodiscard]] foundation::Status WriteText(std::string_view value) noexcept;
    [[nodiscard]] foundation::Status WriteArrayHeader(std::size_t count) noexcept
    {
        return WriteHead(CborMajorType::Array, count);
    }
    [[nodiscard]] foundation::Status WriteMapHeader(std::size_t pairCount) noexcept
    {
        return WriteHead(CborMajorType::Map, pairCount);
    }
    [[nodiscard]] foundation::Status WriteBool(bool value) noexcept
    {
        return WriteRawByte(value ? 0xF5U : 0xF4U);
    }
    [[nodiscard]] foundation::Status WriteNull() noexcept { return WriteRawByte(0xF6U); }

    [[nodiscard]] std::span<const std::uint8_t> WrittenSpan() const noexcept
    {
        return m_destination.subspan(0U, m_offset);
    }
    [[nodiscard]] std::size_t BytesWritten() const noexcept { return m_offset; }
    [[nodiscard]] foundation::Status GetStatus() const noexcept { return m_status; }

private:
    [[nodiscard]] foundation::Status WriteHead(CborMajorType major,
                                               std::uint64_t argument) noexcept;
    [[nodiscard]] foundation::Status WriteRawByte(std::uint8_t byte) noexcept;
    [[nodiscard]] foundation::Status WriteRawBytes(std::span<const std::uint8_t> data) noexcept;

    std::span<std::uint8_t> m_destination{};
    std::size_t m_offset{0U};
    foundation::Status m_status{foundation::Status::ok()};
};

/// @brief Zero-heap RFC 8949 CBOR decoder matching CompanionBridge/cbor_codec.py.
class CborReader
{
public:
    static constexpr std::uint8_t kDefaultMaxDepth = 16U;

    explicit CborReader(std::span<const std::uint8_t> source) noexcept;

    [[nodiscard]] foundation::Expected<CborMajorType> PeekMajor() const noexcept;
    [[nodiscard]] foundation::Expected<std::uint8_t> PeekByte() const noexcept;
    [[nodiscard]] foundation::Expected<std::uint64_t> ReadUInt() noexcept
    {
        return ReadHead(CborMajorType::Unsigned);
    }
    [[nodiscard]] foundation::Expected<std::int64_t> ReadNegInt() noexcept;
    [[nodiscard]] foundation::Expected<std::int64_t> ReadInt() noexcept;
    [[nodiscard]] foundation::Expected<std::span<const std::uint8_t>> ReadBytes() noexcept
    {
        return ReadPrefixedSlice(CborMajorType::ByteString);
    }
    [[nodiscard]] foundation::Expected<std::string_view> ReadText() noexcept;
    [[nodiscard]] foundation::Expected<std::size_t> ReadArrayHeader() noexcept
    {
        return ReadContainerHeader(CborMajorType::Array, 1U);
    }
    [[nodiscard]] foundation::Expected<std::size_t> ReadMapHeader() noexcept
    {
        return ReadContainerHeader(CborMajorType::Map, 2U);
    }
    [[nodiscard]] foundation::Expected<bool> ReadBool() noexcept;
    [[nodiscard]] foundation::Status ReadNull() noexcept;
    [[nodiscard]] foundation::Status SkipValue(std::uint8_t maxDepth = kDefaultMaxDepth) noexcept;

    [[nodiscard]] bool IsAtEnd() const noexcept { return m_offset >= m_source.size(); }
    [[nodiscard]] std::size_t Remaining() const noexcept { return m_source.size() - m_offset; }
    [[nodiscard]] std::size_t Position() const noexcept { return m_offset; }

private:
    [[nodiscard]] foundation::Expected<std::uint64_t>
    ReadHead(CborMajorType expectedMajor) noexcept;
    [[nodiscard]] foundation::Expected<std::uint64_t> ReadArgument(std::uint8_t addInfo) noexcept;
    [[nodiscard]] foundation::Expected<std::span<const std::uint8_t>>
    SliceBytes(std::size_t count) noexcept;
    [[nodiscard]] foundation::Expected<std::span<const std::uint8_t>>
    ReadPrefixedSlice(CborMajorType expectedMajor) noexcept;
    [[nodiscard]] foundation::Expected<std::size_t>
    ReadContainerHeader(CborMajorType expectedMajor, std::size_t itemWeight) noexcept;

    std::span<const std::uint8_t> m_source{};
    std::size_t m_offset{0U};
};

} // namespace gbx::api::companion
