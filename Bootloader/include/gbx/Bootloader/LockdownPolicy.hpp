/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   LockdownPolicy.hpp
 *
 * Production lockdown evaluation, physical-confirmation unlock state machine,
 * and partition flash/erase authorization rules. Never reports LOCKED unless
 * both BCB policy and all 5 hardware security requirements are satisfied.
 */
#pragma once

#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Bootloader/BootPartitionTable.hpp"
#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader
{

/// Detailed result of evaluating BCB lock policy against hardware security fuses.
struct LockdownEvaluation
{
    bool bcb_requests_lockdown{false};
    bool secure_boot_v2_enabled{false};
    bool flash_encryption_xts_aes256{false};
    bool efuse_anti_rollback_set{false};
    bool efuse_hmac_slot_present{false};
    bool owner_ed25519_key_set{false};
    bool all_production_requirements_met{false};
    bool effective_locked_status{false};
    u8 met_count{0};
};

/// State machine enforcing physical confirmation and mandatory data wipe on unlock.
class UnlockFlowState
{
public:
    enum class Phase : u8
    {
        Idle = 0,
        AwaitingPhysicalConfirm = 1,
        WipingData = 2,
        Unlocked = 3,
        Canceled = 4,
    };

    void Begin(BootControlBlock& bcb) noexcept;
    [[nodiscard]] Status ConfirmPhysical(BootControlBlock& bcb) noexcept;
    [[nodiscard]] Status CompleteAfterWipe(BootControlBlock& bcb, bool wipeSucceeded) noexcept;
    void Cancel(BootControlBlock& bcb) noexcept;

    Phase CurrentPhase() const noexcept { return m_phase; }
    bool IsAwaitingConfirm() const noexcept { return m_phase == Phase::AwaitingPhysicalConfirm; }
    bool IsUnlocked() const noexcept { return m_phase == Phase::Unlocked; }

private:
    Phase m_phase{Phase::Idle};
};

/// Stateless policy guard controlling lock transitions and flash/erase access.
class LockdownGuard
{
public:
    static LockdownEvaluation Evaluate(const HardwareSecuritySnapshot& hw,
                                       const BootControlBlock& bcb) noexcept;

    static const char* StatusLabel(const LockdownEvaluation& eval) noexcept;

    static bool CanFlash(BootPartitionId id, BootloaderLockState lockState, bool sigOk) noexcept;

    static bool CanErase(BootPartitionId id, BootloaderLockState lockState) noexcept;

    static bool RequestLock(BootControlBlock& bcb, const HardwareSecuritySnapshot& hw,
                            const char*& outReason) noexcept;
};

} // namespace gbx::bootloader
