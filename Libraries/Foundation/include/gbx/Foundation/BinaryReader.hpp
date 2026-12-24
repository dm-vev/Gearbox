#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::foundation
{

// Bounds-checked little-endian binary reader over a caller-owned byte buffer.
class BinaryReader
{
public:
    explicit BinaryReader(std::span<const std::uint8_t> buffer) noexcept;

    [[nodiscard]] Expected<std::uint8_t> ReadU8() noexcept;
    [[nodiscard]] Expected<std::uint16_t> ReadU16() noexcept;
    [[nodiscard]] Expected<std::uint32_t> ReadU32() noexcept;
    [[nodiscard]] Expected<std::uint64_t> ReadU64() noexcept;
    [[nodiscard]] Status ReadBytes(std::span<std::uint8_t> destination) noexcept;
    [[nodiscard]] Expected<std::span<const std::uint8_t>> SliceBytes(std::size_t count) noexcept;
    [[nodiscard]] Expected<std::string_view> ReadLengthPrefixedString() noexcept;

    [[nodiscard]] std::size_t BytesRead() const noexcept;
    [[nodiscard]] std::size_t RemainingBytes() const noexcept;
    [[nodiscard]] bool IsAtEnd() const noexcept;

private:
    [[nodiscard]] bool HasBytes(std::size_t count) const noexcept;

    std::span<const std::uint8_t> m_buffer{};
    std::size_t m_offset{0U};
};

} // namespace gbx::foundation
