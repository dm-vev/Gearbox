/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3Curve25519.hpp
 *
 * Constant-time GF(2^255-19) field arithmetic and RFC 7748 X25519 key agreement.
 */

#pragma once

#include <array>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Status.hpp"

namespace gbx::hardware::realizations
{

// Constant-time GF(2^255 - 19) field arithmetic (16 signed 16-bit limbs) and
// RFC 7748 X25519 elliptic-curve Diffie-Hellman key agreement.
struct Field25519
{
    using Elem = std::array<std::int64_t, 16U>;

    static constexpr Elem kZero{};
    static constexpr Elem kOne{1};

    static void Carry(Elem& o) noexcept;
    static void Sel(Elem& p, Elem& q, std::int64_t bit) noexcept;
    static void Add(Elem& o, const Elem& a, const Elem& b) noexcept;
    static void Sub(Elem& o, const Elem& a, const Elem& b) noexcept;
    static void Mul(Elem& o, const Elem& a, const Elem& b) noexcept;
    static void Sq(Elem& o, const Elem& a) noexcept;
    static void Inv(Elem& o, const Elem& i) noexcept;
    static void Pow2523(Elem& o, const Elem& i) noexcept;
    static void Unpack(Elem& o, std::span<const std::uint8_t, 32U> n) noexcept;
    static void Pack(std::span<std::uint8_t, 32U> o, const Elem& n) noexcept;
    [[nodiscard]] static std::uint8_t ParityBit(const Elem& a) noexcept;
    [[nodiscard]] static bool Equals(const Elem& a, const Elem& b) noexcept;
};

class Esp32S3Curve25519
{
public:
    static constexpr std::size_t kKeyBytes = 32U;

    [[nodiscard]] static foundation::Status
    X25519ScalarMult(std::span<const std::uint8_t, kKeyBytes> scalar,
                     std::span<const std::uint8_t, kKeyBytes> point,
                     std::span<std::uint8_t, kKeyBytes> outPoint) noexcept;

    [[nodiscard]] static foundation::Status
    X25519DerivePublic(std::span<const std::uint8_t, kKeyBytes> privateScalar,
                       std::span<std::uint8_t, kKeyBytes> outPublicKey) noexcept;

    [[nodiscard]] static foundation::Status
    X25519SharedSecret(std::span<const std::uint8_t, kKeyBytes> ourPrivateScalar,
                       std::span<const std::uint8_t, kKeyBytes> peerPublicKey,
                       std::span<std::uint8_t, kKeyBytes> outSharedSecret) noexcept;
};

} // namespace gbx::hardware::realizations
