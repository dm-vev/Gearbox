/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   BootDecisionEngine.cpp
 *
 * Implementation of Stage-2 `BootSelector` policy evaluation, one-shot BCB latch
 * consumption, A/B OTA rollback accounting, and persistent flash event auditing.
 *
 * Design notes:
 *   - All flash mutations (clearing one-shot latches, updating trial counters)
 *     commit BEFORE control leaves Stage-2 so an unexpected power cut or kernel
 *     fault on the upcoming boot cannot cause an infinite recovery/fastboot loop
 *     or bypass the bounded rollback guard.
 *   - Every method runs in bounded time and stack space with zero dynamic allocation.
 */

#include "gbx/Bootloader/BootDecisionEngine.hpp"

namespace gbx::bootloader
{

namespace
{

/// @brief Compact transition target state values recorded in `BootEventRecord::to_state`.
constexpr u8 kEventStateNone = 0U;
constexpr u8 kEventStateRecovery = 1U;
constexpr u8 kEventStateFastboot = 2U;
constexpr u8 kEventStateFactoryReset = 3U;
constexpr u8 kEventStateMetadataInvalid = 4U;

/// @brief Bitmask truncating raw SoC reset-cause register values to the 8-bit log wire field.
constexpr u32 kResetReasonByteMask = 0xFFU;

} // namespace

BootSelector::BootSelector(IBootFlashStorage& flash) noexcept
    : m_store(flash)
{
}

const BootPartitionEntry* BootSelector::PartitionForSlot(BootSlotId slot) noexcept
{
    // Map each logical A/B or Recovery slot to its fixed entry in the Flash partition table.
    switch (slot)
    {
    case BootSlotId::SlotA:
        return find_partition(BootPartitionId::KernelSlotA);
    case BootSlotId::SlotB:
        return find_partition(BootPartitionId::KernelSlotB);
    case BootSlotId::Recovery:
        return find_partition(BootPartitionId::Recovery);
    }

    return nullptr;
}

void BootSelector::RecordEvent(u64 seq, u8 slot, u8 fromState, u8 toState, u32 resetReason,
                               u32 detailCode) noexcept
{
    // Start from a clean ring buffer if this is a fresh flash chip or the previous log was corrupt.
    BootEventLog log{};
    if (!m_store.LoadEventLog(log))
    {
        log = BootMetadataStore::EmptyEventLog();
    }

    BootEventRecord rec{};
    rec.sequence_number = seq;
    rec.slot = slot;
    rec.from_state = fromState;
    rec.to_state = toState;
    rec.reset_reason = static_cast<u8>(resetReason & kResetReasonByteMask);
    rec.detail_code = detailCode;

    // Event logging is strictly best-effort diagnostics; do not abort boot if flash append fails.
    if (!m_store.AppendEvent(log, rec).is_ok())
    {
        return;
    }
}

BootDecision BootSelector::HandleOneShotRequest(BootControlBlock& bcb, BootOtaMetadata& meta,
                                                bool metaOk, u32 resetReason) noexcept
{
    BootDecision decision{};
    decision.target = BootSlotId::Recovery;
    decision.control_block_valid = true;
    decision.metadata_valid = metaOk;

    // Capture the requested mode, then immediately reset the BCB latch back to Normal on flash so
    // the next reboot returns to normal OS startup instead of looping into Recovery/Fastboot.
    const BootRequestMode req = bcb.request_mode;
    bcb.request_mode = BootRequestMode::Normal;
    bcb.last_reset_reason = resetReason;
    if (!m_store.CommitControlBlock(bcb).is_ok())
    {
        decision.control_block_valid = false;
    }

    // Also clear any pending OTA metadata recovery latch to avoid a second redundant Recovery boot.
    if (metaOk && meta.recovery_requested != 0U)
    {
        meta.recovery_requested = 0U;
        if (!m_store.CommitOta(meta).is_ok())
        {
            decision.metadata_valid = false;
        }
    }

    if (!decision.control_block_valid || (metaOk && !decision.metadata_valid))
    {
        decision.reason = BootDecisionReason::PersistenceFailure;
        decision.reason_code = static_cast<u8>(decision.reason);
        return decision;
    }
    u8 toState = kEventStateRecovery;
    if (req == BootRequestMode::Fastboot)
    {
        decision.start_in_fastboot = true;
        decision.reason = BootDecisionReason::OneShotFastboot;
        toState = kEventStateFastboot;
    }
    else if (req == BootRequestMode::FactoryReset)
    {
        decision.factory_reset_requested = true;
        decision.reason = BootDecisionReason::OneShotFactoryReset;
        toState = kEventStateFactoryReset;
    }
    else
    {
        decision.reason = BootDecisionReason::OneShotRecovery;
    }

    decision.reason_code = static_cast<u8>(decision.reason);
    RecordEvent(bcb.sequence_number, static_cast<u8>(BootSlotId::Recovery), kEventStateNone,
                toState, resetReason, decision.reason_code);
    return decision;
}

BootDecision BootSelector::HandleMetadataBoot(BootOtaMetadata& meta, bool bcbOk,
                                              u32 resetReason) noexcept
{
    BootDecision decision{};
    decision.control_block_valid = bcbOk;
    decision.metadata_valid = true;

    // Snapshot pre-transition state so we can classify trial boots vs. automatic rollbacks.
    const u64 prevSeq = meta.sequence_number;
    const BootSlotId prevActive = meta.active_slot;
    const usize prevIdx = (prevActive == BootSlotId::SlotB) ? 1U : 0U;
    const BootSlotHealthState prevState = meta.slots[prevIdx].health_state;
    const bool wasRecoveryReq = (meta.recovery_requested != 0U);

    // Execute the pure A/B state machine: decrements trial attempts or rolls back if exhausted.
    meta.last_reset_reason = resetReason;
    const BootSlotId target = meta.select_boot_slot_and_record_attempt();
    decision.target = target;

    const BootSlotHealthState postState = meta.slots[prevIdx].health_state;
    const bool didRollback = (prevState == BootSlotHealthState::PendingVerify &&
                              postState == BootSlotHealthState::RolledBack);
    decision.rolled_back = didRollback;

    // Persist updated metadata only when the sequence number advanced (attempt/rollback/clear) to
    // avoid unnecessary flash erase cycles on routine confirmed boots.
    if (meta.sequence_number != prevSeq && !m_store.CommitOta(meta).is_ok())
    {
        decision.metadata_valid = false;
        decision.target = BootSlotId::Recovery;
        decision.rolled_back = false;
        decision.reason = BootDecisionReason::PersistenceFailure;
        decision.reason_code = static_cast<u8>(decision.reason);
        return decision;
    }

    // Classify the resulting transition and emit an audit event for non-trivial boot paths.
    if (wasRecoveryReq)
    {
        decision.reason = BootDecisionReason::MetadataRecoveryRequest;
        RecordEvent(meta.sequence_number, static_cast<u8>(BootSlotId::Recovery),
                    static_cast<u8>(prevState), kEventStateRecovery, resetReason,
                    static_cast<u8>(decision.reason));
    }
    else if (didRollback)
    {
        decision.reason = (target == BootSlotId::Recovery) ? BootDecisionReason::NoBootableSlot
                                                           : BootDecisionReason::RollbackFallback;
        RecordEvent(meta.sequence_number, static_cast<u8>(prevActive), static_cast<u8>(prevState),
                    static_cast<u8>(BootSlotHealthState::RolledBack), resetReason,
                    static_cast<u32>(target));
    }
    else if (target == BootSlotId::Recovery)
    {
        decision.reason = BootDecisionReason::NoBootableSlot;
        RecordEvent(meta.sequence_number, static_cast<u8>(BootSlotId::Recovery),
                    static_cast<u8>(prevState), kEventStateNone, resetReason,
                    static_cast<u8>(decision.reason));
    }
    else if (prevState == BootSlotHealthState::PendingVerify && target == prevActive)
    {
        decision.reason = BootDecisionReason::PendingTrialSlot;
        RecordEvent(meta.sequence_number, static_cast<u8>(target), static_cast<u8>(prevState),
                    static_cast<u8>(postState), resetReason,
                    meta.slots[prevIdx].remaining_boot_attempts);
    }
    else
    {
        decision.reason = (target != prevActive) ? BootDecisionReason::RollbackFallback
                                                 : BootDecisionReason::NormalSlot;
    }

    decision.reason_code = static_cast<u8>(decision.reason);
    return decision;
}

BootDecision BootSelector::SelectTarget(const BootTrackballState& tb, u32 resetReason) noexcept
{
    BootDecision decision{};
    decision.target = BootSlotId::Recovery;

    // Load both dual-copy control blocks independently; either may fail CRC on first flash or
    // power-interrupted updates without preventing safe fallback.
    BootControlBlock bcb{};
    const bool bcbOk = m_store.LoadControlBlock(bcb);
    decision.control_block_valid = bcbOk;

    BootOtaMetadata meta{};
    const bool metaOk = m_store.LoadOta(meta);
    decision.metadata_valid = metaOk;

    // Priority 1: Explicit one-shot software request stored in BCB by OS/Recovery.
    if (bcbOk && bcb.request_mode != BootRequestMode::Normal)
    {
        return HandleOneShotRequest(bcb, meta, metaOk, resetReason);
    }

    // Priority 2: Physical hardware chord held by user (Click -> Recovery, Down -> Fastboot).
    if (tb.click || tb.down)
    {
        decision.start_in_fastboot = !tb.click && tb.down;
        decision.reason = tb.click ? BootDecisionReason::TrackballRecovery
                                   : BootDecisionReason::TrackballFastboot;
        decision.reason_code = static_cast<u8>(decision.reason);
        RecordEvent(metaOk ? meta.sequence_number : 0U, static_cast<u8>(BootSlotId::Recovery),
                    kEventStateNone, tb.click ? kEventStateRecovery : kEventStateFastboot,
                    resetReason, decision.reason_code);
        return decision;
    }

    // Priority 3: Corrupt/missing OTA metadata always fails closed into Recovery UI.
    if (!metaOk)
    {
        decision.reason = BootDecisionReason::MetadataInvalid;
        decision.reason_code = static_cast<u8>(decision.reason);
        RecordEvent(0U, static_cast<u8>(BootSlotId::Recovery), kEventStateNone,
                    kEventStateMetadataInvalid, resetReason, decision.reason_code);
        return decision;
    }

    // Priority 4: Standard A/B OTA metadata evaluation and automatic trial rollback.
    return HandleMetadataBoot(meta, bcbOk, resetReason);
}

} // namespace gbx::bootloader
