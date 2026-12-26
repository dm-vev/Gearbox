/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   RecoveryMenuModel.hpp
 *
 * Pure state machine and navigation model for Recovery and Fastboot menus.
 * Decoupled from display rendering and hardware I/O; zero heap allocation,
 * deterministic key-repeat timing, and safe-default focus on destructive screens.
 */
#pragma once

#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Bootloader/BootPartitionTable.hpp"
#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader
{

inline constexpr usize kMainMenuItemCount = 10;
inline constexpr u32 kMenuRepeatInitialDelayMs = 350;
inline constexpr u32 kMenuRepeatIntervalMs = 85;

/// Identifiers for all Recovery and Fastboot UI screens.
enum class RecoveryScreenId : u8
{
    FastbootIdle = 0,
    FastbootFlashing = 1,
    RecoveryMain = 2,
    WipeConfirm = 3,
    WipeProgress = 4,
    ApplyUpdateSd = 5,
    SlotManager = 6,
    CrashLogs = 7,
    SecurityLockdown = 8,
};

/// Action emitted by the menu state machine for the bootloader loop to execute.
enum class RecoveryActionKind : u8
{
    None = 0,
    RebootSystem = 1,
    EnterFastbootMode = 2,
    PowerOff = 3,
    ExecuteWipeXip = 4,
    ExecuteFactoryReset = 5,
    ConfirmPhysicalUnlock = 6,
    CancelPhysicalUnlock = 7,
    AttemptLockdown = 8,
    SwitchSlot = 9,
    ConfirmActiveSlot = 10,
    MarkActiveBad = 11,
    InstallSdUpdate = 12,
    RescueMassStorage = 13,
};

/// Action kind paired with optional target slot and wipe flags.
struct RecoveryActionRequest
{
    RecoveryActionKind kind{RecoveryActionKind::None};
    BootSlotId targetSlot{BootSlotId::SlotA};
    bool scrubSd{false};
};

/// Live progress state displayed during XIP cache wipe or factory reset.
struct WipeProgressState
{
    bool inProgress{false};
    bool done{false};
    bool hasError{false};
    bool lfsFormatted{false};
    bool isFactoryReset{true};
    u32 stepIndex{1};
    u32 stepTotal{2};
    u32 doneSectors{0};
    u32 totalSectors{0};
    u32 recentAddresses[3]{};
    u8 recentCount{0};
    char statusMessage[48]{};
};

const char* MainMenuLabel(usize index) noexcept;

/// Headless Recovery menu navigation, auto-repeat, and wipe-progress controller.
class RecoveryMenu
{
public:
    RecoveryMenu() noexcept = default;

    void Enter(RecoveryScreenId initialScreen, bool entryHeld) noexcept;
    void SetContext(const BootOtaMetadata& ota, bool otaValid, const BootControlBlock& bcb,
                    bool bcbValid, const HardwareSecuritySnapshot& hw,
                    const SdUpdateInfo& sd) noexcept;

    RecoveryActionRequest HandleInput(const BootInputEvent& ev) noexcept;
    void Tick(u32 nowMs) noexcept;

    RecoveryScreenId CurrentScreen() const noexcept { return m_screen; }
    u8 SelectedRow() const noexcept { return m_selectedRow; }
    bool ScrubSd() const noexcept { return m_scrubSd; }
    u16 LogScroll() const noexcept { return m_logScroll; }
    bool PendingUnlockConfirm() const noexcept { return m_pendingUnlockConfirm; }
    void SetPendingUnlockConfirm(bool pending) noexcept;

    const WipeProgressState& WipeState() const noexcept { return m_wipe; }
    void BeginWipe(bool factoryReset, u32 totalSectors = 0) noexcept;
    void RecordWipeSector(u32 addr, bool isLittleFs) noexcept;
    void FinishWipe(bool ok, const char* msg) noexcept;

    void ShowScreen(RecoveryScreenId screen) noexcept;
    void MarkDirty() noexcept { m_dirty = true; }
    bool ConsumeDirty() noexcept;

    bool CanSwitchInactiveSlot() const noexcept;
    bool CanInstallSdUpdate() const noexcept;

private:
    void MoveSelection(i32 delta) noexcept;
    RecoveryActionRequest HandleSelect() noexcept;
    RecoveryActionRequest HandleBack() noexcept;
    void HandleRight() noexcept;
    void ReturnToMainMenu() noexcept;

    RecoveryScreenId m_screen{RecoveryScreenId::RecoveryMain};
    u8 m_selectedRow{0};
    u8 m_mainCursor{0};
    bool m_scrubSd{false};
    u16 m_logScroll{0};
    bool m_pendingUnlockConfirm{false};

    bool m_swallowUntilRelease{false};
    BootInputKey m_heldRepeatKey{BootInputKey::None};
    u32 m_nextRepeatMs{0};

    WipeProgressState m_wipe{};

    BootOtaMetadata m_ota{};
    bool m_otaValid{false};
    BootControlBlock m_bcb{};
    bool m_bcbValid{false};
    HardwareSecuritySnapshot m_security{};
    SdUpdateInfo m_sd{};

    bool m_dirty{true};
};

} // namespace gbx::bootloader
