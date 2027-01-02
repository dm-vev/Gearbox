/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestBootloaderRecovery.cpp
 *
 * Unit tests for recovery menu navigation, rollback, and factory-reset paths.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include <array>
#include <cstdio>
#include <cstring>

#include "BootloaderTestHarness.hpp"
#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Bootloader/BootCrypto.hpp"
#include "gbx/Bootloader/BootDecisionEngine.hpp"
#include "gbx/Bootloader/LockdownPolicy.hpp"
#include "gbx/Bootloader/RecoveryAssets.hpp"
#include "gbx/Bootloader/RecoveryMenuModel.hpp"
#include "gbx/Bootloader/RecoveryRenderer.hpp"

using namespace gbx::bootloader;

namespace
{

test_harness::VirtualFlashStorage g_flash;
std::array<u16, kFramebufferPixels> g_framebuffer;

void TestControlBlockEventLog()
{
    g_flash.Reset();
    BootMetadataStore store(g_flash);

    BootControlBlock bcb = BootMetadataStore::DefaultControlBlock();
    CHECK(store.RequestBootMode(BootRequestMode::Fastboot).code() == StatusCode::CheckpointCorrupt);
    CHECK(g_flash.EraseCount() == 0);
    CHECK(sizeof(BootControlBlock) == 128);
    CHECK(bcb.VerifyIntegrity());
    CHECK(store.CommitControlBlock(bcb).is_ok());

    BootControlBlock loaded{};
    CHECK(store.LoadControlBlock(loaded));
    CHECK(loaded.sequence_number == 2);
    CHECK(loaded.lock_state == BootloaderLockState::DevUnlocked);

    // Corrupt primary copy -> must recover from backup.
    g_flash.CorruptByte(kControlBlockPrimaryOffset + 12);
    BootControlBlock recovered{};
    CHECK(store.LoadControlBlock(recovered));
    CHECK(recovered.sequence_number == 2);

    // Commit newer sequence -> highest valid sequence wins.
    CHECK(store.RequestBootMode(BootRequestMode::Fastboot).is_ok());
    BootControlBlock latest{};
    CHECK(store.LoadControlBlock(latest));
    CHECK(latest.sequence_number == 3);
    CHECK(latest.request_mode == BootRequestMode::Fastboot);

    // Event log ring wrap (> 64 entries).
    BootEventLog log = BootMetadataStore::EmptyEventLog();
    for (u32 i = 0; i < 70; ++i)
    {
        BootEventRecord rec{};
        rec.sequence_number = i + 1;
        rec.slot = static_cast<u8>(i & 1);
        rec.to_state = static_cast<u8>(BootSlotHealthState::PendingVerify);
        CHECK(store.AppendEvent(log, rec).is_ok());
    }

    BootEventLog loadedLog{};
    CHECK(store.LoadEventLog(loadedLog));
    CHECK(loadedLog.entry_count == kBootEventLogCapacity);

    const BootEventRecord* newest = store.GetEventFromNewest(loadedLog, 0);
    const BootEventRecord* oldest = store.GetEventFromNewest(loadedLog, kBootEventLogCapacity - 1);
    CHECK(newest != nullptr && newest->sequence_number == 70);
    CHECK(oldest != nullptr && oldest->sequence_number == 7);
}

void TestBootDecisionRollback()
{
    g_flash.Reset();
    BootMetadataStore store(g_flash);
    BootSelector selector(g_flash);

    BootOtaMetadata meta = BootMetadataStore::DefaultOta();
    meta.slots[0].health_state = BootSlotHealthState::ConfirmedHealthy;
    meta.slots[0].image_size_bytes = 65536;
    meta.slots[1].health_state = BootSlotHealthState::PendingVerify;
    meta.slots[1].remaining_boot_attempts = 3;
    meta.slots[1].image_size_bytes = 65536;
    meta.active_slot = BootSlotId::SlotB;
    meta.last_known_good_slot = BootSlotId::SlotA;
    CHECK(store.CommitOta(meta).is_ok());

    BootTrackballState idleTb{};
    BootDecision d1 = selector.SelectTarget(idleTb, 1);
    BootDecision d2 = selector.SelectTarget(idleTb, 1);
    BootDecision d3 = selector.SelectTarget(idleTb, 1);
    BootDecision d4 = selector.SelectTarget(idleTb, 1);
    CHECK(d1.target == BootSlotId::SlotB && d1.reason == BootDecisionReason::PendingTrialSlot);
    CHECK(d2.target == BootSlotId::SlotB);
    CHECK(d3.target == BootSlotId::SlotB);
    CHECK(d4.target == BootSlotId::SlotA && d4.rolled_back &&
          d4.reason == BootDecisionReason::RollbackFallback);

    // One-shot Fastboot request in BCB consumed once.
    BootControlBlock bcb = BootMetadataStore::DefaultControlBlock();
    bcb.request_mode = BootRequestMode::Fastboot;
    CHECK(store.CommitControlBlock(bcb).is_ok());
    BootDecision df = selector.SelectTarget(idleTb, 2);
    CHECK(df.start_in_fastboot && df.reason == BootDecisionReason::OneShotFastboot);
    BootDecision da = selector.SelectTarget(idleTb, 2);
    CHECK(!da.start_in_fastboot && da.target == BootSlotId::SlotA);

    // Direct Trackball GPIOs.
    BootTrackballState clickTb{};
    clickTb.click = true;
    BootDecision dc = selector.SelectTarget(clickTb, 0);
    CHECK(dc.target == BootSlotId::Recovery && dc.reason == BootDecisionReason::TrackballRecovery);

    BootTrackballState downTb{};
    downTb.down = true;
    BootDecision dd = selector.SelectTarget(downTb, 0);
    CHECK(dd.start_in_fastboot && dd.reason == BootDecisionReason::TrackballFastboot);

    // No bootable slots -> Recovery.
    g_flash.Reset();
    BootOtaMetadata emptyMeta = BootMetadataStore::DefaultOta();
    CHECK(store.CommitOta(emptyMeta).is_ok());
    BootDecision dr = selector.SelectTarget(idleTb, 0);
    CHECK(dr.target == BootSlotId::Recovery && dr.reason == BootDecisionReason::NoBootableSlot);
}

void TestInterruptedBoot()
{
    g_flash.Reset();
    BootMetadataStore store(g_flash);
    BootSelector selector(g_flash);
    auto meta = BootMetadataStore::DefaultOta();
    meta.slots[0].health_state = BootSlotHealthState::PendingVerify;
    meta.slots[0].image_size_bytes = 64;
    meta.slots[0].remaining_boot_attempts = 1;
    CHECK(store.CommitOta(meta).is_ok());
    g_flash.FailNextErase();
    CHECK(selector.SelectTarget({}, 1).target == BootSlotId::Recovery);
    CHECK(store.LoadOta(meta) && meta.slots[0].remaining_boot_attempts == 1);
    g_flash.CorruptByte(kOtaMetaPrimaryOffset);
    g_flash.CorruptNextWrite();
    CHECK(selector.SelectTarget({}, 1).reason == BootDecisionReason::PersistenceFailure);
    CHECK(store.LoadOta(meta) && meta.slots[0].remaining_boot_attempts == 1);
    CHECK(selector.SelectTarget({}, 1).target == BootSlotId::SlotA);
    CHECK(store.LoadOta(meta) && !meta.slots[0].remaining_boot_attempts);
    meta.slots[1].health_state = BootSlotHealthState::PendingVerify;
    meta.slots[1].remaining_boot_attempts = 3;
    meta.slots[1].image_size_bytes = 64;
    CHECK(store.CommitOta(meta).is_ok());
    CHECK(selector.SelectTarget({}, 1).target == BootSlotId::Recovery);
    CHECK(store.LoadOta(meta) && !meta.confirm_active_slot().is_ok());
    meta.active_slot = BootSlotId::Recovery;
    CHECK(!store.CommitOta(meta).is_ok());
    auto bcb = BootMetadataStore::DefaultControlBlock();
    bcb.request_mode = BootRequestMode::FactoryReset;
    CHECK(store.CommitControlBlock(bcb).is_ok());
    g_flash.FailNextWrite();
    const auto decision = selector.SelectTarget({}, 1);
    CHECK(!decision.control_block_valid && !decision.factory_reset_requested);
    CHECK(store.LoadControlBlock(bcb) && bcb.request_mode == BootRequestMode::FactoryReset);
}

void TestSha256Vectors()
{
    Sha256Digest digest{};
    char hex[65]{};

    Sha256::Compute(nullptr, 0, digest);
    (void)FormatHexBytes(digest.data(), digest.size(), hex, sizeof(hex), false);
    CHECK(std::strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") ==
          0);

    const char* abc = "abc";
    Sha256::Compute(reinterpret_cast<const u8*>(abc), 3, digest);
    (void)FormatHexBytes(digest.data(), digest.size(), hex, sizeof(hex), false);
    CHECK(std::strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") ==
          0);

    const char* multi = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    Sha256::Compute(reinterpret_cast<const u8*>(multi), std::strlen(multi), digest);
    (void)FormatHexBytes(digest.data(), digest.size(), hex, sizeof(hex), false);
    CHECK(std::strcmp(hex, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1") ==
          0);
}

void TestLockdownPolicy()
{
    BootControlBlock bcb = BootMetadataStore::DefaultControlBlock();
    HardwareSecuritySnapshot hw{};
    hw.owner_ed25519_key_set = true;

    LockdownEvaluation eval = LockdownGuard::Evaluate(hw, bcb);
    CHECK(!eval.effective_locked_status);
    CHECK(std::strcmp(LockdownGuard::StatusLabel(eval), "DEV UNLOCKED") == 0);

    const char* reason = nullptr;
    CHECK(!LockdownGuard::RequestLock(bcb, hw, reason));
    CHECK(reason != nullptr);

    // Missing even 1 hardware requirement must NEVER report LOCKED.
    bcb.lock_state = BootloaderLockState::ProductionLockdown;
    hw.secure_boot_v2_enabled = true;
    hw.flash_encryption_xts_aes256 = true;
    hw.efuse_anti_rollback_version = 1;
    hw.efuse_hmac_slot_present = false;
    eval = LockdownGuard::Evaluate(hw, bcb);
    CHECK(eval.met_count == 4);
    CHECK(!eval.effective_locked_status);
    CHECK(std::strcmp(LockdownGuard::StatusLabel(eval), "DEV UNLOCKED") == 0);

    // All 5 present -> LOCKED.
    hw.efuse_hmac_slot_present = true;
    eval = LockdownGuard::Evaluate(hw, bcb);
    CHECK(eval.all_production_requirements_met && eval.effective_locked_status);
    CHECK(std::strcmp(LockdownGuard::StatusLabel(eval), "LOCKED") == 0);

    // Partition policy checks.
    CHECK(!LockdownGuard::CanFlash(BootPartitionId::Bootloader, BootloaderLockState::DevUnlocked,
                                   true));
    CHECK(!LockdownGuard::CanFlash(BootPartitionId::PartitionTableMeta,
                                   BootloaderLockState::ProductionLockdown, true));
    CHECK(!LockdownGuard::CanFlash(BootPartitionId::KernelSlotB,
                                   BootloaderLockState::ProductionLockdown, false));
    CHECK(LockdownGuard::CanFlash(BootPartitionId::KernelSlotB,
                                  BootloaderLockState::ProductionLockdown, true));
    CHECK(!LockdownGuard::CanErase(BootPartitionId::Recovery, BootloaderLockState::DevUnlocked));
    CHECK(!LockdownGuard::CanErase(BootPartitionId::Bootloader, BootloaderLockState::DevUnlocked));
    CHECK(!LockdownGuard::CanErase(BootPartitionId::PartitionTableMeta,
                                   BootloaderLockState::DevUnlocked));
    CHECK(LockdownGuard::CanErase(BootPartitionId::FlashXipCache,
                                  BootloaderLockState::ProductionLockdown));
    CHECK(!LockdownGuard::CanErase(BootPartitionId::KernelSlotA,
                                   BootloaderLockState::ProductionLockdown));
}

void TestRecoveryMenu()
{
    RecoveryMenu menu;
    menu.Enter(RecoveryScreenId::RecoveryMain, true);

    // Swallow initial held press until release.
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Down, true, false, 100});
    CHECK(menu.SelectedRow() == 0);
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Down, false, false, 120});

    // First Down moves to 1; auto-repeat fires after 350 ms, then every 85 ms.
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Down, true, false, 200});
    CHECK(menu.SelectedRow() == 1);
    menu.Tick(549);
    CHECK(menu.SelectedRow() == 1);
    menu.Tick(550);
    CHECK(menu.SelectedRow() == 2);
    menu.Tick(635);
    CHECK(menu.SelectedRow() == 3);
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Down, false, false, 640});

    // Move to row 5 (Wipe data / Factory reset) and open WipeConfirm via Right.
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Down, true, false, 700});
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Down, false, false, 710});
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Down, true, false, 720});
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Down, false, false, 730});
    CHECK(menu.SelectedRow() == 5);

    (void)menu.HandleInput(BootInputEvent{BootInputKey::Right, true, false, 740});
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Right, false, false, 745});
    CHECK(menu.CurrentScreen() == RecoveryScreenId::WipeConfirm);
    CHECK(menu.SelectedRow() == 1);
    CHECK(!menu.ScrubSd());

    // Toggle scrub SD, then cancel -> scrub resets and cursor restores to row 5.
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Up, true, false, 750});
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Up, false, false, 755});
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Enter, true, false, 760});
    CHECK(menu.ScrubSd());
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Back, true, false, 770});
    CHECK(menu.CurrentScreen() == RecoveryScreenId::RecoveryMain);
    CHECK(menu.SelectedRow() == 5);
    CHECK(!menu.ScrubSd());

    // Wipe progress locks out Back until FinishWipe.
    menu.BeginWipe(true, 10);
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Back, true, false, 800});
    CHECK(menu.CurrentScreen() == RecoveryScreenId::WipeProgress);
    menu.FinishWipe(true, "DONE");
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Back, true, false, 900});
    CHECK(menu.CurrentScreen() == RecoveryScreenId::RecoveryMain);

    // Slot manager safety: unbootable inactive slot blocks SwitchSlot & MarkActiveBad.
    BootOtaMetadata ota = BootMetadataStore::DefaultOta();
    ota.active_slot = BootSlotId::SlotA;
    ota.slots[0].health_state = BootSlotHealthState::ConfirmedHealthy;
    ota.slots[0].image_size_bytes = 65536;
    ota.slots[1].health_state = BootSlotHealthState::Empty;
    BootControlBlock bcb = BootMetadataStore::DefaultControlBlock();
    HardwareSecuritySnapshot hw{};
    SdUpdateInfo sd{};
    menu.SetContext(ota, true, bcb, true, hw, sd);
    menu.ShowScreen(RecoveryScreenId::SlotManager);
    CHECK(menu.SelectedRow() == 3);

    // Move to row 0 (Switch) and press Enter -> blocked (None).
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Up, true, false, 910});
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Up, true, false, 920});
    (void)menu.HandleInput(BootInputEvent{BootInputKey::Up, true, false, 930});
    CHECK(menu.SelectedRow() == 0);
    RecoveryActionRequest blockedReq =
        menu.HandleInput(BootInputEvent{BootInputKey::Enter, true, false, 940});
    CHECK(blockedReq.kind == RecoveryActionKind::None);
}

