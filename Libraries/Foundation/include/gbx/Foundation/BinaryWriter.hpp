/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   BinaryWriter.hpp
 *
 * Bounds-checked little-endian binary encoder over a caller-owned byte buffer
 * with sticky error status propagation.
 *
 * Invariants:
 *   - First error latches `m_status`; all subsequent writes become safe no-ops.
 *   - Zero dynamic allocation; writes never exceed `m_buffer.size()`.
 *
 * Concurrency:
 *   - Single-owner cursor value type; no shared mutable state.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Status.hpp"

namespace gbx::foundation
{

/// @brief Bounds-checked little-endian binary writer over a caller-owned byte buffer.
///
/// Records the first error in sticky status; subsequent writes become safe no-ops.
class BinaryWriter
{
public:
    /// @brief Constructs a writer targeting `buffer` starting at byte offset 0.
    explicit BinaryWriter(std::span<std::uint8_t> buffer) noexcept;

    /// @brief Writes an unsigned 8-bit integer.
    [[nodiscard]] Status WriteU8(std::uint8_t value) noexcept;

    /// @brief Writes a little-endian unsigned 16-bit integer.
    [[nodiscard]] Status WriteU16(std::uint16_t value) noexcept;

    /// @brief Writes a little-endian unsigned 32-bit integer.
    [[nodiscard]] Status WriteU32(std::uint32_t value) noexcept;

    /// @brief Writes a little-endian unsigned 64-bit integer.
    [[nodiscard]] Status WriteU64(std::uint64_t value) noexcept;

    /// @brief Appends raw bytes from `bytes`.
    [[nodiscard]] Status WriteBytes(std::span<const std::uint8_t> bytes) noexcept;

    /// @brief Encodes a length-prefixed UTF-8 string.
    [[nodiscard]] Status WriteLengthPrefixedString(std::string_view text) noexcept;

    /// @brief Returns total bytes written so far.
    [[nodiscard]] std::size_t BytesWritten() const noexcept;

    /// @brief Returns remaining writable byte capacity in `m_buffer`.
    [[nodiscard]] std::size_t RemainingBytes() const noexcept;

    /// @brief Returns the sticky status (`Ok` if all writes succeeded).
    [[nodiscard]] Status GetStatus() const noexcept;

    /// @brief Returns a read-only view of the bytes written so far.
    [[nodiscard]] std::span<const std::uint8_t> WrittenSpan() const noexcept;

private:
    /// @brief Verifies sticky status is OK and at least `count` bytes remain.
    [[nodiscard]] Status Reserve(std::size_t count) noexcept;

    std::span<std::uint8_t> m_buffer{}; ///< Non-owning destination byte span.
    std::size_t m_offset{0U};           ///< Current write cursor offset.
    Status m_status{Status::ok()};      ///< Sticky status of first failure.
};

} // namespace gbx::foundation
