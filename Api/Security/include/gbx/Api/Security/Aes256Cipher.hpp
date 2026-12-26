/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   Aes256Cipher.hpp
 *
 * Software FIPS 197 AES-256 cipher with NIST SP 800-38A CTR and SP 800-38D GCM
 * modes, optional hardware block offload, constant-time tag verification, and
 * key scrubbing on Wipe/destroy.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Status.hpp"

namespace gbx::api::security
{

/// @brief Software FIPS 197 AES-256 with NIST SP 800-38A CTR and SP 800-38D GCM modes.
/// Delegates single-block encryption to an optional hardware backend when registered.
/// GCM decryption verifies tags in constant time before decrypting and zeroes output on failure.
class Aes256Cipher
{
public:
    static constexpr std::size_t kKeyBytes = 32U;
    static constexpr std::size_t kBlockBytes = 16U;
    static constexpr std::size_t kNonceBytes = 12U;
    static constexpr std::size_t kTagBytes = 16U;
    static constexpr std::size_t kRounds = 14U;
    static constexpr std::size_t kRoundKeyWords = 4U * (kRounds + 1U);

    Aes256Cipher() noexcept = default;
    ~Aes256Cipher() noexcept;

    Aes256Cipher(const Aes256Cipher&) = delete;
    Aes256Cipher& operator=(const Aes256Cipher&) = delete;
    Aes256Cipher(Aes256Cipher&&) = delete;
    Aes256Cipher& operator=(Aes256Cipher&&) = delete;

    [[nodiscard]] foundation::Status SetKey(std::span<const std::uint8_t> key) noexcept;
    void Wipe() noexcept;
    [[nodiscard]] bool IsKeyLoaded() const noexcept { return m_keyLoaded; }

    [[nodiscard]] foundation::Status
    EncryptBlock(std::span<const std::uint8_t, kBlockBytes> input,
                 std::span<std::uint8_t, kBlockBytes> output) const noexcept;

    [[nodiscard]] foundation::Status ApplyCtr(std::span<const std::uint8_t> initialCounterBlock,
                                              std::span<const std::uint8_t> input,
                                              std::span<std::uint8_t> output) const noexcept;

    [[nodiscard]] foundation::Status
    SealGcm(std::span<const std::uint8_t> nonce, std::span<const std::uint8_t> aad,
            std::span<const std::uint8_t> plaintext, std::span<std::uint8_t> ciphertext,
            std::span<std::uint8_t, kTagBytes> outTag) const noexcept;

    [[nodiscard]] foundation::Status OpenGcm(std::span<const std::uint8_t> nonce,
                                             std::span<const std::uint8_t> aad,
                                             std::span<const std::uint8_t> ciphertext,
                                             std::span<const std::uint8_t> expectedTag,
                                             std::span<std::uint8_t> plaintext) const noexcept;

private:
    void ComputeGcmTag(std::span<const std::uint8_t> nonce, std::span<const std::uint8_t> aad,
                       std::span<const std::uint8_t> ciphertext,
                       std::span<std::uint8_t, kTagBytes> outTag) const noexcept;

    std::array<std::uint32_t, kRoundKeyWords> m_roundKeys{};
    bool m_keyLoaded{false};
};

} // namespace gbx::api::security
