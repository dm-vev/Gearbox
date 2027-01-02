/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   FastbootFlashOps.cpp
 *
 * Fastboot flash pipeline: staged SHA-256 check, signature policy enforcement,
 * sector-aligned flash write, readback verification, and OTA metadata commit.
 */
#include "gbx/Bootloader/FastbootProtocol.hpp"

#include <array>
#include <cstring>

#include "gbx/Bootloader/LockdownPolicy.hpp"

namespace gbx::bootloader
{

namespace
{

BootloaderLockState EffectiveLockState(const ISecurityHardware& security,
                                       const BootControlBlock& bcb) noexcept
{
    const LockdownEvaluation eval = LockdownGuard::Evaluate(security.ReadSnapshot(), bcb);
    return eval.effective_locked_status ? BootloaderLockState::ProductionLockdown : bcb.lock_state;
}

} // namespace

void FastbootServer::HandleFlash(const char* partName) noexcept
{
    m_ui.activeOperation = FastbootOperationKind::Flash;
    CopyString(m_ui.targetLabel, sizeof(m_ui.targetLabel), partName);
    SetCommandText("$ fastboot flash ", partName);
    MarkDirty();

    if (!m_downloadReady || !m_staging || m_downloadExpected == 0)
    {
        FailOperation("no downloaded image");
        return;
    }
    const BootPartitionEntry* part = FindPartitionByName(partName);
    if (!part)
    {
        FailOperation("unknown partition");
        return;
    }

    TextBuffer<16> offsetText;
    offsetText.AppendHex(part->offset_bytes, true, true, 6);
    CopyString(m_ui.targetOffsetHex, sizeof(m_ui.targetOffsetHex), offsetText.View());

    BootControlBlock bcb{};
    if (!m_store.LoadControlBlock(bcb))
    {
        bcb = BootMetadataStore::DefaultControlBlock();
    }
    const BootloaderLockState effectiveState = EffectiveLockState(m_security, bcb);

    Sha256Digest rawSha{};
    usize writeLen = m_downloadExpected;
    bool sigVerified = false;
    if (!VerifyStagedDigest(rawSha))
    {
        return;
    }
    Sha256Digest writeSha = rawSha;
    if (!CheckFlashSignature(bcb, effectiveState, writeLen, writeSha, sigVerified))
    {
        return;
    }
    if (!LockdownGuard::CanFlash(part->id, effectiveState, sigVerified))
    {
        m_ui.stepWrite = FastbootStepState::Fail;
        FailOperation("partition write blocked by policy");
        return;
    }
    if (m_downloadExpected > part->size_bytes)
    {
        m_ui.stepWrite = FastbootStepState::Fail;
        FailOperation("image exceeds partition size");
        return;
    }
    if (!WriteStagedImage(*part, m_downloadExpected))
    {
        return;
    }
    if (!VerifyFlashReadback(part->offset_bytes, m_downloadExpected, rawSha))
    {
        m_ui.stepWrite = FastbootStepState::Fail;
        FailOperation("flash readback sha256 mismatch");
        return;
    }
    if (!CommitSlotMetadata(*part, writeLen, writeSha))
    {
        return;
    }

    m_downloadReady = false;
    m_ui.stepWrite = FastbootStepState::Okay;
    m_ui.progressPercent = 100;
    m_ui.etaSeconds = 0;
    m_ui.activeOperation = FastbootOperationKind::None;
    SetStatus("OKAY");
    MarkDirty();
    SendOkay();
}

bool FastbootServer::VerifyStagedDigest(Sha256Digest& outDigest) noexcept
{
    m_ui.stepSha256 = FastbootStepState::Active;
    Sha256::Compute(m_staging, m_downloadExpected, outDigest);

    if (!DigestEquals(outDigest, m_lastDigest))
    {
        m_ui.stepSha256 = FastbootStepState::Fail;
        FailOperation("staging sha256 mismatch");
        return false;
    }

    m_ui.stepSha256 = FastbootStepState::Okay;
    return true;
}

bool FastbootServer::CheckFlashSignature(const BootControlBlock& bcb,
                                         BootloaderLockState effectiveState, usize& outWriteLen,
                                         Sha256Digest& outWriteSha, bool& outSigVerified) noexcept
{
    if (effectiveState == BootloaderLockState::ProductionLockdown)
    {
        m_ui.stepSignature = FastbootStepState::Active;
        const SignatureCheckResult res = VerifySignaturePolicy(
            m_staging, m_downloadExpected, bcb, m_verifier, &outWriteLen, &outWriteSha);

        if (res != SignatureCheckResult::Verified)
        {
            m_ui.stepSignature = FastbootStepState::Fail;
            FailOperation(SignatureErrorMessage(res));
            return false;
        }

        m_ui.stepSignature = FastbootStepState::Okay;
        outSigVerified = true;
        return true;
    }

    // Keep the signed trailer in flash. Slot metadata describes the payload alone.
    BootImageSignatureEnvelope env{};
    if (ParseSignatureEnvelopeTrailer(m_staging, m_downloadExpected, env) && env.VerifyCrc32() &&
        env.payload_size_bytes == (m_downloadExpected - kBootSignatureEnvelopeBytes))
    {
        const SignatureCheckResult res = VerifySignaturePolicy(
            m_staging, m_downloadExpected, bcb, m_verifier, &outWriteLen, &outWriteSha);

        if (res == SignatureCheckResult::Verified)
        {
            m_ui.stepSignature = FastbootStepState::Okay;
            outSigVerified = true;
            return true;
        }
    }

    m_ui.stepSignature = FastbootStepState::Skipped;
    return true;
}

bool FastbootServer::WriteStagedImage(const BootPartitionEntry& part, usize writeLen) noexcept
{
    const u32 sectorBytes =
        (m_flash.SectorBytes() > 0) ? m_flash.SectorBytes() : kDefaultFlashSectorBytes;
    const u32 sectorsNeeded = static_cast<u32>((writeLen + sectorBytes - 1) / sectorBytes);

    m_ui.stepWrite = FastbootStepState::Active;
    m_ui.progressPercent = 0;
    m_ui.downloadReceivedBytes = 0;
    SetStatus("BUSY");
    const u32 writeStartMs = m_actions.MonotonicMs();
    MarkDirty();

    std::array<u8, 512> chunk{};
    for (u32 s = 0; s < sectorsNeeded; ++s)
    {
        const u32 sectorOffset = part.offset_bytes + (s * sectorBytes);
        if (!m_flash.EraseSector(sectorOffset).is_ok())
        {
            m_ui.stepWrite = FastbootStepState::Fail;
            FailOperation("flash erase failed");
            return false;
        }

        const usize sectorBase = static_cast<usize>(s) * sectorBytes;
        usize sectorWritten = 0;

        while (sectorWritten < sectorBytes && (sectorBase + sectorWritten) < writeLen)
        {
            const usize srcOffset = sectorBase + sectorWritten;
            const usize remImage = writeLen - srcOffset;
            const usize remSector = sectorBytes - sectorWritten;
            usize take = (remImage < chunk.size()) ? remImage : chunk.size();
            if (take > remSector)
            {
                take = remSector;
            }

            chunk.fill(0xFF);
            std::memcpy(chunk.data(), m_staging + srcOffset, take);

            // Pad partial trailing write to 4-byte flash programming alignment.
            const usize writeBytes =
                (take < chunk.size() && (take % 4) != 0) ? ((take + 3) & ~usize{3}) : take;

            const u32 targetOffset = sectorOffset + static_cast<u32>(sectorWritten);
            if (!m_flash.Write(targetOffset, chunk.data(), writeBytes).is_ok())
            {
                m_ui.stepWrite = FastbootStepState::Fail;
                FailOperation("flash write failed");
                return false;
            }

            sectorWritten += take;
            const usize done = srcOffset + take;
            m_ui.downloadReceivedBytes = static_cast<u32>(done);
            m_ui.progressPercent = static_cast<u8>((static_cast<u64>(done) * 100) / writeLen);
        }

        const u32 elapsedMs = m_actions.MonotonicMs() - writeStartMs;
        if (elapsedMs > 0)
        {
            m_ui.throughputKbps =
                static_cast<u32>((static_cast<u64>(m_ui.downloadReceivedBytes) * 1000) /
                                 (static_cast<u64>(elapsedMs) * 1024));
        }

        MarkDirty();
    }

    return true;
}

bool FastbootServer::VerifyFlashReadback(u32 offset, usize len,
                                         const Sha256Digest& expected) noexcept
{
    Sha256 hasher;
    std::array<u8, 512> chunk{};
    usize done = 0;

    while (done < len)
    {
        const usize take = ((len - done) < chunk.size()) ? (len - done) : chunk.size();
        if (!m_flash.Read(offset + static_cast<u32>(done), chunk.data(), take).is_ok())
        {
            return false;
        }

        hasher.Update(chunk.data(), take);
        done += take;
    }

    Sha256Digest actual{};
    hasher.Finalize(actual);
    return DigestEquals(actual, expected);
}

bool FastbootServer::CommitSlotMetadata(const BootPartitionEntry& part, usize writeLen,
                                        const Sha256Digest& writeSha) noexcept
{
    if (part.id != BootPartitionId::KernelSlotA && part.id != BootPartitionId::KernelSlotB)
    {
        return true;
    }

    BootOtaMetadata meta{};
    if (!m_store.LoadOta(meta))
    {
        meta = BootMetadataStore::DefaultOta();
    }

    const usize idx = (part.id == BootPartitionId::KernelSlotB) ? 1 : 0;
    BootSlotRecord& slot = meta.slots[idx];

    slot.health_state = BootSlotHealthState::PendingVerify;
    slot.remaining_boot_attempts =
        (meta.max_boot_attempts > 0) ? meta.max_boot_attempts : kDefaultMaxBootAttempts;
    slot.image_size_bytes = static_cast<u32>(writeLen);
    slot.image_crc32 = foundation::crc32_ieee(m_staging, writeLen);
    slot.image_sha256 = writeSha;

    if (!m_store.CommitOta(meta).is_ok())
    {
        m_ui.stepWrite = FastbootStepState::Fail;
        FailOperation("metadata commit failed");
        return false;
    }

    return true;
}

Status FastbootServer::ErasePartitionRange(const BootPartitionEntry& part) noexcept
{
    const u32 sectorBytes =
        (m_flash.SectorBytes() > 0) ? m_flash.SectorBytes() : kDefaultFlashSectorBytes;
    const u32 sectorCount = part.size_bytes / sectorBytes;

    for (u32 s = 0; s < sectorCount; ++s)
    {
        const Status st = m_flash.EraseSector(part.offset_bytes + (s * sectorBytes));
        if (!st.is_ok())
        {
            return st;
        }

        m_ui.progressPercent = static_cast<u8>((static_cast<u64>(s + 1) * 100) / sectorCount);
        MarkDirty();
    }

    return Status::ok();
}

Status FastbootServer::WipeUserData() noexcept
{
    const BootPartitionEntry* lfs = find_partition(BootPartitionId::LittleFsConfig);
    const BootPartitionEntry* xip = find_partition(BootPartitionId::FlashXipCache);
    if (!lfs || !xip)
    {
        return StatusCode::InternalError;
    }

    Status st = ErasePartitionRange(*lfs);
    if (!st.is_ok())
    {
        return st;
    }

    return ErasePartitionRange(*xip);
}

} // namespace gbx::bootloader
