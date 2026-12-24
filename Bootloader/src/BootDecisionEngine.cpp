#include "gbx/Bootloader/BootDecisionEngine.hpp"

namespace gbx::bootloader
{

BootSelector::BootSelector(IBootFlashStorage& flash) noexcept
    : m_store(flash)
{
}

const BootPartitionEntry* BootSelector::PartitionForSlot(BootSlotId slot) noexcept
{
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
    rec.reset_reason = static_cast<u8>(resetReason & 0xFF);
    rec.detail_code = detailCode;

    if (!m_store.AppendEvent(log, rec).is_ok())
    {
        return;
    }
}

BootDecision BootSelector::SelectTarget(const BootTrackballState& tb, u32 resetReason) noexcept
{
    BootDecision decision{};
    decision.target = BootSlotId::Recovery;

    BootControlBlock bcb{};
    const bool bcbOk = m_store.LoadControlBlock(bcb);
    decision.control_block_valid = bcbOk;

    BootOtaMetadata meta{};
    const bool metaOk = m_store.LoadOta(meta);
    decision.metadata_valid = metaOk;

    // 1. One-shot software request stored in BootControlBlock.
    if (bcbOk && bcb.request_mode != BootRequestMode::Normal)
    {
        const BootRequestMode req = bcb.request_mode;
        bcb.request_mode = BootRequestMode::Normal;
        bcb.last_reset_reason = resetReason;
        if (!m_store.CommitControlBlock(bcb).is_ok())
        {
            decision.control_block_valid = false;
        }

        if (metaOk && meta.recovery_requested != 0)
        {
            meta.recovery_requested = 0;
            if (!m_store.CommitOta(meta).is_ok())
            {
                decision.metadata_valid = false;
            }
        }

        u8 toState = 1;
        if (req == BootRequestMode::Fastboot)
        {
            decision.start_in_fastboot = true;
            decision.reason = BootDecisionReason::OneShotFastboot;
            toState = 2;
        }
        else if (req == BootRequestMode::FactoryReset)
        {
            decision.factory_reset_requested = true;
            decision.reason = BootDecisionReason::OneShotFactoryReset;
            toState = 3;
        }
        else
        {
            decision.reason = BootDecisionReason::OneShotRecovery;
        }

        decision.reason_code = static_cast<u8>(decision.reason);
        RecordEvent(bcb.sequence_number, static_cast<u8>(BootSlotId::Recovery), 0, toState,
                    resetReason, decision.reason_code);
        return decision;
    }

    // 2. Direct ESP32-S3 trackball GPIOs (no I2C keyboard boot combos).
    if (tb.click)
    {
        decision.reason = BootDecisionReason::TrackballRecovery;
        decision.reason_code = static_cast<u8>(decision.reason);
        RecordEvent(metaOk ? meta.sequence_number : 0, static_cast<u8>(BootSlotId::Recovery), 0, 1,
                    resetReason, decision.reason_code);
        return decision;
    }

    if (tb.down)
    {
        decision.start_in_fastboot = true;
        decision.reason = BootDecisionReason::TrackballFastboot;
        decision.reason_code = static_cast<u8>(decision.reason);
        RecordEvent(metaOk ? meta.sequence_number : 0, static_cast<u8>(BootSlotId::Recovery), 0, 2,
                    resetReason, decision.reason_code);
        return decision;
    }

    // 3. Validate persistent A/B OTA metadata.
    if (!metaOk)
    {
        decision.reason = BootDecisionReason::MetadataInvalid;
        decision.reason_code = static_cast<u8>(decision.reason);
        RecordEvent(0, static_cast<u8>(BootSlotId::Recovery), 0, 4, resetReason,
                    decision.reason_code);
        return decision;
    }

    const u64 prevSeq = meta.sequence_number;
    const BootSlotId prevActive = meta.active_slot;
    const usize prevIdx = (prevActive == BootSlotId::SlotB) ? 1 : 0;
    const BootSlotHealthState prevState = meta.slots[prevIdx].health_state;
    const bool wasRecoveryReq = (meta.recovery_requested != 0);

    meta.last_reset_reason = resetReason;
    const BootSlotId target = meta.select_boot_slot_and_record_attempt();
    decision.target = target;

    const BootSlotHealthState postState = meta.slots[prevIdx].health_state;
    const bool didRollback = (prevState == BootSlotHealthState::PendingVerify &&
                              postState == BootSlotHealthState::RolledBack);
    decision.rolled_back = didRollback;

    if (meta.sequence_number != prevSeq)
    {
        if (!m_store.CommitOta(meta).is_ok())
        {
            decision.metadata_valid = false;
        }
    }

    if (wasRecoveryReq)
    {
        decision.reason = BootDecisionReason::MetadataRecoveryRequest;
        decision.reason_code = static_cast<u8>(decision.reason);
        RecordEvent(meta.sequence_number, static_cast<u8>(BootSlotId::Recovery),
                    static_cast<u8>(prevState), 1, resetReason, decision.reason_code);
        return decision;
    }

    if (didRollback)
    {
        decision.reason = (target == BootSlotId::Recovery) ? BootDecisionReason::NoBootableSlot
                                                           : BootDecisionReason::RollbackFallback;
        decision.reason_code = static_cast<u8>(decision.reason);
        RecordEvent(meta.sequence_number, static_cast<u8>(prevActive), static_cast<u8>(prevState),
                    static_cast<u8>(BootSlotHealthState::RolledBack), resetReason,
                    static_cast<u32>(target));
        return decision;
    }

    if (target == BootSlotId::Recovery)
    {
        decision.reason = BootDecisionReason::NoBootableSlot;
        decision.reason_code = static_cast<u8>(decision.reason);
        RecordEvent(meta.sequence_number, static_cast<u8>(BootSlotId::Recovery),
                    static_cast<u8>(prevState), 0, resetReason, decision.reason_code);
        return decision;
    }

    if (prevState == BootSlotHealthState::PendingVerify && target == prevActive)
    {
        decision.reason = BootDecisionReason::PendingTrialSlot;
        decision.reason_code = static_cast<u8>(decision.reason);
        RecordEvent(meta.sequence_number, static_cast<u8>(target), static_cast<u8>(prevState),
                    static_cast<u8>(postState), resetReason,
                    meta.slots[prevIdx].remaining_boot_attempts);
        return decision;
    }

    decision.reason = (target != prevActive) ? BootDecisionReason::RollbackFallback
                                             : BootDecisionReason::NormalSlot;
    decision.reason_code = static_cast<u8>(decision.reason);
    return decision;
}

} // namespace gbx::bootloader
