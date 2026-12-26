/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3CryptoAead.hpp
 *
 * Hardware-backed AES-256-CTR and AES-256-GCM authenticated encryption primitives.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Realizations/Esp32S3CryptoAccel.hpp"

namespace gbx::hardware::realizations
{

// Hardware-accelerated symmetric AEAD (AES-256-CTR, AES-256-GCM), HMAC-SHA256,
// HKDF-SHA256, and FIPS 180-4 SHA-512 layered on Esp32S3CryptoAccel.
class Esp32S3CryptoAead
{
public:
    static constexpr std::size_t kAes256KeyBytes = Esp32S3CryptoAccel::kAes256KeyBytes;
    static constexpr std::size_t kAesBlockBytes = Esp32S3CryptoAccel::kAesBlockBytes;
    static constexpr std::size_t kGcmNonceBytes = 12U;
    static constexpr std::size_t kGcmTagBytes = 16U;
    static constexpr std::size_t kSha256Bytes = Esp32S3CryptoAccel::kSha256DigestBytes;
    static constexpr std::size_t kSha512Bytes = 64U;

    explicit Esp32S3CryptoAead(Esp32S3CryptoAccel& accel) noexcept;

    [[nodiscard]] static bool ConstantTimeEqual(std::span<const std::uint8_t> lhs,
                                                std::span<const std::uint8_t> rhs) noexcept;
    static void SecureWipe(std::span<std::uint8_t> bytes) noexcept;

    [[nodiscard]] foundation::Status
    Aes256CtrTransform(std::span<const std::uint8_t, kAes256KeyBytes> key,
                       std::span<std::uint8_t, kAesBlockBytes> counterBlock,
                       std::span<const std::uint8_t> input,
                       std::span<std::uint8_t> output) noexcept;

    [[nodiscard]] foundation::Status
    Aes256GcmSeal(std::span<const std::uint8_t, kAes256KeyBytes> key,
                  std::span<const std::uint8_t, kGcmNonceBytes> nonce,
                  std::span<const std::uint8_t> aad, std::span<const std::uint8_t> plaintext,
                  std::span<std::uint8_t> outCiphertext,
                  std::span<std::uint8_t, kGcmTagBytes> outTag) noexcept;

    [[nodiscard]] foundation::Status
    Aes256GcmOpen(std::span<const std::uint8_t, kAes256KeyBytes> key,
                  std::span<const std::uint8_t, kGcmNonceBytes> nonce,
                  std::span<const std::uint8_t> aad, std::span<const std::uint8_t> ciphertext,
                  std::span<const std::uint8_t, kGcmTagBytes> expectedTag,
                  std::span<std::uint8_t> outPlaintext) noexcept;

    [[nodiscard]] foundation::Status
    HmacSha256(std::span<const std::uint8_t> key, std::span<const std::uint8_t> message,
               std::span<std::uint8_t, kSha256Bytes> outMac) noexcept;

    [[nodiscard]] foundation::Status HkdfSha256Expand(std::span<const std::uint8_t> prk,
                                                      std::span<const std::uint8_t> info,
                                                      std::span<std::uint8_t> outOkm) noexcept;

    [[nodiscard]] static foundation::Status
    Sha512Digest(std::span<const std::uint8_t> message,
                 std::span<std::uint8_t, kSha512Bytes> outDigest) noexcept;

    [[nodiscard]] static foundation::Status
    Sha512DigestParts(std::span<const std::span<const std::uint8_t>> parts,
                      std::span<std::uint8_t, kSha512Bytes> outDigest) noexcept;

private:
    [[nodiscard]] foundation::Status
    ComputeGcmTag(std::span<const std::uint8_t, kAes256KeyBytes> key,
                  std::span<const std::uint8_t, kGcmNonceBytes> nonce,
                  std::span<const std::uint8_t> aad, std::span<const std::uint8_t> ciphertext,
                  std::span<std::uint8_t, kGcmTagBytes> outTag) noexcept;

    Esp32S3CryptoAccel& m_accel;
};

} // namespace gbx::hardware::realizations
