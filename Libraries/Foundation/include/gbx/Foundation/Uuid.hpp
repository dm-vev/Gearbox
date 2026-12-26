/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   Uuid.hpp
 *
 * Value-type 128-bit UUID (`Uuid128`) and 256-bit digest (`Sha256Digest`) containers
 * with defaulted constexpr comparisons. Zero heap, trivially copyable, thread-/ISR-safe.
 */

#pragma once

#include <array>
#include <compare>
#include <cstdint>

namespace gbx::foundation
{

/// @brief 128-bit universally unique identifier represented as two 64-bit words.
struct Uuid128
{
    std::uint64_t high{0};
    std::uint64_t low{0};

    [[nodiscard]] constexpr bool is_nil() const noexcept { return high == 0 && low == 0; }
    [[nodiscard]] constexpr auto operator<=>(const Uuid128&) const noexcept = default;
};

/// @brief Fixed 32-byte container holding a SHA-256 message digest.
struct Sha256Digest
{
    std::array<std::uint8_t, 32> bytes{};
    [[nodiscard]] constexpr bool operator==(const Sha256Digest&) const noexcept = default;
};

} // namespace gbx::foundation
