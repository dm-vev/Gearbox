/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   RecoveryAppActions.cpp
 *
 * Recovery menu action handlers: slot switching/confirmation, lockdown state
 * transitions, XIP wipe, factory reset, SD-card signed updates, and USB MSC
 * rescue mass storage. Zero heap allocation; single-threaded recovery loop.
 */

#include "RecoveryAppInternal.hpp"
#include "gbx/Bootloader/BootEd25519.hpp"
#include "gbx/Bootloader/Esp32S3/RecoverySdSpi.hpp"
#include "gbx/Bootloader/Esp32S3/UsbMscBotDevice.hpp"
#include "gbx/Bootloader/LockdownPolicy.hpp"
#include "gbx/Bootloader/OtaUpdateManager.hpp"
#include "gbx/Bootloader/RecoverySdFatReader.hpp"

namespace gbx::bootloader::esp32s3
{

void RecoveryApp::HandleAction(const RecoveryActionRequest& action) noexcept
{
    switch (action.kind)
    {
    case RecoveryActionKind::RebootSystem:
        m_hw.Reboot();
        break;
    case RecoveryActionKind::EnterFastbootMode:
        EnterFastboot();
        break;
    case RecoveryActionKind::PowerOff:
        m_hw.PowerOff();
        break;
    case RecoveryActionKind::ExecuteWipeXip:
        ExecuteWipeXip();
        break;
    case RecoveryActionKind::ExecuteFactoryReset:
        ExecuteFactoryReset();
        break;
    case RecoveryActionKind::ConfirmPhysicalUnlock:
    case RecoveryActionKind::CancelPhysicalUnlock:
    case RecoveryActionKind::AttemptLockdown:
        HandleLockdownAction(action.kind);
        break;
    case RecoveryActionKind::SwitchSlot:
    case RecoveryActionKind::ConfirmActiveSlot:
    case RecoveryActionKind::MarkActiveBad:
        HandleSlotAction(action);
        break;
    case RecoveryActionKind::InstallSdUpdate:
        ExecuteSdUpdate();
        break;
    case RecoveryActionKind::RescueMassStorage:
        ExecuteRescueMassStorage();
        break;
    case RecoveryActionKind::None:
        break;
    }
}

void RecoveryApp::HandleLockdownAction(RecoveryActionKind kind) noexcept
{
    if (kind == RecoveryActionKind::ConfirmPhysicalUnlock)
    {
        m_fastboot.ConfirmPhysicalUnlock();
        m_menu.SetPendingUnlockConfirm(false);
        m_renderState.bcbValid = m_store.LoadControlBlock(m_renderState.bcb);
        m_menu.MarkDirty();
        return;
    }

    if (kind == RecoveryActionKind::CancelPhysicalUnlock)
    {
        m_fastboot.CancelPhysicalUnlock();
        m_menu.SetPendingUnlockConfirm(false);
        m_menu.MarkDirty();
        return;
    }

    const char* reason = nullptr;
    m_renderState.security = m_security.ReadSnapshot();
    if (LockdownGuard::RequestLock(m_renderState.bcb, m_renderState.security, reason))
    {
        if (m_store.CommitControlBlock(m_renderState.bcb).is_ok())
        {
            m_renderState.bcbValid = true;
        }
        else
        {
            m_hw.LogLine("[Recovery] Lock failed: control block commit error");
        }
    }
    else if (reason != nullptr)
    {
        m_hw.Log("[Recovery] Lock rejected: ");
        m_hw.LogLine(reason);
    }
    m_menu.MarkDirty();
}

void RecoveryApp::HandleSlotAction(const RecoveryActionRequest& action) noexcept
{
    if (action.kind == RecoveryActionKind::SwitchSlot)
    {
        m_renderState.ota.active_slot = action.targetSlot;
        if (m_store.CommitOta(m_renderState.ota).is_ok())
        {
            m_renderState.otaValid = true;
        }
    }
    else if (action.kind == RecoveryActionKind::ConfirmActiveSlot)
    {
        if (m_renderState.ota.confirm_active_slot().is_ok() &&
            m_store.CommitOta(m_renderState.ota).is_ok())
        {
            m_renderState.otaValid = true;
        }
    }
    else if (action.kind == RecoveryActionKind::MarkActiveBad)
    {
        const usize idx = (m_renderState.ota.active_slot == BootSlotId::SlotB) ? 1 : 0;
        m_renderState.ota.slots[idx].health_state = BootSlotHealthState::Corrupt;
        m_renderState.ota.slots[idx].remaining_boot_attempts = 0;
        if (m_store.CommitOta(m_renderState.ota).is_ok())
        {
            m_renderState.otaValid = true;
        }
    }
    m_menu.MarkDirty();
}

void RecoveryApp::ExecuteWipeXip() noexcept
{
    const BootPartitionEntry* xip = find_partition(BootPartitionId::FlashXipCache);
    const u32 sectorBytes =
        (m_flash.SectorBytes() > 0) ? m_flash.SectorBytes() : kDefaultFlashSectorBytes;
    const u32 sectors = (xip != nullptr) ? (xip->size_bytes / sectorBytes) : 0;

    m_menu.BeginWipe(false, sectors);
    m_menu.ShowScreen(RecoveryScreenId::WipeProgress);
    RefreshScreen();

    ErasePartition(BootPartitionId::FlashXipCache, false);
    if (!m_menu.WipeState().hasError)
    {
        m_menu.FinishWipe(true, "XIP cache wiped");
    }
}

void RecoveryApp::ExecuteFactoryReset() noexcept
{
    const BootPartitionEntry* lfs = find_partition(BootPartitionId::LittleFsConfig);
    const BootPartitionEntry* xip = find_partition(BootPartitionId::FlashXipCache);
    const u32 sectorBytes =
        (m_flash.SectorBytes() > 0) ? m_flash.SectorBytes() : kDefaultFlashSectorBytes;
    const u32 totalSectors = ((lfs != nullptr) ? (lfs->size_bytes / sectorBytes) : 0) +
                             ((xip != nullptr) ? (xip->size_bytes / sectorBytes) : 0);

    m_menu.BeginWipe(true, totalSectors);
    m_menu.ShowScreen(RecoveryScreenId::WipeProgress);
    RefreshScreen();

    ErasePartition(BootPartitionId::LittleFsConfig, true);
    if (!m_menu.WipeState().hasError)
    {
        ErasePartition(BootPartitionId::FlashXipCache, false);
    }
    if (!m_menu.WipeState().hasError)
    {
        m_menu.FinishWipe(true, "Factory reset complete");
    }
}

void RecoveryApp::ErasePartition(BootPartitionId id, bool isLittleFs) noexcept
{
    const BootPartitionEntry* part = find_partition(id);
    if (part == nullptr)
    {
        return;
    }

    const u32 sectorBytes =
        (m_flash.SectorBytes() > 0) ? m_flash.SectorBytes() : kDefaultFlashSectorBytes;
    for (u32 off = 0; off < part->size_bytes; off += sectorBytes)
    {
        m_hw.FeedWatchdog();
        if (m_usbActive)
        {
            m_usb.Poll();
        }

        const u32 addr = part->offset_bytes + off;
        const Status st = m_flash.EraseSector(addr);
        m_menu.RecordWipeSector(addr, isLittleFs);

        if (!st.is_ok())
        {
            m_menu.FinishWipe(false, "Flash erase error");
            return;
        }

        if (((off / sectorBytes) & 0x0F) == 0)
        {
            m_renderState.wipe = m_menu.WipeState();
            m_renderer.Render(m_renderState);
            m_display.BlitRgb565(g_framebuffer);
        }
    }
}

void RecoveryApp::RebootWithMode(BootRequestMode mode) noexcept
{
    BootControlBlock bcb{};
    if (!m_store.LoadControlBlock(bcb))
    {
        bcb = BootMetadataStore::DefaultControlBlock();
    }
    bcb.request_mode = mode;
    if (!m_store.CommitControlBlock(bcb).is_ok())
    {
        m_hw.LogLine("[Recovery] Warning: failed to persist reboot request mode");
    }
    m_hw.Reboot();
}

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

void RecoveryApp::ExecuteSdUpdate() noexcept
{
    RecoverySdSpi sd{};
    m_renderState.sdUpdate = {};
    if (!sd.Init().is_ok())
    {
        m_hw.LogLine("[Recovery] SD mount failed: card missing");
        m_menu.MarkDirty();
        return;
    }

    // Reuse idle Fastboot staging buffer (zero extra DRAM .bss in Recovery!).
    std::span<u8, kMscSectorBytes> fatBuf{g_fastbootStaging, kMscSectorBytes};
    std::span<u8, OtaUpdateManager::kChunkBytes> otaBuf{g_fastbootStaging + kMscSectorBytes,
                                                        OtaUpdateManager::kChunkBytes};
    RecoverySdFatReader fat{sd, fatBuf};
    RecoverySdFatReader::FileHandle file{};
    if (!fat.Mount().is_ok() || !fat.OpenFile("/sd/update/gearbox_ota.bin", file).is_ok())
    {
        m_hw.LogLine("[Recovery] /sd/update/gearbox_ota.bin not found");
        m_menu.MarkDirty();
        return;
    }

    m_renderState.sdUpdate.sd_mounted = true;
    m_renderState.sdUpdate.package_present = true;
    m_renderState.sdUpdate.package_size_bytes = file.fileSizeBytes;
    const u32 activeIdx = (m_renderState.ota.active_slot == BootSlotId::SlotB) ? 1U : 0U;
    const u32 minVer = (m_renderState.security.efuse_anti_rollback_version >
                        m_renderState.ota.slots[activeIdx].image_version_code)
                           ? m_renderState.security.efuse_anti_rollback_version
                           : m_renderState.ota.slots[activeIdx].image_version_code;
    const bool requireSig =
        (m_renderState.bcb.lock_state == BootloaderLockState::ProductionLockdown) ||
        (m_renderState.bcb.owner_key_present != 0U);

    OtaUpdateManager ota{m_flash, otaBuf, OtaUpdateHooks{&m_hw, &FeedRecoveryWdt, nullptr}};
    SdStreamCtx streamCtx{&fat, &file};
    OtaCommitResult result{};
    const Status st =
        ota.ApplyFromStream(&ReadSdOtaStream, &streamCtx, minVer + 1U, file.fileSizeBytes, minVer,
                            m_renderState.bcb, &BootEd25519Verify, requireSig, result);
    if (st.is_ok())
    {
        m_renderState.sdUpdate.sha256_match = true;
        m_renderState.sdUpdate.signature_verified = requireSig;
        m_renderState.otaValid = m_store.LoadOta(m_renderState.ota);
        m_hw.LogLine("[Recovery] SD OTA staged (PendingVerify, attempts=3)");
    }
    else
    {
        m_hw.LogLine("[Recovery] SD OTA rejected (digest/signature/flash error)");
    }
    m_menu.MarkDirty();
}

void RecoveryApp::ExecuteRescueMassStorage() noexcept
{
    RecoverySdSpi sd{};
    if (!sd.Init().is_ok())
    {
        m_hw.LogLine("[Recovery] Rescue MSC failed: SD card not ready");
        m_menu.MarkDirty();
        return;
    }

    std::span<u8, kMscSectorBytes> mscBuf{g_fastbootStaging, kMscSectorBytes};
    UsbMscBotDevice msc{sd, mscBuf};
    if (!msc.Start())
    {
        m_hw.LogLine("[Recovery] Rescue MSC USB DWC2 start failed");
        m_menu.MarkDirty();
        return;
    }

    m_hw.LogLine("[Recovery] Rescue USB Mass Storage active (press Back to exit)");
    for (;;)
    {
        m_hw.FeedWatchdog();
        msc.Poll();
        const BootInputEvent ev = m_input.Poll();
        if (ev.pressed && (ev.key == BootInputKey::Back || ev.key == BootInputKey::Click))
        {
            break;
        }
        m_hw.DelayUs(50U);
    }
    msc.Stop();
    m_hw.LogLine("[Recovery] Rescue USB Mass Storage stopped");
    m_menu.MarkDirty();
}

} // namespace gbx::bootloader::esp32s3