RecoveryRenderState MakeSampleRenderState() noexcept
{
    RecoveryRenderState state{};
    state.ota = BootMetadataStore::DefaultOta();
    state.ota.slots[0].health_state = BootSlotHealthState::ConfirmedHealthy;
    state.ota.slots[0].image_size_bytes = 65536;
    state.ota.slots[1].health_state = BootSlotHealthState::RolledBack;
    state.ota.slots[1].rollback_counter = 1;
    state.ota.sequence_number = 1042;
    state.otaValid = true;
    state.bcb = BootMetadataStore::DefaultControlBlock();
    state.bcbValid = true;
    state.eventLog = BootMetadataStore::EmptyEventLog();
    state.eventLogValid = true;
    state.crashDump.present = true;
    state.crashDump.slot = 1;
    state.crashDump.fault_pc = 0x42018C34;
    CopyString(state.crashDump.process_name, sizeof(state.crashDump.process_name), "DisplayServer");
    CopyString(state.crashDump.exception_name, sizeof(state.crashDump.exception_name),
               "LoadProhibited");
    CopyString(state.crashDump.reset_name, sizeof(state.crashDump.reset_name), "Panic");
    state.security.owner_ed25519_key_set = true;
    return state;
}

void CheckFastbootMascotPixels() noexcept
{
    bool foundNonBlack = false;
    for (i32 y = 0; y < static_cast<i32>(assets::kMascotHeight); ++y)
    {
        for (i32 x = 0; x < static_cast<i32>(assets::kMascotWidth); ++x)
        {
            const u16 src = assets::kFastbootMascotRgb565[y * assets::kMascotWidth + x];
            CHECK(g_framebuffer[(1 + y) * 320 + (96 + x)] == src);
            if (src != 0)
            {
                foundNonBlack = true;
            }
        }
    }
    CHECK(foundNonBlack);
    CHECK(g_framebuffer[116 * 320 + 83] == palette::kBlue);
}

