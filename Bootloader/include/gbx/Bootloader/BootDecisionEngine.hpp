#pragma once

#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Bootloader/BootPartitionTable.hpp"
#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader
{

enum class BootDecisionReason : u8
{
    NormalSlot = 0,
    PendingTrialSlot = 1,
    OneShotRecovery = 2,
    OneShotFastboot = 3,
    OneShotFactoryReset = 4,
    TrackballRecovery = 5,
    TrackballFastboot = 6,
    MetadataInvalid = 7,
    RollbackFallback = 8,
    NoBootableSlot = 9,
    MetadataRecoveryRequest = 10,
};

struct BootDecision
{
    BootSlotId target{BootSlotId::Recovery};
    bool start_in_fastboot{false};
    bool factory_reset_requested{false};
    bool metadata_valid{false};
    bool control_block_valid{false};
    bool rolled_back{false};
    BootDecisionReason reason{BootDecisionReason::NoBootableSlot};
    u8 reason_code{0};
};

class BootSelector
{
public:
    explicit BootSelector(IBootFlashStorage& flash) noexcept;

    BootDecision SelectTarget(const BootTrackballState& tb, u32 resetReason) noexcept;

    static const BootPartitionEntry* PartitionForSlot(BootSlotId slot) noexcept;

private:
    void RecordEvent(u64 seq, u8 slot, u8 fromState, u8 toState, u32 resetReason,
                     u32 detailCode) noexcept;
    BootDecision HandleOneShotRequest(BootControlBlock& bcb, BootOtaMetadata& meta, bool metaOk,
                                      u32 resetReason) noexcept;
    BootDecision HandleMetadataBoot(BootOtaMetadata& meta, bool bcbOk, u32 resetReason) noexcept;

    BootMetadataStore m_store;
};

} // namespace gbx::bootloader
