/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   FastbootCommands.cpp
 *
 * Fastboot erase, set_active, RAM boot, and OEM unlock/lock/wipe handlers.
 * Enforces LockdownGuard policy and physical confirmation before unlocking.
 */
#include "gbx/Bootloader/FastbootProtocol.hpp"

#include <cstring>

#include "gbx/Bootloader/LockdownPolicy.hpp"

namespace gbx::bootloader
{

namespace
{

const char* TryPrepareOemUnlock(BootMetadataStore& store, bool& alreadyUnlocked) noexcept
{
    BootControlBlock bcb{};
    if (!store.LoadControlBlock(bcb))
    {
        bcb = BootMetadataStore::DefaultControlBlock();
    }

    if (bcb.lock_state == BootloaderLockState::DevUnlocked)
    {
        alreadyUnlocked = true;
        return nullptr;
    }

    alreadyUnlocked = false;
    bcb.flags |= kBcbFlagPendingWipeOnUnlock;
    if (!store.CommitControlBlock(bcb).is_ok())
    {
        return "metadata commit failed";
    }
    return nullptr;
}

const char* TryApplyOemLock(BootMetadataStore& store, const ISecurityHardware& security) noexcept
{
    BootControlBlock bcb{};
    if (!store.LoadControlBlock(bcb))
    {
        bcb = BootMetadataStore::DefaultControlBlock();
    }

    const char* reason = nullptr;
    if (!LockdownGuard::RequestLock(bcb, security.ReadSnapshot(), reason))
    {
        return reason ? reason : "production requirements not met";
    }

    if (!store.CommitControlBlock(bcb).is_ok())
    {
        return "metadata commit failed";
    }
    return nullptr;
}

} // namespace

void FastbootServer::HandleErase(const char* partName) noexcept
{
    m_ui.activeOperation = FastbootOperationKind::Erase;
    CopyString(m_ui.targetLabel, sizeof(m_ui.targetLabel), partName);
    SetCommandText("$ fastboot erase ", partName);
    MarkDirty();

    const BootPartitionEntry* part = FindPartitionByName(partName);
    if (!part)
    {
        FailOperation("unknown partition");
        return;
    }

    BootControlBlock bcb{};
    if (!m_store.LoadControlBlock(bcb))
    {
        bcb = BootMetadataStore::DefaultControlBlock();
    }

    if (!LockdownGuard::CanErase(part->id, bcb.lock_state))
    {
        FailOperation("partition erase blocked by policy");
        return;
    }

    if (!ErasePartitionRange(*part).is_ok())
    {
        FailOperation("erase failed");
        return;
    }

    if (part->id == BootPartitionId::KernelSlotA || part->id == BootPartitionId::KernelSlotB)
    {
        BootOtaMetadata meta{};
        if (m_store.LoadOta(meta))
        {
            const usize idx = (part->id == BootPartitionId::KernelSlotB) ? 1 : 0;
            meta.slots[idx] = BootSlotRecord{};
            if (!m_store.CommitOta(meta).is_ok())
            {
                FailOperation("metadata commit failed");
                return;
            }
        }
    }

    m_ui.activeOperation = FastbootOperationKind::None;
    SetStatus("OKAY");
    MarkDirty();
    SendOkay();
}

void FastbootServer::HandleSetActive(const char* slotName) noexcept
{
    m_ui.activeOperation = FastbootOperationKind::SetActive;

    BootSlotId target = BootSlotId::SlotA;
    if (std::strcmp(slotName, "a") == 0 || std::strcmp(slotName, "A") == 0)
    {
        target = BootSlotId::SlotA;
    }
    else if (std::strcmp(slotName, "b") == 0 || std::strcmp(slotName, "B") == 0)
    {
        target = BootSlotId::SlotB;
    }
    else
    {
        FailOperation("invalid slot");
        return;
    }

    BootOtaMetadata meta{};
    if (!m_store.LoadOta(meta))
    {
        FailOperation("invalid boot_meta");
        return;
    }

    const usize idx = (target == BootSlotId::SlotB) ? 1 : 0;
    if (!meta.slots[idx].is_bootable())
    {
        FailOperation("slot not bootable");
        return;
    }

    meta.active_slot = target;
    if (!m_store.CommitOta(meta).is_ok())
    {
        FailOperation("metadata commit failed");
        return;
    }

    m_ui.activeOperation = FastbootOperationKind::None;
    SetStatus("OKAY");
    MarkDirty();
    SendOkay();
}

void FastbootServer::HandleBoot() noexcept
{
    m_ui.activeOperation = FastbootOperationKind::Boot;

    if (!m_downloadReady || !m_staging || m_downloadExpected == 0)
    {
        FailOperation("no staged image");
        return;
    }

    if (m_downloadExpected > m_actions.AvailablePsramBytes())
    {
        FailOperation("image exceeds available PSRAM");
        return;
    }

    BootControlBlock bcb{};
    if (!m_store.LoadControlBlock(bcb))
    {
        bcb = BootMetadataStore::DefaultControlBlock();
    }

    usize bootLen = m_downloadExpected;
    if (bcb.lock_state == BootloaderLockState::ProductionLockdown)
    {
        const SignatureCheckResult sig = VerifySignaturePolicy(m_staging, m_downloadExpected, bcb,
                                                               m_verifier, &bootLen, nullptr);
        if (sig != SignatureCheckResult::Verified)
        {
            FailOperation(SignatureErrorMessage(sig));
            return;
        }
    }

    SendOkay("booting");
    if (!m_actions.BootFromRam(m_staging, bootLen).is_ok())
    {
        FailOperation("boot from ram failed");
        return;
    }

    m_ui.activeOperation = FastbootOperationKind::None;
}

void FastbootServer::HandleOem(const char* args) noexcept
{
    TextBuffer<kFastbootMaxCommandBytes> cmd(args);

    if (cmd.Equals("unlock"))
    {
        m_ui.activeOperation = FastbootOperationKind::OemUnlock;
        bool alreadyUnlocked = false;
        if (const char* err = TryPrepareOemUnlock(m_store, alreadyUnlocked); err != nullptr)
        {
            FailOperation(err);
            return;
        }
        if (alreadyUnlocked)
        {
            m_ui.activeOperation = FastbootOperationKind::None;
            SendOkay("already unlocked");
            return;
        }
        m_ui.pendingUnlockConfirm = true;
        SetStatus("CONFIRM ON DEVICE");
        MarkDirty();
        SendInfo("Confirm unlock with Trackball click on device");
        SendOkay("awaiting physical confirmation");
        m_ui.activeOperation = FastbootOperationKind::None;
        return;
    }

    if (cmd.Equals("lock"))
    {
        m_ui.activeOperation = FastbootOperationKind::OemLock;
        if (const char* err = TryApplyOemLock(m_store, m_security); err != nullptr)
        {
            FailOperation(err);
            return;
        }
        m_ui.activeOperation = FastbootOperationKind::None;
        SetStatus("LOCKED");
        MarkDirty();
        SendOkay("locked");
        return;
    }

    if (cmd.Equals("wipe-data"))
    {
        m_ui.activeOperation = FastbootOperationKind::OemWipeData;
        const Status st = WipeUserData();
        m_ui.activeOperation = FastbootOperationKind::None;
        if (!st.is_ok())
        {
            SendFail("wipe-data failed");
            return;
        }
        SetStatus("OKAY");
        MarkDirty();
        SendOkay();
        return;
    }

    if (cmd.Equals("recovery"))
    {
        m_ui.activeOperation = FastbootOperationKind::OemRecovery;
        HandleRebootRequest(BootRequestMode::Recovery, FastbootPendingReboot::Recovery,
                            "rebooting to recovery");
        m_ui.activeOperation = FastbootOperationKind::None;
        return;
    }

    SendFail("unknown oem command");
}

void FastbootServer::ConfirmPhysicalUnlock() noexcept
{
    if (!m_ui.pendingUnlockConfirm)
    {
        return;
    }

    BootControlBlock bcb{};
    if (!m_store.LoadControlBlock(bcb))
    {
        bcb = BootMetadataStore::DefaultControlBlock();
    }

    UnlockFlowState flow;
    flow.Begin(bcb);
    if (!flow.ConfirmPhysical(bcb).is_ok())
    {
        return;
    }

    const bool wipeOk = WipeUserData().is_ok();
    if (!flow.CompleteAfterWipe(bcb, wipeOk).is_ok())
    {
        return;
    }

    // Require a valid metadata commit before clearing unlock UI state.
    if (!m_store.CommitControlBlock(bcb).is_ok())
    {
        FailOperation("metadata commit failed");
        return;
    }
    m_ui.pendingUnlockConfirm = false;
    SetStatus("DEV UNLOCKED");
    MarkDirty();
}

void FastbootServer::CancelPhysicalUnlock() noexcept
{
    if (!m_ui.pendingUnlockConfirm)
    {
        return;
    }

    BootControlBlock bcb{};
    if (m_store.LoadControlBlock(bcb))
    {
        UnlockFlowState flow;
        flow.Begin(bcb);
        flow.Cancel(bcb);
        // Require a valid metadata commit before clearing unlock UI state.
        if (!m_store.CommitControlBlock(bcb).is_ok())
        {
            m_actions.LogLine("[Fastboot] Warning: failed to commit unlock cancel");
        }
    }

    m_ui.pendingUnlockConfirm = false;
    SetStatus("UNLOCK CANCELED");
    MarkDirty();
}

} // namespace gbx::bootloader
