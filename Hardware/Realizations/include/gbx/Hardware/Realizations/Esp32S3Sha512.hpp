/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3Sha512.hpp
 *
 * Freestanding FIPS 180-4 SHA-512 streaming hash primitive.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Status.hpp"

namespace gbx::hardware::realizations
{

// FIPS 180-4 SHA-512 freestanding one-shot and scatter-gather digest engine.
class Esp32S3Sha512
{
public:
    static constexpr std::size_t kDigestBytes = 64U;
    static constexpr std::size_t kBlockBytes = 128U;

    [[nodiscard]] static foundation::Status
    Digest(std::span<const std::uint8_t> message,
           std::span<std::uint8_t, kDigestBytes> outDigest) noexcept;

    [[nodiscard]] static foundation::Status
    DigestParts(std::span<const std::span<const std::uint8_t>> parts,
                std::span<std::uint8_t, kDigestBytes> outDigest) noexcept;
};

} // namespace gbx::hardware::realizations
