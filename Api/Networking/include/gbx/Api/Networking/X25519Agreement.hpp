/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — API Kit (World1)
 * Module: GbxApiNetworking
 * File:   X25519Agreement.hpp
 *
 * Portable Layer 2 constant-time RFC 7748 X25519 elliptic-curve Diffie-Hellman.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Status.hpp"

namespace gbx::api::networking
{

// Portable Layer 2 constant-time RFC 7748 X25519 key agreement for TLS 1.3 and SSH-2.0.
class X25519Agreement
{
public:
    static constexpr std::size_t kKeyBytes = 32U;

    [[nodiscard]] static foundation::Status
    DerivePublicKey(std::span<const std::uint8_t, kKeyBytes> privateScalar,
                    std::span<std::uint8_t, kKeyBytes> outPublicKey) noexcept;

    [[nodiscard]] static foundation::Status
    ComputeSharedSecret(std::span<const std::uint8_t, kKeyBytes> ourPrivateScalar,
                        std::span<const std::uint8_t, kKeyBytes> peerPublicKey,
                        std::span<std::uint8_t, kKeyBytes> outSharedSecret) noexcept;
};

} // namespace gbx::api::networking
