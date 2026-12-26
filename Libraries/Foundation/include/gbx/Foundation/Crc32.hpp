/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   Crc32.hpp
 *
 * Standard IEEE 802.3 CRC-32 checksum utility (reflected polynomial 0xEDB88320)
 * delegating to the canonical freestanding implementation in `ByteOrder.hpp`.
 *
 * Invariants:
 *   - Streaming `Update()` + `Finalize()` matches one-shot `Compute()`.
 *   - Zero heap allocation, zero mutable global state, reentrant and ISR-safe.
 */

#pragma once

#include <cstdint>
#include <span>

namespace gbx::foundation
{

/// @brief Standard IEEE 802.3 CRC-32 helper (polynomial `0xEDB88320`, reflected).
class Crc32
{
public:
    /// Initial CRC-32 seed before feeding input chunks via `Update()`.
    static constexpr std::uint32_t kInitialSeed = 0xFFFFFFFFU;

    /// @brief Folds `data` into an in-progress CRC-32 state.
    [[nodiscard]] static std::uint32_t Update(std::uint32_t state,
                                              std::span<const std::uint8_t> data) noexcept;

    /// @brief Applies the standard final XOR inversion to produce the digest.
    [[nodiscard]] static constexpr std::uint32_t Finalize(std::uint32_t state) noexcept
    {
        return ~state;
    }

    /// @brief Computes a complete IEEE 802.3 CRC-32 over `data` in one call.
    [[nodiscard]] static std::uint32_t Compute(std::span<const std::uint8_t> data) noexcept;
};

} // namespace gbx::foundation
