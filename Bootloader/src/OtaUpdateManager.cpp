/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   OtaUpdateManager.cpp
 *
 * Implementation of streaming 4 KB A/B OTA flashing, anti-rollback enforcement,
 * streaming SHA-256 + trailer Ed25519 signature verification, and atomic
 * `BootOtaMetadata` transition into `PendingVerify(attempts = 3)`.
 */

#include "gbx/Bootloader/OtaUpdateManager.hpp"

#include <array>
#include <cstring>

#include "gbx/Bootloader/BootDecisionEngine.hpp"

namespace gbx::bootloader
{
namespace
{

[[nodiscard]] u32 Crc32Step(u32 crc, const u8* data, usize len) noexcept
{
    for (usize i = 0U; i < len; ++i)
    {
        crc ^= static_cast<u32>(data[i]);
        for (int b = 0; b < 8; ++b)
        {
            const u32 mask = static_cast<u32>(-(static_cast<i32>(crc & 1U)));
            crc = (crc >> 1U) ^ (0xEDB88320U & mask);
        }
    }
    return crc;
}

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

OtaUpdateManager::OtaUpdateManager(IBootFlashStorage& flash,
                                   std::span<u8, kChunkBytes> sectorBuffer,
                                   OtaUpdateHooks hooks) noexcept
    : m_flash(flash)
    , m_sectorBuf(sectorBuffer)
    , m_hooks(hooks)
    , m_store(flash)
{
}

BootSlotId OtaUpdateManager::InactiveSlotFor(BootSlotId activeSlot) noexcept
{
    return (activeSlot == BootSlotId::SlotA) ? BootSlotId::SlotB : BootSlotId::SlotA;
}

Status OtaUpdateManager::Begin(u32 targetVersionCode, u32 expectedTotalBytes,
                               u32 minAntiRollbackVersion,
                               const Sha256Digest* expectedSha256) noexcept
{
    Abort();
    if (!m_store.LoadOta(m_meta))
    {
        m_meta = BootMetadataStore::DefaultOta();
    }
    m_targetSlot = InactiveSlotFor(m_meta.active_slot);
    const BootPartitionEntry* part = BootSelector::PartitionForSlot(m_targetSlot);
    if (part == nullptr || expectedTotalBytes == 0U || expectedTotalBytes > part->size_bytes)
    {
        return StatusCode::OutOfRange;
    }
    const usize activeIdx = (m_meta.active_slot == BootSlotId::SlotB) ? 1U : 0U;
    const u32 activeVer = m_meta.slots[activeIdx].image_version_code;
    const u32 floorVer = (activeVer > minAntiRollbackVersion) ? activeVer : minAntiRollbackVersion;
    if (targetVersionCode < floorVer)
    {
        return StatusCode::SignatureVerificationFailed;
    }
    m_targetOffset = part->offset_bytes;
    m_targetMaxSize = part->size_bytes;
    m_targetVersionCode = targetVersionCode;
    m_expectedTotalBytes = expectedTotalBytes;
    m_crcAcc = 0xFFFFFFFFU;
    m_sha.Reset();
    m_hasExpectedSha = (expectedSha256 != nullptr);
    if (m_hasExpectedSha)
    {
        m_expectedSha = *expectedSha256;
    }
    m_active = true;
    return Status::ok();
}

Status OtaUpdateManager::FlushSector(bool padTrailingFf) noexcept
{
    if (m_bufUsed == 0U)
    {
        return Status::ok();
    }
    if (m_sectorOffset + kChunkBytes > m_targetMaxSize)
    {
        return StatusCode::OutOfRange;
    }
    if (padTrailingFf && m_bufUsed < kChunkBytes)
    {
        std::memset(m_sectorBuf.data() + m_bufUsed, 0xFF, kChunkBytes - m_bufUsed);
    }
    if (m_hooks.feedWatchdog != nullptr)
    {
        m_hooks.feedWatchdog(m_hooks.userContext);
    }
    const u32 flashAddr = m_targetOffset + m_sectorOffset;
    Status st = m_flash.EraseSector(flashAddr);
    if (st.is_ok())
    {
        st = m_flash.Write(flashAddr, m_sectorBuf.data(), kChunkBytes);
    }
    if (!st.is_ok())
    {
        return st;
    }
    m_sectorOffset += static_cast<u32>(kChunkBytes);
    m_bufUsed = 0U;
    if (m_hooks.onProgress != nullptr)
    {
        m_hooks.onProgress(m_hooks.userContext, m_totalWritten, m_expectedTotalBytes);
    }
    return Status::ok();
}

Status OtaUpdateManager::WriteChunk(std::span<const u8> chunk) noexcept
{
    if (!m_active)
    {
        return StatusCode::InvalidState;
    }
    if (chunk.size() > static_cast<usize>(m_expectedTotalBytes - m_totalWritten))
    {
        Abort();
        return StatusCode::OutOfRange;
    }
    usize offset = 0U;
    while (offset < chunk.size())
    {
        const usize avail = kChunkBytes - m_bufUsed;
        const usize copyLen = (chunk.size() - offset < avail) ? (chunk.size() - offset) : avail;
        std::memcpy(m_sectorBuf.data() + m_bufUsed, chunk.data() + offset, copyLen);
        m_sha.Update(chunk.data() + offset, copyLen);
        m_crcAcc = Crc32Step(m_crcAcc, chunk.data() + offset, copyLen);
        m_bufUsed += copyLen;
        m_totalWritten += static_cast<u32>(copyLen);
        offset += copyLen;
        if (m_bufUsed == kChunkBytes)
        {
            if (const Status st = FlushSector(false); !st.is_ok())
            {
                Abort();
                return st;
            }
        }
    }
    return Status::ok();
}

SignatureCheckResult OtaUpdateManager::VerifyFlashedTrailer(
    IBootFlashStorage& flash, u32 slotOffset, u32 totalBytes, const BootControlBlock& bcb,
    Ed25519VerifyFn verifier, usize& outPayloadLen, Sha256Digest& outPayloadSha256) noexcept
{
    outPayloadLen = 0U;
    outPayloadSha256.fill(0U);
    if (totalBytes < kBootSignatureEnvelopeBytes)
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

Status OtaUpdateManager::Finalize(const BootControlBlock& bcb, Ed25519VerifyFn verifier,
                                  bool requireSignature, OtaCommitResult& outResult) noexcept
{
    outResult = {};
    if (!m_active)
    {
        return StatusCode::InvalidState;
    }
    if (m_totalWritten != m_expectedTotalBytes)
    {
        Abort();
        return StatusCode::ChecksumMismatch;
    }
    if (const Status fst = FlushSector(true); !fst.is_ok())
    {
        Abort();
        return fst;
    }
    Sha256Digest fullDigest{};
    m_sha.Finalize(fullDigest);
    if (m_hasExpectedSha && !DigestEquals(fullDigest, m_expectedSha))
    {
        Abort();
        return StatusCode::ChecksumMismatch;
    }
    const bool mustVerifySig =
        requireSignature || (bcb.lock_state == BootloaderLockState::ProductionLockdown);
    usize payloadLen = m_totalWritten;
    Sha256Digest commitSha = fullDigest;
    if (mustVerifySig &&
        VerifyFlashedTrailer(m_flash, m_targetOffset, m_totalWritten, bcb, verifier, payloadLen,
                             commitSha) != SignatureCheckResult::Verified)
    {
        Abort();
        return StatusCode::SignatureVerificationFailed;
    }
    BootSlotRecord& rec = m_meta.slots[(m_targetSlot == BootSlotId::SlotB) ? 1U : 0U];
    rec = {BootSlotHealthState::PendingVerify,
           kTrialBootAttempts,
           rec.rollback_counter,
           static_cast<u32>(payloadLen),
           ~m_crcAcc,
           m_targetVersionCode,
           commitSha};
    m_meta.active_slot = m_targetSlot;
    m_meta.max_boot_attempts = kTrialBootAttempts;
    const Status commitSt = m_store.CommitOta(m_meta);
    m_active = false;
    if (commitSt.is_ok())
    {
        outResult = {m_targetSlot,    m_targetVersionCode, static_cast<u32>(payloadLen),
                     rec.image_crc32, commitSha,           kTrialBootAttempts};
    }
    return commitSt;
}

Status OtaUpdateManager::ApplyFromStream(OtaStreamReadFn readFn, void* readCtx,
                                         u32 targetVersionCode, u32 expectedTotalBytes,
                                         u32 minAntiRollbackVersion, const BootControlBlock& bcb,
                                         Ed25519VerifyFn verifier, bool requireSignature,
                                         OtaCommitResult& outResult) noexcept
{
    if (readFn == nullptr)
    {
        return StatusCode::InvalidArgument;
    }
    if (const Status st = Begin(targetVersionCode, expectedTotalBytes, minAntiRollbackVersion);
        !st.is_ok())
    {
        return st;
    }
    std::array<u8, 512U> readBuf{};
    while (m_totalWritten < m_expectedTotalBytes)
    {
        if (m_hooks.feedWatchdog != nullptr)
        {
            m_hooks.feedWatchdog(m_hooks.userContext);
        }
        const usize rem = static_cast<usize>(m_expectedTotalBytes - m_totalWritten);
        const usize want = (rem < readBuf.size()) ? rem : readBuf.size();
        const usize got = readFn(readCtx, readBuf.data(), want);
        if (got == 0U || got > want)
        {
            Abort();
            return StatusCode::InputOutputError;
        }
        if (const Status st = WriteChunk({readBuf.data(), got}); !st.is_ok())
        {
            return st;
        }
    }
    return Finalize(bcb, verifier, requireSignature, outResult);
}

void OtaUpdateManager::Abort() noexcept
{
    m_active = false;
    m_bufUsed = 0U;
    m_totalWritten = 0U;
    m_sectorOffset = 0U;
}

Status OtaUpdateManager::ConfirmHealthyBoot(IBootFlashStorage& flash) noexcept
{
    BootMetadataStore store(flash);
    BootOtaMetadata meta{};
    if (!store.LoadOta(meta))
    {
        return StatusCode::CheckpointCorrupt;
    }
    const Status st = meta.confirm_active_slot();
    return st.is_ok() ? store.CommitOta(meta) : st;
}

} // namespace gbx::bootloader
