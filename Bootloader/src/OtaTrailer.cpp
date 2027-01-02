/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   OtaTrailer.cpp
 *
 * Validate the signed trailer and payload from the programmed slot.
 */
#include "gbx/Bootloader/OtaUpdateManager.hpp"

namespace gbx::bootloader
{
namespace
{
[[nodiscard]] bool IsZeroEd25519Key(const std::array<u8, kEd25519PublicKeyBytes>& key) noexcept
{
    u8 diff = 0U;
    for (const u8 byte : key)
    {
        diff |= byte;
    }
    return diff == 0U;
}

} // namespace

SignatureCheckResult
OtaUpdateManager::VerifyFlashedTrailer(IBootFlashStorage& flash, u32 slotOffset, u32 totalBytes,
                                       const BootControlBlock& bcb, Ed25519VerifyFn verifier,
                                       usize& outPayloadLen, Sha256Digest& outPayloadSha256,
                                       OtaUpdateHooks hooks) noexcept
{
    outPayloadLen = 0U;
    outPayloadSha256.fill(0U);
    if (!IsRangeInPartition(flash.TotalBytes(), slotOffset, totalBytes) ||
        totalBytes <= kBootSignatureEnvelopeBytes)
    {
        return SignatureCheckResult::EnvelopeMissing;
    }
    std::array<u8, kBootSignatureEnvelopeBytes> rawEnv{};
    const u32 envOff = slotOffset + totalBytes - static_cast<u32>(kBootSignatureEnvelopeBytes);
    if (!flash.Read(envOff, rawEnv.data(), rawEnv.size()).is_ok())
    {
        return SignatureCheckResult::EnvelopeCorrupt;
    }
    BootImageSignatureEnvelope env{};
    if (!ParseSignatureEnvelopeTrailer(rawEnv.data(), rawEnv.size(), env))
    {
        return SignatureCheckResult::EnvelopeMissing;
    }
    const u32 payloadLen = totalBytes - static_cast<u32>(kBootSignatureEnvelopeBytes);
    if (!env.VerifyCrc32() || env.payload_size_bytes != payloadLen)
    {
        return SignatureCheckResult::EnvelopeCorrupt;
    }
    Sha256 sha{};
    std::array<u8, 256U> chunk{};
    for (u32 done = 0U; done < payloadLen;)
    {
        if (hooks.feedWatchdog && done % kChunkBytes == 0)
            hooks.feedWatchdog(hooks.userContext);
        const u32 step = (payloadLen - done < chunk.size()) ? (payloadLen - done)
                                                            : static_cast<u32>(chunk.size());
        if (!flash.Read(slotOffset + done, chunk.data(), step).is_ok())
        {
            return SignatureCheckResult::EnvelopeCorrupt;
        }
        sha.Update(chunk.data(), step);
        done += step;
    }
    sha.Finalize(outPayloadSha256);
    if (!DigestEquals(outPayloadSha256, env.payload_sha256))
    {
        return SignatureCheckResult::DigestMismatch;
    }
    outPayloadLen = payloadLen;
    if (bcb.owner_key_present == 0U || IsZeroEd25519Key(bcb.ed25519_owner_pubkey))
    {
        return SignatureCheckResult::OwnerKeyMissing;
    }
    if (verifier == nullptr)
    {
        return SignatureCheckResult::VerifierUnavailable;
    }
    return verifier(bcb.ed25519_owner_pubkey.data(), outPayloadSha256.data(),
                    outPayloadSha256.size(), env.ed25519_signature.data())
               ? SignatureCheckResult::Verified
               : SignatureCheckResult::SignatureInvalid;
}

} // namespace gbx::bootloader
