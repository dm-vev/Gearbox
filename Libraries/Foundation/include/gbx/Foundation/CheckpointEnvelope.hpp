/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   CheckpointEnvelope.hpp
 *
 * Reusable 16-byte magic/version/length/CRC-32 binary envelope for safe
 * suspend/resume checkpoints and persisted state blobs across OS services/apps.
 *
 * Invariants:
 *   - Fixed 16-byte little-endian header precedes opaque payload bytes.
 *   - `Verify()` validates magic, schema version, length bounds, and CRC-32
 *     before returning a zero-copy span aliasing `envelopeBytes`.
 *   - Zero dynamic allocation; reentrant and ISR-safe.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::foundation
{

/// @brief Decoded 16-byte header framing a CRC-32-sealed checkpoint payload.
struct CheckpointHeader
{
    /// Encoded wire size of the header in bytes (`4 * sizeof(uint32_t)`).
    static constexpr std::size_t kEncodedBytes = 16U;

    std::uint32_t magic{0U};         ///< Caller-defined 4-byte format tag.
    std::uint32_t schemaVersion{0U}; ///< Monotonic payload schema version.
    std::uint32_t payloadBytes{0U};  ///< Exact byte length of trailing payload.
    std::uint32_t payloadCrc32{0U};  ///< IEEE CRC-32 over trailing payload bytes.
};

/// @brief CRC-32 sealed suspend/resume binary envelope helper.
class CheckpointEnvelope
{
public:
    /// @brief Encodes the 16-byte header and copies `payload` into `destination`.
    /// @return Total encoded byte count (`16 + payload.size()`), or error status.
    [[nodiscard]] static Expected<std::size_t> Seal(std::uint32_t magic,
                                                    std::uint32_t schemaVersion,
                                                    std::span<const std::uint8_t> payload,
                                                    std::span<std::uint8_t> destination) noexcept;

    /// @brief Validates magic, schema version, exact size, and payload CRC-32.
    /// @param outHeader Optional pointer receiving the decoded header metadata.
    /// @return Zero-copy span of verified payload bytes aliasing `envelopeBytes`.
    [[nodiscard]] static Expected<std::span<const std::uint8_t>>
    Verify(std::uint32_t expectedMagic, std::uint32_t expectedSchemaVersion,
           std::span<const std::uint8_t> envelopeBytes,
           CheckpointHeader* outHeader = nullptr) noexcept;
};

} // namespace gbx::foundation
