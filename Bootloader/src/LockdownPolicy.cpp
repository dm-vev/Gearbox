/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   LockdownPolicy.cpp
 *
 * Implementation of LockdownGuard policy checks and UnlockFlowState transitions.
 * Protects bootloader, metadata, and recovery partitions from unauthorized
 * modification and refuses unlock if mandatory user-data wipe fails.
 */
#include "gbx/Bootloader/LockdownPolicy.hpp"

namespace gbx::bootloader
{

void UnlockFlowState::Begin(BootControlBlock& bcb) noexcept
{
    if (bcb.lock_state == BootloaderLockState::DevUnlocked)
    {
        m_phase = Phase::Unlocked;
        return;
    }

    m_phase = Phase::AwaitingPhysicalConfirm;
}

Status UnlockFlowState::ConfirmPhysical(BootControlBlock& bcb) noexcept
{
    if (m_phase != Phase::AwaitingPhysicalConfirm)
    {
        return StatusCode::InvalidState;
    }

    bcb.flags |= kBcbFlagPendingWipeOnUnlock;
    bcb.UpdateCrc32();
    m_phase = Phase::WipingData;
    return Status::ok();
}

Status UnlockFlowState::CompleteAfterWipe(BootControlBlock& bcb, bool wipeSucceeded) noexcept
{
    if (m_phase != Phase::WipingData)
    {
        return StatusCode::InvalidState;
    }

    if (!wipeSucceeded)
    {
        // Keep production lockdown active if the mandatory data wipe failed.
        return StatusCode::InputOutputError;
    }

    bcb.lock_state = BootloaderLockState::DevUnlocked;
    bcb.flags &= ~kBcbFlagPendingWipeOnUnlock;
    bcb.UpdateCrc32();
    m_phase = Phase::Unlocked;
    return Status::ok();
}

void UnlockFlowState::Cancel(BootControlBlock& bcb) noexcept
{
    bcb.flags &= ~kBcbFlagPendingWipeOnUnlock;
    bcb.UpdateCrc32();
    m_phase = Phase::Canceled;
}

LockdownEvaluation LockdownGuard::Evaluate(const HardwareSecuritySnapshot& hw,
                                           const BootControlBlock& bcb) noexcept
{
    LockdownEvaluation eval{};
    eval.bcb_requests_lockdown = (bcb.lock_state == BootloaderLockState::ProductionLockdown);
    eval.secure_boot_v2_enabled = hw.secure_boot_v2_enabled;
    eval.flash_encryption_xts_aes256 = hw.flash_encryption_xts_aes256;
    eval.efuse_anti_rollback_set = (hw.efuse_anti_rollback_version > 0);
    eval.efuse_hmac_slot_present = hw.efuse_hmac_slot_present;
    eval.owner_ed25519_key_set = hw.owner_ed25519_key_set;

    u8 count = 0;
    if (eval.secure_boot_v2_enabled)
    {
        ++count;
    }
    if (eval.flash_encryption_xts_aes256)
    {
        ++count;
    }
    if (eval.efuse_anti_rollback_set)
    {
        ++count;
    }
    if (eval.efuse_hmac_slot_present)
    {
        ++count;
    }
    if (eval.owner_ed25519_key_set)
    {
        ++count;
    }

    eval.met_count = count;
    eval.all_production_requirements_met = (count == 5);

    // Never report LOCKED unless both BCB lockdown and all 5 hardware requirements hold.
    eval.effective_locked_status =
        eval.bcb_requests_lockdown && eval.all_production_requirements_met;
    return eval;
}

const char* LockdownGuard::StatusLabel(const LockdownEvaluation& eval) noexcept
{
    return eval.effective_locked_status ? "LOCKED" : "DEV UNLOCKED";
}

bool LockdownGuard::CanFlash(BootPartitionId id, BootloaderLockState lockState, bool sigOk) noexcept
{
    // The 2nd-stage bootloader partition is never flashable over Fastboot.
    if (id == BootPartitionId::Bootloader)
    {
        return false;
    }

    if (lockState == BootloaderLockState::ProductionLockdown)
    {
        if (id == BootPartitionId::PartitionTableMeta)
        {
            return false;
        }
        return sigOk;
    }

    return id == BootPartitionId::KernelSlotA || id == BootPartitionId::KernelSlotB ||
           id == BootPartitionId::Recovery || id == BootPartitionId::LittleFsConfig ||
           id == BootPartitionId::FlashXipCache || id == BootPartitionId::PartitionTableMeta;
}

bool LockdownGuard::CanErase(BootPartitionId id, BootloaderLockState lockState) noexcept
{
    if (id == BootPartitionId::Bootloader || id == BootPartitionId::PartitionTableMeta ||
        id == BootPartitionId::Recovery)
    {
        return false;
    }

    if (lockState == BootloaderLockState::ProductionLockdown)
    {
        return id == BootPartitionId::LittleFsConfig || id == BootPartitionId::FlashXipCache;
    }

    return id == BootPartitionId::KernelSlotA || id == BootPartitionId::KernelSlotB ||
           id == BootPartitionId::LittleFsConfig || id == BootPartitionId::FlashXipCache;
}

bool LockdownGuard::RequestLock(BootControlBlock& bcb, const HardwareSecuritySnapshot& hw,
                                const char*& outReason) noexcept
{
    BootControlBlock candidate = bcb;
    candidate.lock_state = BootloaderLockState::ProductionLockdown;

    const LockdownEvaluation eval = Evaluate(hw, candidate);
    if (!eval.all_production_requirements_met)
    {
        outReason = "production requirements not met";
        return false;
    }

    bcb.lock_state = BootloaderLockState::ProductionLockdown;
    bcb.flags &= ~kBcbFlagPendingWipeOnUnlock;
    bcb.UpdateCrc32();
    outReason = "ok";
    return true;
}

} // namespace gbx::bootloader
