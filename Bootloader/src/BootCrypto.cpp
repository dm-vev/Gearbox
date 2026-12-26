/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   BootCrypto.cpp
 *
 * Trailer signature envelope serialization, constant-time digest/key checks,
 * Ed25519 verification policy dispatch, and hex formatting helpers.
 * Zero heap allocation; never approves a signature when the verifier is null.
 */
#include "gbx/Bootloader/BootCrypto.hpp"

#include <cstring>

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::bootloader
{

namespace
{

constexpr char HexDigit(u8 nibble, bool upper) noexcept
{
    if (nibble < 10)
    {
        return static_cast<char>('0' + nibble);
    }

    return static_cast<char>((upper ? 'A' : 'a') + (nibble - 10));
}

bool IsZeroKey(const std::array<u8, kEd25519PublicKeyBytes>& key) noexcept
{
    // Accumulate OR to avoid early-exit timing leaks when checking for an unprovisioned key.
    u8 combined = 0;
    for (u8 byte : key)
    {
        combined |= byte;
    }

    return combined == 0;
}

} // namespace

u32 BootImageSignatureEnvelope::ComputeCrc32() const noexcept
{
    std::array<u8, kBootSignatureEnvelopeBytes - 4> raw{};

    foundation::write_little_endian_u32(raw.data() + 0, magic);
    foundation::write_little_endian_u16(raw.data() + 4, version);
    foundation::write_little_endian_u16(raw.data() + 6, key_id);
    foundation::write_little_endian_u32(raw.data() + 8, payload_size_bytes);
    foundation::write_little_endian_u32(raw.data() + 12, reserved0);
    std::memcpy(raw.data() + 16, payload_sha256.data(), kSha256DigestBytes);
    std::memcpy(raw.data() + 48, ed25519_signature.data(), kEd25519SignatureBytes);

    return foundation::crc32_ieee(raw.data(), raw.size());
}

void BootImageSignatureEnvelope::UpdateCrc32() noexcept
{
    envelope_crc32 = ComputeCrc32();
}

bool BootImageSignatureEnvelope::VerifyCrc32() const noexcept
{
    return magic == kBootSignatureMagic && version == kBootSignatureVersion &&
           envelope_crc32 == ComputeCrc32();
}

bool SerializeSignatureEnvelope(const BootImageSignatureEnvelope& env,
                                std::array<u8, kBootSignatureEnvelopeBytes>& out) noexcept
{
    foundation::write_little_endian_u32(out.data() + 0, env.magic);
    foundation::write_little_endian_u16(out.data() + 4, env.version);
    foundation::write_little_endian_u16(out.data() + 6, env.key_id);
    foundation::write_little_endian_u32(out.data() + 8, env.payload_size_bytes);
    foundation::write_little_endian_u32(out.data() + 12, env.reserved0);
    std::memcpy(out.data() + 16, env.payload_sha256.data(), kSha256DigestBytes);
    std::memcpy(out.data() + 48, env.ed25519_signature.data(), kEd25519SignatureBytes);
    foundation::write_little_endian_u32(out.data() + 112, env.envelope_crc32);
    return true;
}

bool ParseSignatureEnvelopeTrailer(const u8* image, usize totalLen,
                                   BootImageSignatureEnvelope& out) noexcept
{
    if (!image || totalLen < kBootSignatureEnvelopeBytes)
    {
        return false;
    }

    const u8* raw = image + (totalLen - kBootSignatureEnvelopeBytes);
    BootImageSignatureEnvelope env{};

    env.magic = foundation::read_little_endian_u32(raw + 0);
    if (env.magic != kBootSignatureMagic)
    {
        return false;
    }

    env.version = foundation::read_little_endian_u16(raw + 4);
    env.key_id = foundation::read_little_endian_u16(raw + 6);
    env.payload_size_bytes = foundation::read_little_endian_u32(raw + 8);
    env.reserved0 = foundation::read_little_endian_u32(raw + 12);
    std::memcpy(env.payload_sha256.data(), raw + 16, kSha256DigestBytes);
    std::memcpy(env.ed25519_signature.data(), raw + 48, kEd25519SignatureBytes);
    env.envelope_crc32 = foundation::read_little_endian_u32(raw + 112);

    out = env;
    return true;
}

bool DigestEquals(const Sha256Digest& a, const Sha256Digest& b) noexcept
{
    // Constant-time XOR accumulation across all 32 digest bytes.
    u8 diff = 0;
    for (usize i = 0; i < kSha256DigestBytes; ++i)
    {
        diff |= static_cast<u8>(a[i] ^ b[i]);
    }

    return diff == 0;
}

bool VerifyPayloadDigest(const u8* payload, usize payloadLen, const Sha256Digest& expected,
                         Sha256Digest* outActual) noexcept
{
    Sha256Digest actual{};
    Sha256::Compute(payload, payloadLen, actual);

    if (outActual)
    {
        *outActual = actual;
    }

    return DigestEquals(actual, expected);
}

SignatureCheckResult VerifySignaturePolicy(const u8* imageWithTrailer, usize totalLen,
                                           const BootControlBlock& bcb, Ed25519VerifyFn verifier,
                                           usize* outPayloadLen, Sha256Digest* outSha256) noexcept
{
    BootImageSignatureEnvelope env{};
    if (!ParseSignatureEnvelopeTrailer(imageWithTrailer, totalLen, env))
    {
        return SignatureCheckResult::EnvelopeMissing;
    }

    if (!env.VerifyCrc32())
    {
        return SignatureCheckResult::EnvelopeCorrupt;
    }

    const usize payloadLen = totalLen - kBootSignatureEnvelopeBytes;
    if (env.payload_size_bytes != payloadLen)
    {
        return SignatureCheckResult::EnvelopeCorrupt;
    }

    Sha256Digest actualSha{};
    if (!VerifyPayloadDigest(imageWithTrailer, payloadLen, env.payload_sha256, &actualSha))
    {
        return SignatureCheckResult::DigestMismatch;
    }

    if (outPayloadLen)
    {
        *outPayloadLen = payloadLen;
    }

    if (outSha256)
    {
        *outSha256 = actualSha;
    }

    if (bcb.owner_key_present == 0 || IsZeroKey(bcb.ed25519_owner_pubkey))
    {
        return SignatureCheckResult::OwnerKeyMissing;
    }

    if (!verifier)
    {
        return SignatureCheckResult::VerifierUnavailable;
    }

    const bool valid = verifier(bcb.ed25519_owner_pubkey.data(), actualSha.data(), actualSha.size(),
                                env.ed25519_signature.data());
    return valid ? SignatureCheckResult::Verified : SignatureCheckResult::SignatureInvalid;
}

usize FormatHexBytes(const u8* src, usize len, char* dst, usize dstCap, bool upper) noexcept
{
    if (!dst || dstCap == 0)
    {
        return 0;
    }
    if (!src && len > 0)
    {
        dst[0] = '\0';
        return 0;
    }

    usize pos = 0;
    for (usize i = 0; i < len && (pos + 2) < dstCap; ++i)
    {
        dst[pos++] = HexDigit(static_cast<u8>((src[i] >> 4) & 0x0F), upper);
        dst[pos++] = HexDigit(static_cast<u8>(src[i] & 0x0F), upper);
    }

    dst[pos] = '\0';
    return pos;
}

usize FormatHexU32(u32 value, char* dst, usize dstCap, bool upper) noexcept
{
    if (!dst || dstCap < 9)
    {
        if (dst && dstCap > 0)
        {
            dst[0] = '\0';
        }
        return 0;
    }

    for (usize i = 0; i < 8; ++i)
    {
        const u32 shift = static_cast<u32>((7 - i) * 4);
        dst[i] = HexDigit(static_cast<u8>((value >> shift) & 0x0F), upper);
    }

    dst[8] = '\0';
    return 8;
}

} // namespace gbx::bootloader
