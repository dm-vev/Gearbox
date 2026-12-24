#include "gbx/Bootloader/RecoveryMenuModel.hpp"

#include "gbx/Bootloader/LockdownPolicy.hpp"

namespace gbx::bootloader
{

namespace
{

constexpr u32 kMaxKernelImageBytes = 2 * 1024 * 1024;

constexpr const char* kMenuLabels[kMainMenuItemCount] = {
    "Reboot system now",
    "Reboot to Fastboot",
    "Apply update from microSD",
    "Switch boot slot (A/B)",
    "Wipe XIP cache",
    "Wipe data / Factory reset",
    "View crash logs",
    "Rescue USB Mass Storage",
    "Security / Lockdown",
    "Power off",
};

} // namespace

const char* MainMenuLabel(usize index) noexcept
{
    if (index >= kMainMenuItemCount)
    {
        return "";
    }

    return kMenuLabels[index];
}

void RecoveryMenu::Enter(RecoveryScreenId initialScreen, bool entryHeld) noexcept
{
    m_screen = initialScreen;
    m_swallowUntilRelease = entryHeld;
    m_heldRepeatKey = BootInputKey::None;
    m_nextRepeatMs = 0;

    if (initialScreen == RecoveryScreenId::WipeConfirm)
    {
        // Always default to "NO -- Cancel" so an accidental click never wipes user data.
        m_selectedRow = 1;
        m_scrubSd = false;
    }
    else if (initialScreen == RecoveryScreenId::RecoveryMain)
    {
        m_selectedRow = m_mainCursor;
    }
    else if (initialScreen == RecoveryScreenId::SlotManager)
    {
        m_selectedRow = m_otaValid ? 3 : 0;
    }
    else
    {
        m_selectedRow = 0;
    }

    if (initialScreen == RecoveryScreenId::CrashLogs)
    {
        m_logScroll = 0;
    }

    m_dirty = true;
}

void RecoveryMenu::ShowScreen(RecoveryScreenId screen) noexcept
{
    Enter(screen, false);
}

void RecoveryMenu::SetContext(const BootOtaMetadata& ota, bool otaValid,
                              const BootControlBlock& bcb, bool bcbValid,
                              const HardwareSecuritySnapshot& hw, const SdUpdateInfo& sd) noexcept
{
    m_ota = ota;
    m_otaValid = otaValid;
    m_bcb = bcb;
    m_bcbValid = bcbValid;
    m_security = hw;
    m_sd = sd;
    m_dirty = true;
}

void RecoveryMenu::SetPendingUnlockConfirm(bool pending) noexcept
{
    if (m_pendingUnlockConfirm != pending)
    {
        m_pendingUnlockConfirm = pending;
        m_dirty = true;
    }
}

void RecoveryMenu::BeginWipe(bool factoryReset, u32 totalSectors) noexcept
{
    m_wipe = WipeProgressState{};
    m_wipe.inProgress = true;
    m_wipe.isFactoryReset = factoryReset;
    m_wipe.stepIndex = factoryReset ? 2 : 1;
    m_wipe.stepTotal = factoryReset ? (m_scrubSd ? 3 : 2) : 1;
    m_wipe.totalSectors = totalSectors;
    CopyString(m_wipe.statusMessage, sizeof(m_wipe.statusMessage), "ERASING");

    m_screen = RecoveryScreenId::WipeProgress;
    m_heldRepeatKey = BootInputKey::None;
    m_dirty = true;
}

void RecoveryMenu::RecordWipeSector(u32 addr, bool isLittleFs) noexcept
{
    if (isLittleFs)
    {
        m_wipe.lfsFormatted = true;
    }

    ++m_wipe.doneSectors;

    if (m_wipe.recentCount < 3)
    {
        m_wipe.recentAddresses[m_wipe.recentCount++] = addr;
    }
    else
    {
        m_wipe.recentAddresses[0] = m_wipe.recentAddresses[1];
        m_wipe.recentAddresses[1] = m_wipe.recentAddresses[2];
        m_wipe.recentAddresses[2] = addr;
    }

    m_dirty = true;
}

void RecoveryMenu::FinishWipe(bool ok, const char* msg) noexcept
{
    m_wipe.inProgress = false;
    m_wipe.done = true;
    m_wipe.hasError = !ok;

    const char* fallback = ok ? "DONE" : "FAILED";
    CopyString(m_wipe.statusMessage, sizeof(m_wipe.statusMessage), msg ? msg : fallback);
    m_dirty = true;
}

bool RecoveryMenu::ConsumeDirty() noexcept
{
    const bool wasDirty = m_dirty;
    m_dirty = false;
    return wasDirty;
}

bool RecoveryMenu::CanSwitchInactiveSlot() const noexcept
{
    if (!m_otaValid)
    {
        return false;
    }

    const usize inactiveIdx = (m_ota.active_slot == BootSlotId::SlotB) ? 0 : 1;
    return m_ota.slots[inactiveIdx].is_bootable();
}

bool RecoveryMenu::CanInstallSdUpdate() const noexcept
{
    return m_sd.sd_mounted && m_sd.package_present && m_sd.package_size_bytes > 0 &&
           m_sd.package_size_bytes <= kMaxKernelImageBytes && m_sd.sha256_match &&
           m_sd.signature_verified;
}

RecoveryActionRequest RecoveryMenu::HandleInput(const BootInputEvent& ev) noexcept
{
    RecoveryActionRequest none{};

    if (ev.key == BootInputKey::None)
    {
        return none;
    }

    // Swallow the key held during Recovery entry until it is released.
    if (m_swallowUntilRelease)
    {
        if (!ev.pressed)
        {
            m_swallowUntilRelease = false;
        }
        return none;
    }

    // Lock out navigation while an erase pass is running.
    if (m_screen == RecoveryScreenId::WipeProgress && m_wipe.inProgress)
    {
        return none;
    }

    if (!ev.pressed)
    {
        if (ev.key == m_heldRepeatKey)
        {
            m_heldRepeatKey = BootInputKey::None;
            m_nextRepeatMs = 0;
        }
        return none;
    }

    if (ev.key == BootInputKey::Up || ev.key == BootInputKey::Down)
    {
        const i32 delta = (ev.key == BootInputKey::Down) ? 1 : -1;
        MoveSelection(delta);

        if (!ev.repeated)
        {
            m_heldRepeatKey = ev.key;
            m_nextRepeatMs = ev.timestampMs + kMenuRepeatInitialDelayMs;
        }
        return none;
    }

    // Non-navigation keys never auto-repeat.
    if (ev.repeated)
    {
        return none;
    }

    switch (ev.key)
    {
    case BootInputKey::Left:
    case BootInputKey::Back:
        return HandleBack();

    case BootInputKey::Right:
        HandleRight();
        return none;

    case BootInputKey::Click:
    case BootInputKey::Enter:
        return HandleSelect();

    default:
        return none;
    }
}

void RecoveryMenu::Tick(u32 nowMs) noexcept
{
    if (m_heldRepeatKey == BootInputKey::None || m_swallowUntilRelease)
    {
        return;
    }

    if (m_screen == RecoveryScreenId::WipeProgress && m_wipe.inProgress)
    {
        return;
    }

    if (static_cast<i32>(nowMs - m_nextRepeatMs) >= 0)
    {
        const i32 delta = (m_heldRepeatKey == BootInputKey::Down) ? 1 : -1;
        MoveSelection(delta);
        m_nextRepeatMs = nowMs + kMenuRepeatIntervalMs;
    }
}

void RecoveryMenu::MoveSelection(i32 delta) noexcept
{
    if (m_screen == RecoveryScreenId::RecoveryMain)
    {
        const i32 next = static_cast<i32>(m_selectedRow) + delta;
        if (next >= 0 && next < static_cast<i32>(kMainMenuItemCount))
        {
            m_selectedRow = static_cast<u8>(next);
            m_mainCursor = m_selectedRow;
            m_dirty = true;
        }
        return;
    }

    if (m_screen == RecoveryScreenId::WipeConfirm)
    {
        const i32 next = static_cast<i32>(m_selectedRow) + delta;
        if (next >= 0 && next <= 2)
        {
            m_selectedRow = static_cast<u8>(next);
            m_dirty = true;
        }
        return;
    }

    if (m_screen == RecoveryScreenId::SlotManager && m_otaValid)
    {
        const i32 next = static_cast<i32>(m_selectedRow) + delta;
        if (next >= 0 && next <= 3)
        {
            m_selectedRow = static_cast<u8>(next);
            m_dirty = true;
        }
        return;
    }

    if (m_screen == RecoveryScreenId::CrashLogs)
    {
        const i32 next = static_cast<i32>(m_logScroll) + delta;
        if (next >= 0 && next < static_cast<i32>(kBootEventLogCapacity))
        {
            m_logScroll = static_cast<u16>(next);
            m_dirty = true;
        }
    }
}

void RecoveryMenu::HandleRight() noexcept
{
    // Right opens informational submenus only; never runs destructive actions.
    if (m_screen != RecoveryScreenId::RecoveryMain)
    {
        return;
    }

    m_mainCursor = m_selectedRow;

    switch (m_selectedRow)
    {
    case 2:
        ShowScreen(RecoveryScreenId::ApplyUpdateSd);
        break;
    case 3:
        ShowScreen(RecoveryScreenId::SlotManager);
        break;
    case 5:
        ShowScreen(RecoveryScreenId::WipeConfirm);
        break;
    case 6:
        ShowScreen(RecoveryScreenId::CrashLogs);
        break;
    case 8:
        ShowScreen(RecoveryScreenId::SecurityLockdown);
        break;
    default:
        break;
    }
}

RecoveryActionRequest RecoveryMenu::HandleSelect() noexcept
{
    RecoveryActionRequest req{};

    if (m_screen == RecoveryScreenId::WipeProgress)
    {
        if (!m_wipe.inProgress)
        {
            ReturnToMainMenu();
        }
        return req;
    }

    if (m_screen == RecoveryScreenId::RecoveryMain)
    {
        m_mainCursor = m_selectedRow;
        m_dirty = true;

        switch (m_selectedRow)
        {
        case 0:
            req.kind = RecoveryActionKind::RebootSystem;
            break;
        case 1:
            req.kind = RecoveryActionKind::EnterFastbootMode;
            break;
        case 2:
            ShowScreen(RecoveryScreenId::ApplyUpdateSd);
            break;
        case 3:
            ShowScreen(RecoveryScreenId::SlotManager);
            break;
        case 4:
            req.kind = RecoveryActionKind::ExecuteWipeXip;
            break;
        case 5:
            ShowScreen(RecoveryScreenId::WipeConfirm);
            break;
        case 6:
            ShowScreen(RecoveryScreenId::CrashLogs);
            break;
        case 7:
            req.kind = RecoveryActionKind::RescueMassStorage;
            break;
        case 8:
            ShowScreen(RecoveryScreenId::SecurityLockdown);
            break;
        case 9:
            req.kind = RecoveryActionKind::PowerOff;
            break;
        default:
            break;
        }
        return req;
    }

    if (m_screen == RecoveryScreenId::WipeConfirm)
    {
        if (m_selectedRow == 0)
        {
            m_scrubSd = !m_scrubSd;
            m_dirty = true;
        }
        else if (m_selectedRow == 1)
        {
            m_scrubSd = false;
            ReturnToMainMenu();
        }
        else
        {
            req.kind = RecoveryActionKind::ExecuteFactoryReset;
            req.scrubSd = m_scrubSd;
        }
        return req;
    }

    if (m_screen == RecoveryScreenId::ApplyUpdateSd)
    {
        if (CanInstallSdUpdate())
        {
            req.kind = RecoveryActionKind::InstallSdUpdate;
        }
        return req;
    }

    if (m_screen == RecoveryScreenId::SlotManager)
    {
        if (!m_otaValid || m_selectedRow == 3)
        {
            ReturnToMainMenu();
            return req;
        }

        const usize activeIdx = (m_ota.active_slot == BootSlotId::SlotB) ? 1 : 0;
        const usize inactiveIdx = activeIdx ^ 1;
        const BootSlotId inactiveSlot = (inactiveIdx == 0) ? BootSlotId::SlotA : BootSlotId::SlotB;

        if (m_selectedRow == 0 && CanSwitchInactiveSlot())
        {
            req.kind = RecoveryActionKind::SwitchSlot;
            req.targetSlot = inactiveSlot;
        }
        else if (m_selectedRow == 1 &&
                 m_ota.slots[activeIdx].health_state == BootSlotHealthState::PendingVerify)
        {
            req.kind = RecoveryActionKind::ConfirmActiveSlot;
            req.targetSlot = m_ota.active_slot;
        }
        else if (m_selectedRow == 2 && CanSwitchInactiveSlot())
        {
            req.kind = RecoveryActionKind::MarkActiveBad;
            req.targetSlot = m_ota.active_slot;
        }
        return req;
    }

    if (m_screen == RecoveryScreenId::SecurityLockdown)
    {
        if (m_pendingUnlockConfirm)
        {
            m_pendingUnlockConfirm = false;
            req.kind = RecoveryActionKind::ConfirmPhysicalUnlock;
            m_dirty = true;
            return req;
        }

        const LockdownEvaluation eval = LockdownGuard::Evaluate(m_security, m_bcb);
        if (!eval.effective_locked_status)
        {
            req.kind = RecoveryActionKind::AttemptLockdown;
            m_dirty = true;
        }
        return req;
    }

    if (m_screen == RecoveryScreenId::CrashLogs)
    {
        ReturnToMainMenu();
    }

    return req;
}

RecoveryActionRequest RecoveryMenu::HandleBack() noexcept
{
    RecoveryActionRequest req{};

    if (m_screen == RecoveryScreenId::WipeProgress)
    {
        if (!m_wipe.inProgress)
        {
            ReturnToMainMenu();
        }
        return req;
    }

    if (m_screen == RecoveryScreenId::WipeConfirm)
    {
        m_scrubSd = false;
        ReturnToMainMenu();
        return req;
    }

    if (m_screen == RecoveryScreenId::FastbootFlashing)
    {
        ShowScreen(RecoveryScreenId::FastbootIdle);
        return req;
    }

    if (m_screen == RecoveryScreenId::SecurityLockdown && m_pendingUnlockConfirm)
    {
        m_pendingUnlockConfirm = false;
        req.kind = RecoveryActionKind::CancelPhysicalUnlock;
        m_dirty = true;
        return req;
    }

    if (m_screen != RecoveryScreenId::RecoveryMain && m_screen != RecoveryScreenId::FastbootIdle)
    {
        ReturnToMainMenu();
    }

    return req;
}

void RecoveryMenu::ReturnToMainMenu() noexcept
{
    m_screen = RecoveryScreenId::RecoveryMain;
    m_selectedRow = m_mainCursor;
    m_dirty = true;
}

} // namespace gbx::bootloader
