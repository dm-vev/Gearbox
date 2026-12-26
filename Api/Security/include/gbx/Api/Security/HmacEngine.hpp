/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   HmacEngine.hpp
 *
 * RFC 2104 HMAC-SHA-256 authenticator with RFC 5869 HKDF and RFC 8018 PBKDF2
 * derivation helpers. Constant-time comparison, zero heap, key scrubbing.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Api/Security/Sha256Engine.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::security
{

/// @brief RFC 2104 HMAC-SHA-256 authenticator with RFC 5869 HKDF and RFC 8018 PBKDF2 helpers.
/// Constant-time tag comparison; zero dynamic allocation; scrubs key material on Finalize/Wipe.
class HmacEngine
{
public:
    static constexpr std::size_t kBlockBytes = Sha256Engine::kBlockBytes;
    static constexpr std::size_t kTagBytes = Sha256Engine::kDigestBytes;
    static constexpr std::size_t kMaxHkdfOutputBytes = 255U * kTagBytes;

    HmacEngine() noexcept = default;
    ~HmacEngine() noexcept;

    HmacEngine(const HmacEngine&) = delete;
    HmacEngine& operator=(const HmacEngine&) = delete;
    HmacEngine(HmacEngine&&) = delete;
    HmacEngine& operator=(HmacEngine&&) = delete;

    [[nodiscard]] foundation::Status Init(std::span<const std::uint8_t> key) noexcept;
    [[nodiscard]] foundation::Status Update(std::span<const std::uint8_t> data) noexcept;
    [[nodiscard]] foundation::Status Finalize(std::span<std::uint8_t, kTagBytes> outTag) noexcept;
    void Wipe() noexcept;

    [[nodiscard]] static foundation::Expected<Sha256Engine::Sha256Digest>
    Compute(std::span<const std::uint8_t> key, std::span<const std::uint8_t> message) noexcept;

    [[nodiscard]] static bool
    VerifyConstantTime(std::span<const std::uint8_t> key, std::span<const std::uint8_t> message,
                       std::span<const std::uint8_t> expectedTag) noexcept;

    [[nodiscard]] static foundation::Status
    HkdfExtract(std::span<const std::uint8_t> salt, std::span<const std::uint8_t> inputKeyMaterial,
                std::span<std::uint8_t, kTagBytes> outPrk) noexcept;

    [[nodiscard]] static foundation::Status HkdfExpand(std::span<const std::uint8_t> prk,
                                                       std::span<const std::uint8_t> info,
                                                       std::span<std::uint8_t> outOkm) noexcept;

    [[nodiscard]] static foundation::Status
    HkdfDerive(std::span<const std::uint8_t> salt, std::span<const std::uint8_t> inputKeyMaterial,
               std::span<const std::uint8_t> info, std::span<std::uint8_t> outOkm) noexcept;

    [[nodiscard]] static foundation::Status
    Pbkdf2Derive(std::span<const std::uint8_t> password, std::span<const std::uint8_t> salt,
                 std::uint32_t iterations, std::span<std::uint8_t> outDerivedKey) noexcept;

private:
    Sha256Engine m_inner{};
    Sha256Engine m_outer{};
    bool m_initialized{false};
};

} // namespace gbx::api::security
