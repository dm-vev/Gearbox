/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   BinaryReader.hpp
 *
 * Bounds-checked little-endian binary decoder over a non-owning caller buffer.
 * Shared across bootloader metadata, checkpoints, IPC frames, and storage codecs.
 *
 * Invariants:
 *   - Every read checks remaining capacity before advancing `m_offset`.
 *   - Zero dynamic allocation; returned spans/views alias the input buffer.
 *
 * Concurrency:
 *   - Single-owner cursor value type; no shared mutable state.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::foundation
{

/// @brief Bounds-checked little-endian binary reader over a caller-owned byte buffer.
class BinaryReader
{
public:
    /// @brief Constructs a reader positioned at byte offset 0 of `buffer`.
    explicit BinaryReader(std::span<const std::uint8_t> buffer) noexcept;

    /// @brief Reads an unsigned 8-bit integer and advances the cursor by 1 byte.
    [[nodiscard]] Expected<std::uint8_t> ReadU8() noexcept;

    /// @brief Reads a little-endian unsigned 16-bit integer.
    [[nodiscard]] Expected<std::uint16_t> ReadU16() noexcept;

    /// @brief Reads a little-endian unsigned 32-bit integer.
    [[nodiscard]] Expected<std::uint32_t> ReadU32() noexcept;

    /// @brief Reads a little-endian unsigned 64-bit integer.
    [[nodiscard]] Expected<std::uint64_t> ReadU64() noexcept;

    /// @brief Copies exactly `destination.size()` bytes out of the buffer.
    [[nodiscard]] Status ReadBytes(std::span<std::uint8_t> destination) noexcept;

    /// @brief Returns a zero-copy sub-span of `count` bytes and advances offset.
    [[nodiscard]] Expected<std::span<const std::uint8_t>> SliceBytes(std::size_t count) noexcept;

    /// @brief Reads a u16/u32 length-prefixed UTF-8 string view aliasing the buffer.
    [[nodiscard]] Expected<std::string_view> ReadLengthPrefixedString() noexcept;

    /// @brief Returns total bytes consumed so far.
    [[nodiscard]] std::size_t BytesRead() const noexcept;

    /// @brief Returns unread byte count remaining in `m_buffer`.
    [[nodiscard]] std::size_t RemainingBytes() const noexcept;

    /// @brief Returns true when `m_offset == m_buffer.size()`.
    [[nodiscard]] bool IsAtEnd() const noexcept;

private:
    /// @brief Overflow-safe check that at least `count` unread bytes remain.
    [[nodiscard]] bool HasBytes(std::size_t count) const noexcept;

    std::span<const std::uint8_t> m_buffer{}; ///< Non-owning input byte span.
    std::size_t m_offset{0U};                 ///< Current read cursor offset.
};

} // namespace gbx::foundation
