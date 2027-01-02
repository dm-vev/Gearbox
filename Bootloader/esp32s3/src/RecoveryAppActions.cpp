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
#include "gbx/Bootloader/Esp32S3/RecoverySdSpi.hpp"
#include "gbx/Bootloader/Esp32S3/UsbMscBotDevice.hpp"
#include "gbx/Bootloader/LockdownPolicy.hpp"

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
        // Handled by Run() so only an explicitly verified installation schedules a reboot.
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
    auto next = m_renderState.bcb;
    if (m_renderState.bcbValid && LockdownGuard::RequestLock(next, m_renderState.security, reason))
    {
        if (m_store.CommitControlBlock(next).is_ok())
        {
            m_renderState.bcb = next;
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
    BootOtaMetadata next{};
    if (!m_store.LoadOta(next))
    {
        m_renderState.otaValid = false;
        m_menu.MarkDirty();
        return;
    }
    const auto active = static_cast<usize>(next.active_slot);
    const auto& peer = next.slots[active ^ 1U];
    if (action.kind == RecoveryActionKind::SwitchSlot)
    {
        if (!peer.is_bootable() || action.targetSlot != static_cast<BootSlotId>(active ^ 1U))
            return;
        next.active_slot = action.targetSlot;
    }
    else if (action.kind == RecoveryActionKind::ConfirmActiveSlot)
    {
        if (action.targetSlot != next.active_slot || !next.confirm_active_slot().is_ok())
            return;
    }
    else
    {
        if (action.targetSlot != next.active_slot || !peer.is_bootable() ||
            peer.health_state != BootSlotHealthState::ConfirmedHealthy)
            return;
        next.slots[active].health_state = BootSlotHealthState::Corrupt;
        next.slots[active].remaining_boot_attempts = 0;
    }
    if (!m_store.CommitOta(next).is_ok())
        m_hw.LogLine("[Recovery] Slot commit failed");
    m_renderState.otaValid = m_store.LoadOta(m_renderState.ota);
    m_menu.SetContext(m_renderState.ota, m_renderState.otaValid, m_renderState.bcb,
                      m_renderState.bcbValid, m_renderState.security, m_renderState.sdUpdate);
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
    if (!m_store.RequestBootMode(mode).is_ok())
    {
        m_hw.LogLine("[Recovery] Warning: failed to persist reboot request mode");
        return;
    }
    m_hw.Reboot();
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
        if (!msc.IsActive())
        {
            m_hw.LogLine("[Recovery] MSC transfer failed");
            break;
        }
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
