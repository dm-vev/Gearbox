/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   Sha256Engine.hpp
 *
 * FIPS 180-4 SHA-256 streaming and one-shot hash engine with optional hardware
 * block offload, zero heap allocation, and automatic state scrubbing.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Status.hpp"

namespace gbx::api::security
{

/// @brief FIPS 180-4 SHA-256 streaming and one-shot hash engine.
/// Zero dynamic allocation; scrubs internal block buffer and hash state on Finalize/Wipe/destroy.
class Sha256Engine
{
public:
    static constexpr std::size_t kBlockBytes = 64U;
    static constexpr std::size_t kDigestBytes = 32U;
    static constexpr std::size_t kStateWords = 8U;

    using Sha256Digest = std::array<std::uint8_t, kDigestBytes>;

    Sha256Engine() noexcept;
    ~Sha256Engine() noexcept;

    Sha256Engine(const Sha256Engine&) = delete;
    Sha256Engine& operator=(const Sha256Engine&) = delete;
    Sha256Engine(Sha256Engine&&) = delete;
    Sha256Engine& operator=(Sha256Engine&&) = delete;

    void Reset() noexcept;
    void Update(std::span<const std::uint8_t> data) noexcept;
    void Finalize(std::span<std::uint8_t, kDigestBytes> outDigest) noexcept;
    [[nodiscard]] Sha256Digest Finalize() noexcept;
    void Wipe() noexcept;

    [[nodiscard]] static Sha256Digest Compute(std::span<const std::uint8_t> data) noexcept;
    [[nodiscard]] static foundation::Status ComputeInto(std::span<const std::uint8_t> data,
                                                        std::span<std::uint8_t> outDigest) noexcept;

private:
    static void CompressBlock(std::array<std::uint32_t, kStateWords>& state,
                              const std::uint8_t* block) noexcept;

    std::array<std::uint32_t, kStateWords> m_state{};
    std::array<std::uint8_t, kBlockBytes> m_block{};
    std::uint64_t m_bitCount{0ULL};
    std::size_t m_blockLen{0U};
};

} // namespace gbx::api::security
