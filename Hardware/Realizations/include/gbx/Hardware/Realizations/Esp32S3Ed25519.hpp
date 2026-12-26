/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3Ed25519.hpp
 *
 * Freestanding RFC 8032 Ed25519 key derivation, signing, and signature verification.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Status.hpp"

namespace gbx::hardware::realizations
{

// RFC 8032 Ed25519 digital signature engine built on Field25519 and SHA-512.
// Zero dynamic allocation; constant-time scalar multiplication.
class Esp32S3Ed25519
{
public:
    static constexpr std::size_t kSeedBytes = 32U;
    static constexpr std::size_t kPublicKeyBytes = 32U;
    static constexpr std::size_t kPrivateKeyBytes = 64U;
    static constexpr std::size_t kSignatureBytes = 64U;

    [[nodiscard]] static foundation::Status
    KeypairFromSeed(std::span<const std::uint8_t, kSeedBytes> seed,
                    std::span<std::uint8_t, kPublicKeyBytes> outPublicKey,
                    std::span<std::uint8_t, kPrivateKeyBytes> outPrivateKey) noexcept;

    [[nodiscard]] static foundation::Status
    Sign(std::span<const std::uint8_t, kPrivateKeyBytes> privateKey,
         std::span<const std::uint8_t> message,
         std::span<std::uint8_t, kSignatureBytes> outSignature) noexcept;

    [[nodiscard]] static foundation::Status
    Verify(std::span<const std::uint8_t, kPublicKeyBytes> publicKey,
           std::span<const std::uint8_t> message,
           std::span<const std::uint8_t, kSignatureBytes> signature) noexcept;
};

} // namespace gbx::hardware::realizations
