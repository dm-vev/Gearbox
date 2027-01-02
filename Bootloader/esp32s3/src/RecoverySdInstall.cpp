/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   RecoverySdInstall.cpp
 *
 * Only publish a signed SD update after the new pending record is readable.
 */
#include "RecoveryAppInternal.hpp"
#include "gbx/Bootloader/BootImage.hpp"
#include "gbx/Bootloader/Esp32S3/RecoverySdOtaProbe.hpp"
#include "gbx/Bootloader/OtaUpdateManager.hpp"

namespace gbx::bootloader::esp32s3
{
namespace
{
struct SdStreamCtx
{
    RecoverySdFatReader* reader{nullptr};
    RecoverySdFatReader::FileHandle* file{nullptr};
};

usize ReadSdOtaStream(void* ctx, u8* dst, usize maxBytes) noexcept
{
    auto* stream = static_cast<SdStreamCtx*>(ctx);
    return (stream != nullptr && stream->reader != nullptr && stream->file != nullptr)
               ? stream->reader->ReadFile(*stream->file, dst, maxBytes)
               : 0U;
}

void FeedRecoveryWdt(void* ctx) noexcept
{
    if (ctx != nullptr)
    {
        static_cast<HardwareBringup*>(ctx)->FeedWatchdog();
    }
}
} // namespace

bool RecoveryApp::ExecuteSdUpdate() noexcept
{
    auto& info = m_renderState.sdUpdate;
    const auto reject = [&](const char* reason) noexcept
    {
        info.signature_verified = false;
        info.sha256_match = false;
        CopyString(info.reason, sizeof(info.reason), reason);
        m_hw.LogLine(reason);
        return false;
    };
    if (m_fastboot.IsBusy() || !m_menu.CanInstallSdUpdate())
        return reject("SD update unavailable");
    m_renderState.bcbValid = m_store.LoadControlBlock(m_renderState.bcb);
    m_renderState.otaValid = m_store.LoadOta(m_renderState.ota);
    if (!m_renderState.bcbValid || !m_renderState.otaValid || !m_renderState.bcb.owner_key_present)
        return reject("Boot metadata unavailable");
    m_fastboot.Reset();
    RecoverySdSpi sd{};
    if (!sd.Init().is_ok())
        return reject("SD init failed");
    static_assert(kFastbootStagingBytes >= kMscSectorBytes + OtaUpdateManager::kChunkBytes);
    std::span<u8, kMscSectorBytes> fatBuf{g_fastbootStaging, kMscSectorBytes};
    std::span<u8, OtaUpdateManager::kChunkBytes> otaBuf{g_fastbootStaging + kMscSectorBytes,
                                                        OtaUpdateManager::kChunkBytes};
    RecoverySdFatReader fat{sd, fatBuf};
    RecoverySdFatReader::FileHandle file{};
    if (!fat.Mount().is_ok() || !fat.OpenFile(diagnostics::kSdOtaPrimaryPath, file).is_ok() ||
        file.fileSizeBytes != info.package_size_bytes ||
        file.fileSizeBytes < kMinImageBytes + kBootSignatureEnvelopeBytes)
        return reject("SD package missing or changed");

    auto probe = file;
    if (fat.ReadFile(probe, otaBuf.data(), 40) != 40)
        return reject("SD image header missing");
    const u32 version = FirmwareVersion(otaBuf.first(40));
    if (!version)
        return reject("Firmware version missing");

    OtaUpdateManager ota{m_flash, otaBuf, {&m_hw, &FeedRecoveryWdt, nullptr, true}};
    SdStreamCtx stream{&fat, &file};
    OtaCommitResult result{};
    const auto st = ota.ApplyFromStream(&ReadSdOtaStream, &stream, version, file.fileSizeBytes,
                                        m_security.ReadSnapshot().efuse_anti_rollback_version,
                                        m_renderState.bcb, &BootEd25519Verify, true, result);
    m_renderState.otaValid = m_store.LoadOta(m_renderState.ota);
    if (!st.is_ok() || !m_renderState.otaValid ||
        m_renderState.ota.active_slot != result.targetSlot)
        return reject("SD install failed");
    const auto& slot = m_renderState.ota.slots[static_cast<usize>(result.targetSlot)];
    if (slot.health_state != BootSlotHealthState::PendingVerify ||
        slot.remaining_boot_attempts != result.bootAttempts ||
        slot.image_size_bytes != result.payloadBytes || slot.image_version_code != version ||
        slot.image_crc32 != result.payloadCrc32 ||
        !DigestEquals(slot.image_sha256, result.payloadSha256))
        return reject("Slot verification failed");
    CopyString(info.reason, sizeof(info.reason), "Pending verification");
    return true;
}
} // namespace gbx::bootloader::esp32s3