void TestRecoveryRenderer()
{
    RecoveryRenderState state = MakeSampleRenderState();

    const RecoveryScreenId allScreens[9] = {
        RecoveryScreenId::FastbootIdle,     RecoveryScreenId::FastbootFlashing,
        RecoveryScreenId::RecoveryMain,     RecoveryScreenId::WipeConfirm,
        RecoveryScreenId::WipeProgress,     RecoveryScreenId::ApplyUpdateSd,
        RecoveryScreenId::SlotManager,      RecoveryScreenId::CrashLogs,
        RecoveryScreenId::SecurityLockdown,
    };

    RecoveryRenderer renderer(g_framebuffer.data());

    for (RecoveryScreenId scr : allScreens)
    {
        state.screen = scr;
        state.selectedRow = (scr == RecoveryScreenId::WipeConfirm) ? 1 : 0;
        renderer.Render(state);

        if (scr == RecoveryScreenId::FastbootIdle)
        {
            CheckFastbootMascotPixels();
        }
        else if (scr == RecoveryScreenId::RecoveryMain)
        {
            CHECK(g_framebuffer[46 * 320 + 0] == palette::kBlue);
            CHECK(g_framebuffer[46 * 320 + 4] == palette::kFocus);
        }
        else if (scr == RecoveryScreenId::WipeConfirm)
        {
            CHECK(g_framebuffer[51 * 320 + 8] == palette::kRed);
        }
        else if (scr == RecoveryScreenId::SecurityLockdown)
        {
            CHECK(g_framebuffer[7 * 320 + 221] == palette::kWarn);
        }
    }

    // All 5 flags + ProductionLockdown -> header switches to green LOCKED dot.
    state.screen = RecoveryScreenId::SecurityLockdown;
    state.bcb.lock_state = BootloaderLockState::ProductionLockdown;
    state.security.secure_boot_v2_enabled = true;
    state.security.flash_encryption_xts_aes256 = true;
    state.security.efuse_anti_rollback_version = 1;
    state.security.efuse_hmac_slot_present = true;
    state.security.owner_ed25519_key_set = true;
    renderer.Render(state);
    CHECK(g_framebuffer[7 * 320 + 263] == palette::kOk);
}

} // namespace

int main()
{
    TestControlBlockEventLog();
    TestBootDecisionRollback();
    TestInterruptedBoot();
    TestSha256Vectors();
    TestLockdownPolicy();
    TestRecoveryMenu();
    TestRecoveryRenderer();

    if (test_harness::g_failures != 0)
    {
        (void)std::fprintf(stderr,
                           "TestBootloaderRecovery FAILED (%d failures)\n", // NOLINT(cert-err33-c)
                           test_harness::g_failures);
        return 1;
    }

    std::printf("TestBootloaderRecovery PASSED (all 6 suites)\n");
    return 0;
}
