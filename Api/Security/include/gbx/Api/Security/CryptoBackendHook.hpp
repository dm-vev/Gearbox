/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   CryptoBackendHook.hpp
 *
 * Optional hardware crypto acceleration hook table registered by the board
 * realization. Null or failing callbacks transparently fall back to software.
 */

#pragma once

#include <cstdint>

namespace gbx::api::security
{

/// @brief Optional World0 hardware acceleration hooks registered by the board realization.
/// Any null callback or callback returning false transparently falls back to software FIPS code.
struct CryptoHardwareBackend
{
    bool (*sha256BlockFn)(void* context, std::uint32_t stateWords[8],
                          const std::uint8_t block[64]) noexcept {nullptr};
    bool (*aes256EncryptBlockFn)(void* context, const std::uint8_t key[32],
                                 const std::uint8_t plaintext[16],
                                 std::uint8_t ciphertext[16]) noexcept {nullptr};
    bool (*trngWordFn)(void* context, std::uint32_t* outWord) noexcept {nullptr};
    void* context{nullptr};
};

/// @brief Registers (or clears when nullptr) the process-wide hardware crypto backend hook.
void RegisterCryptoBackend(const CryptoHardwareBackend* backend) noexcept;

/// @brief Returns the currently registered hardware crypto backend, or nullptr when software-only.
[[nodiscard]] const CryptoHardwareBackend* ActiveCryptoBackend() noexcept;

} // namespace gbx::api::security
