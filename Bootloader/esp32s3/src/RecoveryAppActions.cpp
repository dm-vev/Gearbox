#include "RecoveryAppInternal.hpp"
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
        m_hw.LogLine("[Recovery] InstallSdUpdate not supported yet");
        break;
    case RecoveryActionKind::RescueMassStorage:
        m_hw.LogLine("[Recovery] RescueMassStorage not supported yet");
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

} // namespace gbx::bootloader::esp32s3
