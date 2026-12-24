#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Status.hpp"

namespace gbx::foundation
{

// Bounds-checked little-endian binary writer over a caller-owned byte buffer.
// Records the first error in sticky status; subsequent writes become safe no-ops.
class BinaryWriter
{
public:
    explicit BinaryWriter(std::span<std::uint8_t> buffer) noexcept;

    [[nodiscard]] Status WriteU8(std::uint8_t value) noexcept;
    [[nodiscard]] Status WriteU16(std::uint16_t value) noexcept;
    [[nodiscard]] Status WriteU32(std::uint32_t value) noexcept;
    [[nodiscard]] Status WriteU64(std::uint64_t value) noexcept;
    [[nodiscard]] Status WriteBytes(std::span<const std::uint8_t> bytes) noexcept;
    [[nodiscard]] Status WriteLengthPrefixedString(std::string_view text) noexcept;

    [[nodiscard]] std::size_t BytesWritten() const noexcept;
    [[nodiscard]] std::size_t RemainingBytes() const noexcept;
    [[nodiscard]] Status GetStatus() const noexcept;
    [[nodiscard]] std::span<const std::uint8_t> WrittenSpan() const noexcept;

private:
    [[nodiscard]] Status Reserve(std::size_t count) noexcept;

    std::span<std::uint8_t> m_buffer{};
    std::size_t m_offset{0U};
    Status m_status{Status::ok()};
};

} // namespace gbx::foundation
