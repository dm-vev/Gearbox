/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   BootDecisionEngine.hpp
 *
 * Deterministic Stage-2 A/B OTA slot selection, one-shot recovery/fastboot
 * dispatch, hardware chord overrides, and persistent boot-event audit logging.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Every boot path resolves deterministically to SlotA, SlotB, or Recovery.
 *   - Persistent metadata mutations (clearing one-shot BCB latches, decrementing
 *     trial counters, recording rollbacks) commit atomically via dual-copy CRC32
 *     flash records before Stage-2 hands off execution.
 *   - Override priority order:
 *       1. Valid one-shot BootControlBlock request (Recovery / Fastboot / FactoryReset)
 *       2. Held hardware input chord (Click -> Recovery, Down -> Fastboot)
 *       3. Corrupt or unreadable OTA metadata -> fail-safe Recovery
 *       4. Dual-slot A/B OTA health and trial-counter policy -> active, rollback, or Recovery
 *
 * Concurrency:
 *   - Single-threaded early boot on the primary CPU core prior to scheduler bring-up.
 */

#pragma once

#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Bootloader/BootPartitionTable.hpp"
#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader
{

/// @brief Machine-readable cause explaining why `BootSelector` chose a specific boot target.
///
/// Numeric discriminants are stored directly in `BootEventRecord::detail_code` and displayed by
/// the Recovery diagnostics screen; existing values must remain stable across bootloader updates.
enum class BootDecisionReason : u8
{
    NormalSlot = 0,          ///< Confirmed healthy active slot (A or B) selected normally.
    PendingTrialSlot = 1,    ///< Unconfirmed OTA slot booted under a bounded trial counter.
    OneShotRecovery = 2,     ///< BCB requested a one-shot boot into Recovery UI.
    OneShotFastboot = 3,     ///< BCB requested a one-shot boot directly into USB Fastboot.
    OneShotFactoryReset = 4, ///< BCB requested an automated factory-reset flow in Recovery.
    TrackballRecovery = 5,   ///< User held the recovery hardware chord during cold boot.
    TrackballFastboot = 6,   ///< User held the fastboot hardware chord during cold boot.
    MetadataInvalid = 7,     ///< Both redundant OTA metadata copies failed CRC/magic checks.
    RollbackFallback = 8,    ///< Trial slot exhausted attempts; fell back to healthy peer slot.
    NoBootableSlot = 9,      ///< Neither slot A nor slot B is bootable; forced into Recovery.
    MetadataRecoveryRequest = 10, ///< OTA metadata `recovery_requested` latch triggered Recovery.
    PersistenceFailure = 11       ///< Required boot transition could not be persisted.
};

/// @brief Complete outcome returned by `BootSelector::SelectTarget()`.
///
/// Default-initializes to the safest possible state (`BootSlotId::Recovery`, no flash flags set)
/// so uninitialized or partially populated instances can never accidentally chainload a bad image.
struct BootDecision
{
    BootSlotId target{BootSlotId::Recovery}; ///< Partition slot Stage-2 should chainload next.
    bool start_in_fastboot{false};           ///< True to enter USB Fastboot immediately.
    bool factory_reset_requested{false};     ///< True to trigger automatic wipe in Recovery.
    bool metadata_valid{false};              ///< True if OTA metadata loaded & committed OK.
    bool control_block_valid{false};         ///< True if BCB loaded & committed OK.
    bool rolled_back{false};                 ///< True if a trial slot just rolled back now.
    BootDecisionReason reason{BootDecisionReason::NoBootableSlot}; ///< Typed selection reason.
    u8 reason_code{0}; ///< Wire/log numeric mirror of `reason`.
};

/// @brief Evaluates persistent flash metadata and live hardware inputs to pick the next boot slot.
class BootSelector
{
public:
    /// @brief Constructs a selector bound to a bare-metal flash storage backend.
    /// @param flash Non-owning reference to an initialized `IBootFlashStorage`; must outlive this
    ///              `BootSelector` instance.
    explicit BootSelector(IBootFlashStorage& flash) noexcept;

    /// @brief Evaluates BCB, hardware input chord, and A/B OTA metadata to select a boot slot.
    ///
    /// Side effects:
    ///   - Consumes and persists one-shot BCB / `recovery_requested` flags to prevent boot loops.
    ///   - Decrements remaining trial attempts (or transitions to `RolledBack`) when booting an
    ///     unconfirmed OTA slot, committing updated metadata before returning.
    ///   - Appends a structured audit record to the persistent ring-buffer boot event log.
    ///
    /// @param tb          Debounced hardware boot-chord input state sampled during Stage-2 startup.
    /// @param resetReason Raw SoC reset-cause register value recorded for diagnostics.
    /// @return Fully populated `BootDecision` describing the target slot and mode flags.
    [[nodiscard]] BootDecision SelectTarget(const BootTrackballState& tb, u32 resetReason) noexcept;

    /// @brief Resolves a logical `BootSlotId` to its immutable Flash partition descriptor.
    /// @param slot Target logical slot (`SlotA`, `SlotB`, or `Recovery`).
    /// @return Pointer to the matching `BootPartitionEntry`, or `nullptr` if unmapped.
    [[nodiscard]] static const BootPartitionEntry* PartitionForSlot(BootSlotId slot) noexcept;

private:
    /// @brief Appends a single transition record to the persistent flash boot event log.
    ///
    /// Failures are intentionally non-fatal: a worn or full event log must never block booting a
    /// valid kernel or Recovery image.
    void RecordEvent(u64 seq, u8 slot, u8 fromState, u8 toState, u32 resetReason,
                     u32 detailCode) noexcept;

    /// @brief Consumes a one-shot BCB request (`Recovery`, `Fastboot`, `FactoryReset`) atomically.
    [[nodiscard]] BootDecision HandleOneShotRequest(BootControlBlock& bcb, BootOtaMetadata& meta,
                                                    bool metaOk, u32 resetReason) noexcept;

    /// @brief Executes normal A/B OTA slot selection, trial-counter decrement, and rollback checks.
    [[nodiscard]] BootDecision HandleMetadataBoot(BootOtaMetadata& meta, bool bcbOk,
                                                  u32 resetReason) noexcept;

    /// Persistent dual-copy flash store for BCB, A/B OTA metadata, and the boot event ring log.
    BootMetadataStore m_store;
};

} // namespace gbx::bootloader
