/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   RecoveryMenuActions.cpp
 *
 * Input event handling and action dispatch for RecoveryMenu. Maps directional
 * trackball/key navigation, submenu entry, confirmation, and back transitions
 * while gating destructive actions behind explicit selection.
 */
#include "gbx/Bootloader/RecoveryMenuModel.hpp"

#include "gbx/Bootloader/LockdownPolicy.hpp"

namespace gbx::bootloader
{

namespace
{

struct MainMenuOutcome
{
    RecoveryActionKind action{RecoveryActionKind::None};
    bool openScreen{false};
    RecoveryScreenId nextScreen{RecoveryScreenId::RecoveryMain};
};

MainMenuOutcome ResolveMainMenuRow(u8 row) noexcept
{
    MainMenuOutcome out{};
    switch (row)
    {
    case 0:
        out.action = RecoveryActionKind::RebootSystem;
        break;
    case 1:
        out.action = RecoveryActionKind::EnterFastbootMode;
        break;
    case 2:
        out.openScreen = true;
        out.nextScreen = RecoveryScreenId::ApplyUpdateSd;
        break;
    case 3:
        out.openScreen = true;
        out.nextScreen = RecoveryScreenId::SlotManager;
        break;
    case 4:
        out.action = RecoveryActionKind::ExecuteWipeXip;
        break;
    case 5:
        out.openScreen = true;
        out.nextScreen = RecoveryScreenId::WipeConfirm;
        break;
    case 6:
        out.openScreen = true;
        out.nextScreen = RecoveryScreenId::CrashLogs;
        break;
    case 7:
        out.action = RecoveryActionKind::RescueMassStorage;
        break;
    case 8:
        out.openScreen = true;
        out.nextScreen = RecoveryScreenId::SecurityLockdown;
        break;
    case 9:
        out.action = RecoveryActionKind::PowerOff;
        break;
    default:
        break;
    }
    return out;
}

RecoveryActionRequest ResolveSlotManagerRow(u8 row, const BootOtaMetadata& ota,
                                            bool canSwitch) noexcept
{
    RecoveryActionRequest req{};
    const usize activeIdx = (ota.active_slot == BootSlotId::SlotB) ? 1 : 0;
    const usize inactiveIdx = activeIdx ^ 1;
    const BootSlotId inactiveSlot = (inactiveIdx == 0) ? BootSlotId::SlotA : BootSlotId::SlotB;

    if (row == 0 && canSwitch)
    {
        req.kind = RecoveryActionKind::SwitchSlot;
        req.targetSlot = inactiveSlot;
    }
    else if (row == 1 && ota.slots[activeIdx].health_state == BootSlotHealthState::PendingVerify)
    {
        req.kind = RecoveryActionKind::ConfirmActiveSlot;
        req.targetSlot = ota.active_slot;
    }
    else if (row == 2 && canSwitch)
    {
        req.kind = RecoveryActionKind::MarkActiveBad;
        req.targetSlot = ota.active_slot;
    }
    return req;
}

RecoveryActionRequest ResolveSecuritySelect(bool& pendingUnlockConfirm,
                                            const HardwareSecuritySnapshot& security,
                                            const BootControlBlock& bcb, bool& dirty) noexcept
{
    RecoveryActionRequest req{};
    if (pendingUnlockConfirm)
    {
        pendingUnlockConfirm = false;
        req.kind = RecoveryActionKind::ConfirmPhysicalUnlock;
        dirty = true;
        return req;
    }
    const LockdownEvaluation eval = LockdownGuard::Evaluate(security, bcb);
    if (!eval.effective_locked_status)
    {
        req.kind = RecoveryActionKind::AttemptLockdown;
        dirty = true;
    }
    return req;
}

} // namespace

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

void RecoveryMenu::HandleRight() noexcept
{
    // Right opens informational submenus only; never runs destructive actions.
    if (m_screen != RecoveryScreenId::RecoveryMain)
    {
        return;
    }

    m_mainCursor = m_selectedRow;
    const MainMenuOutcome outcome = ResolveMainMenuRow(m_selectedRow);
    if (outcome.openScreen)
    {
        ShowScreen(outcome.nextScreen);
    }
}

RecoveryActionRequest RecoveryMenu::HandleSelect() noexcept
{
    RecoveryActionRequest req{};

    if (m_screen == RecoveryScreenId::RecoveryMain)
    {
        m_mainCursor = m_selectedRow;
        m_dirty = true;
        const MainMenuOutcome outcome = ResolveMainMenuRow(m_selectedRow);
        if (outcome.openScreen)
        {
            ShowScreen(outcome.nextScreen);
        }
        else
        {
            req.kind = outcome.action;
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
    if (m_screen == RecoveryScreenId::SlotManager)
    {
        if (!m_otaValid || m_selectedRow == 3)
        {
            ReturnToMainMenu();
            return req;
        }
        return ResolveSlotManagerRow(m_selectedRow, m_ota, CanSwitchInactiveSlot());
    }
    if (m_screen == RecoveryScreenId::SecurityLockdown)
    {
        return ResolveSecuritySelect(m_pendingUnlockConfirm, m_security, m_bcb, m_dirty);
    }
    if (m_screen == RecoveryScreenId::ApplyUpdateSd && CanInstallSdUpdate())
    {
        req.kind = RecoveryActionKind::InstallSdUpdate;
    }
    else if (m_screen == RecoveryScreenId::CrashLogs ||
             (m_screen == RecoveryScreenId::WipeProgress && !m_wipe.inProgress))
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

    // Back cancels a pending unlock confirmation before exiting the screen.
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

} // namespace gbx::bootloader
