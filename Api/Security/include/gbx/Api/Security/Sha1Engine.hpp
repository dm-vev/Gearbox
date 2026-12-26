/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — System API (World1)
 * Module: GbxApiSecurity
 * File:   Sha1Engine.hpp
 *
 * Compact freestanding RFC 3174 SHA-1 digest and RFC 2104 HMAC-SHA-1 engine.
 * Provided strictly for RFC 6238 / RFC 4226 2FA TOTP/HOTP interoperability;
 * never use SHA-1 for signatures, certificates, or password storage.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Scrubs internal state and key pads via `secure_zero_bytes()` on Finalize/Wipe.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::security
{

/// @brief Streaming RFC 3174 SHA-1 and RFC 2104 HMAC-SHA-1 engine for RFC 6238 TOTP.
class Sha1Engine
{
public:
    static constexpr std::size_t kBlockBytes = 64U;
    static constexpr std::size_t kDigestBytes = 20U;
    using Sha1Digest = std::array<std::uint8_t, kDigestBytes>;

    Sha1Engine() noexcept { Reset(); }
    ~Sha1Engine() noexcept { Wipe(); }

    Sha1Engine(const Sha1Engine&) = delete;
    Sha1Engine& operator=(const Sha1Engine&) = delete;
    Sha1Engine(Sha1Engine&&) = delete;
    Sha1Engine& operator=(Sha1Engine&&) = delete;

    /// @brief Resets hash state to the RFC 3174 initialization vector.
    void Reset() noexcept;

    /// @brief Absorbs arbitrary input bytes into the streaming digest.
    void Update(std::span<const std::uint8_t> data) noexcept;

    /// @brief Pads, outputs the 20-byte SHA-1 digest, and zeroizes internal state.
    void Finalize(std::span<std::uint8_t, kDigestBytes> outDigest) noexcept;

    /// @brief Zeroizes all internal hash state and staging buffer bytes.
    void Wipe() noexcept;

    /// @brief One-shot RFC 3174 SHA-1 digest helper.
    [[nodiscard]] static Sha1Digest Compute(std::span<const std::uint8_t> message) noexcept;

    /// @brief One-shot RFC 2104 HMAC-SHA-1 authentication code helper.
    [[nodiscard]] static foundation::Expected<Sha1Digest>
    ComputeHmac(std::span<const std::uint8_t> key, std::span<const std::uint8_t> message) noexcept;

    /// @brief Constant-time verification of a 20-byte HMAC-SHA-1 tag.
    [[nodiscard]] static bool
    VerifyHmacConstantTime(std::span<const std::uint8_t> key, std::span<const std::uint8_t> message,
                           std::span<const std::uint8_t> expectedTag) noexcept;

private:
    /// @brief Executes one 80-round SHA-1 compression step on a 64-byte block.
    void CompressBlock(const std::uint8_t block[kBlockBytes]) noexcept;

    std::array<std::uint32_t, 5U> m_state{};
    std::array<std::uint8_t, kBlockBytes> m_buffer{};
    std::uint64_t m_totalBytes{0ULL};
    std::size_t m_bufferLen{0U};
};

} // namespace gbx::api::security
