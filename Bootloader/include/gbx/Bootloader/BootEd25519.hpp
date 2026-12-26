/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   BootEd25519.hpp
 *
 * Freestanding RFC 8032 Ed25519 signature verification for Stage-2 chainloading,
 * A/B OTA updates, and standalone Recovery (zero heap, zero static .bss/.data,
 * zero external dependencies).
 *
 * Invariants:
 *   - Rejects non-canonical `S >= L`, invalid encodings, and mismatched points.
 *   - Safe to call during early Stage-2 boot before caches/PSRAM are enabled.
 */

#pragma once

#include <cstddef>
#include <cstdint>

#include "gbx/Bootloader/BootCrypto.hpp"
#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader
{

/// @brief Verifies an RFC 8032 Ed25519 signature over `message[0..messageLen)`.
/// @return True iff `signature` is a valid canonical Ed25519 signature under `pubkey`.
[[nodiscard]] bool BootEd25519Verify(const u8 pubkey[kEd25519PublicKeyBytes], const u8* message,
                                     usize messageLen,
                                     const u8 signature[kEd25519SignatureBytes]) noexcept;

namespace ed25519_detail
{
/// @brief Computes FIPS 180-4 SHA-512 over three contiguous slices (R || A || M).
void ComputeSha512Parts(const u8* p0, usize n0, const u8* p1, usize n1, const u8* p2, usize n2,
                        u8 out64[64]) noexcept;

/// @brief Reduces a 64-byte little-endian integer modulo the Ed25519 subgroup order `L`.
void ReduceScalarModL(u8 r[64]) noexcept;

/// @brief Returns true iff the 32-byte little-endian scalar satisfies `s < L`.
[[nodiscard]] bool IsCanonicalScalar(const u8 s[32]) noexcept;
} // namespace ed25519_detail

} // namespace gbx::bootloader
