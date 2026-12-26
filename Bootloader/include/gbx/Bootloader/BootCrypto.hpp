/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   BootCrypto.hpp
 *
 * Freestanding SHA-256 hasher, boot image trailer signature envelope, and
 * Ed25519 verification policy interface. Uses zero heap allocation; callers
 * inject the platform Ed25519 verifier hook to avoid hidden trust assumptions.
 */
#pragma once

#include <array>

#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader
{

inline constexpr usize kSha256DigestBytes = 32;
inline constexpr usize kSha256BlockBytes = 64;
inline constexpr usize kEd25519SignatureBytes = 64;
inline constexpr usize kEd25519PublicKeyBytes = 32;

inline constexpr u32 kBootSignatureMagic = 0x47425853; // "GBXS"
inline constexpr u16 kBootSignatureVersion = 1;
inline constexpr usize kBootSignatureEnvelopeBytes = 116;

using Sha256Digest = std::array<u8, kSha256DigestBytes>;

/// Function pointer hook for Ed25519 signature verification over a digest.
using Ed25519VerifyFn = bool (*)(const u8 pubkey[kEd25519PublicKeyBytes], const u8* message,
                                 usize messageLen,
                                 const u8 signature[kEd25519SignatureBytes]) noexcept;

/// Streaming SHA-256 digest calculator requiring zero heap allocation.
class Sha256
{
public:
    Sha256() noexcept;

    void Reset() noexcept;
    void Update(const u8* data, usize len) noexcept;
    void Finalize(u8 outDigest[kSha256DigestBytes]) noexcept;
    void Finalize(Sha256Digest& outDigest) noexcept;

    static void Compute(const u8* data, usize len, Sha256Digest& outDigest) noexcept;

private:
    void TransformBlock(const u8 block[kSha256BlockBytes]) noexcept;

    std::array<u32, 8> m_state{};
    u64 m_bitCount{0};
    std::array<u8, kSha256BlockBytes> m_buffer{};
    usize m_bufferLen{0};
};

/// Trailer envelope appended after a raw firmware payload so offset 0 stays a valid ROM image.
struct BootImageSignatureEnvelope
{
    u32 magic{kBootSignatureMagic};
    u16 version{kBootSignatureVersion};
    u16 key_id{0};
    u32 payload_size_bytes{0};
    u32 reserved0{0};
    Sha256Digest payload_sha256{};
    std::array<u8, kEd25519SignatureBytes> ed25519_signature{};
    u32 envelope_crc32{0};

    u32 ComputeCrc32() const noexcept;
    void UpdateCrc32() noexcept;
    bool VerifyCrc32() const noexcept;
};

/// Outcome codes for boot image trailer and Ed25519 policy verification.
enum class SignatureCheckResult : u8
{
    Verified = 0,
    EnvelopeMissing = 1,
    EnvelopeCorrupt = 2,
    DigestMismatch = 3,
    OwnerKeyMissing = 4,
    VerifierUnavailable = 5,
    SignatureInvalid = 6,
};

bool ParseSignatureEnvelopeTrailer(const u8* image, usize totalLen,
                                   BootImageSignatureEnvelope& out) noexcept;

bool SerializeSignatureEnvelope(const BootImageSignatureEnvelope& env,
                                std::array<u8, kBootSignatureEnvelopeBytes>& out) noexcept;

bool DigestEquals(const Sha256Digest& a, const Sha256Digest& b) noexcept;

bool VerifyPayloadDigest(const u8* payload, usize payloadLen, const Sha256Digest& expected,
                         Sha256Digest* outActual = nullptr) noexcept;

/// Verifies the trailer envelope digest and delegates Ed25519 verification to the injected hook.
/// When `verifier` is null, returns `VerifierUnavailable` instead of assuming a signature passed.
SignatureCheckResult VerifySignaturePolicy(const u8* imageWithTrailer, usize totalLen,
                                           const BootControlBlock& bcb, Ed25519VerifyFn verifier,
                                           usize* outPayloadLen, Sha256Digest* outSha256) noexcept;

usize FormatHexBytes(const u8* src, usize len, char* dst, usize dstCap,
                     bool upper = false) noexcept;

usize FormatHexU32(u32 value, char* dst, usize dstCap, bool upper = false) noexcept;

} // namespace gbx::bootloader
