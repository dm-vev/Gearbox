/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   RecoveryMain.cpp
 *
 * Recovery firmware entry point and main event loop: brings up display, flash,
 * input, metadata store, Fastboot USB server, and UI renderer using static
 * DRAM framebuffer and staging buffers (zero heap allocation).
 */

#include <new>

#include "RecoveryAppInternal.hpp"
#include "gbx/Bootloader/Esp32S3/BootStartup.hpp"
#include "gbx/Bootloader/Esp32S3/RecoveryCrashDump.hpp"
#include "gbx/Bootloader/Esp32S3/RecoverySdOtaProbe.hpp"
#include "gbx/Bootloader/Esp32S3/Registers.hpp"

namespace gbx::bootloader::esp32s3
{

// DRAM budget: 153,600 B (FB) + 131,072 B (Fastboot staging) = 284,672 B / 360,448 B max.
alignas(16) u16 g_framebuffer[kFramebufferPixels];
alignas(4) u8 g_fastbootStaging[kFastbootStagingBytes];

namespace
{

void SyncMenuContext(RecoveryMenu& menu, const RecoveryRenderState& state) noexcept
{
    menu.SetContext(state.ota, state.otaValid, state.bcb, state.bcbValid, state.security,
                    state.sdUpdate);
}

[[nodiscard]] bool FinalizeSdInstall(RecoveryMenu& menu, RecoveryRenderState& state,
                                     u64 prevSeq) noexcept
{
    const bool ok = state.otaValid && (state.ota.sequence_number != prevSeq);
    if (!ok)
    {
        state.sdUpdate.sha256_match = false;
        CopyString(state.sdUpdate.reason, sizeof(state.sdUpdate.reason), "Flash OTA failed");
    }
    SyncMenuContext(menu, state);
    return ok;
}

} // namespace

RecoveryApp::RecoveryApp() noexcept
    : m_hw(HardwareBringup::Instance())
    , m_flash(true)
    , m_actions(m_hw, m_security)
    , m_store(m_flash)
    , m_fastboot(m_flash, m_usb, m_security, m_actions, g_fastbootStaging,
                 sizeof(g_fastbootStaging))
    , m_renderer(g_framebuffer)
{
}

[[noreturn]] void RecoveryApp::Run() noexcept
{
    InitHardware();
    LoadMetadata();
    const bool startFastboot = EnterInitialScreen();
    RefreshScreen();
    m_hw.LogLine("[Recovery] First frame blitted");
    m_hw.LogLine(startFastboot ? "[Recovery] Ready (screen=fastboot)"
                               : "[Recovery] Ready (screen=recovery_main)");

    if (startFastboot)
    {
        StartFastbootUsb();
    }

    for (;;)
    {
        m_hw.FeedWatchdog();
        const u32 nowMs = m_hw.MonotonicMs();
        const RecoveryScreenId prevScreen = m_menu.CurrentScreen();
        for (int drained = 0; drained < 8; ++drained)
        {
            const BootInputEvent ev = m_input.Poll();
            if (ev.key == BootInputKey::None)
            {
                break;
            }
            const RecoveryActionRequest action = m_menu.HandleInput(ev);
            if (action.kind == RecoveryActionKind::None)
            {
                continue;
            }
            const bool hadUsb = m_usbActive;
            const u64 prevSeq = m_renderState.ota.sequence_number;
            if (action.kind == RecoveryActionKind::RescueMassStorage)
            {
                diagnostics::DrawRescueMscBanner(g_framebuffer, m_display);
            }
            HandleAction(action);
            if (action.kind == RecoveryActionKind::RescueMassStorage)
            {
                m_usbActive = hadUsb ? false : m_usbActive;
                m_menu.MarkDirty();
            }
            else if (action.kind == RecoveryActionKind::InstallSdUpdate &&
                     FinalizeSdInstall(m_menu, m_renderState, prevSeq))
            {
                RefreshScreen();
                m_hw.FeedWatchdog();
                m_hw.DelayUs(400000U);
                m_hw.Reboot();
            }
        }
        if (m_menu.CurrentScreen() == RecoveryScreenId::ApplyUpdateSd &&
            prevScreen != RecoveryScreenId::ApplyUpdateSd)
        {
            diagnostics::ProbeSdOtaPackage(m_hw, m_renderState, g_fastbootStaging);
            SyncMenuContext(m_menu, m_renderState);
        }
        m_menu.Tick(nowMs);
        if (m_usbActive)
        {
            PollFastboot();
        }
        if (m_menu.ConsumeDirty() || m_fastboot.UiState().dirty)
        {
            RefreshScreen();
        }
        m_hw.DelayUs(m_usbActive ? 50 : 500);
    }
}

void RecoveryApp::InitHardware() noexcept
{
    m_hw.DisableWatchdogs();
    m_hw.ConfigureWatchdog(board::kBootWatchdogTimeoutMs);
    m_hw.EnableSystimer();
    m_hw.LatchBoardPower();
    m_hw.LogLine("[Recovery] Gearbox6 Standalone Recovery");

    m_flash.Init();
    m_display.Init();
    m_hw.LogLine("[Recovery] Display initialized");
    m_input.Init(true);
    m_security.Init();
}

void RecoveryApp::LoadMetadata() noexcept
{
    m_renderState = {};
    m_renderState.productName = board::kBoardProductName.data();

    m_renderState.otaValid = m_store.LoadOta(m_renderState.ota);
    if (!m_renderState.otaValid)
    {
        m_renderState.ota = BootMetadataStore::DefaultOta();
    }

    m_renderState.bcbValid = m_store.LoadControlBlock(m_renderState.bcb);
    if (!m_renderState.bcbValid)
    {
        m_renderState.bcb = BootMetadataStore::DefaultControlBlock();
    }
    m_security.SetOwnerKeyPresent(m_renderState.bcb.owner_key_present != 0);

    m_renderState.eventLogValid = m_store.LoadEventLog(m_renderState.eventLog);
    if (!m_renderState.eventLogValid)
    {
        m_renderState.eventLog = BootMetadataStore::EmptyEventLog();
    }

    m_renderState.security = m_security.ReadSnapshot();

    diagnostics::LoadCrashDumpIntoState(m_flash, m_hw, m_renderState);
}

bool RecoveryApp::EnterInitialScreen() noexcept
{
    const u32 rtcHint = regs::ReadReg(regs::kRtcCntlStore0Reg);
    regs::WriteReg(regs::kRtcCntlStore0Reg, 0);

    const bool startFastboot = (rtcHint == kRtcHintFastboot);
    const bool startFactoryReset = (rtcHint == kRtcHintFactoryReset);
    const bool clickHeldAtBoot = m_input.ReadBootTrackball().click;

    m_menu.SetContext(m_renderState.ota, m_renderState.otaValid, m_renderState.bcb,
                      m_renderState.bcbValid, m_renderState.security, m_renderState.sdUpdate);

    if (startFastboot)
    {
        m_menu.Enter(RecoveryScreenId::FastbootIdle, clickHeldAtBoot);
    }
    else if (startFactoryReset)
    {
        m_menu.Enter(RecoveryScreenId::WipeConfirm, clickHeldAtBoot);
    }
    else
    {
        m_menu.Enter(RecoveryScreenId::RecoveryMain, clickHeldAtBoot);
    }

    return startFastboot;
}

void RecoveryApp::StartFastbootUsb() noexcept
{
    if (!m_usbActive)
    {
        TextBuffer<16> vidPid;
        vidPid.AppendHex(kFastbootUsbVendorId, false, false, 4);
        vidPid.Append(":");
        vidPid.AppendHex(kFastbootUsbProductId, false, false, 4);
        m_hw.Log("[Recovery] Entering Fastboot USB Bulk mode (");
        m_hw.Log(vidPid.View());
        m_hw.LogLine(")...");
        m_usb.Init(m_security.DeviceSerial());
        m_usbActive = true;
    }
}

void RecoveryApp::EnterFastboot() noexcept
{
    m_menu.Enter(RecoveryScreenId::FastbootIdle, true);
    RefreshScreen();
    StartFastbootUsb();
}

void RecoveryApp::PollFastboot() noexcept
{
    m_usb.Poll();
    m_fastboot.Poll();

    const FastbootUiState& ui = m_fastboot.UiState();
    if (ui.pendingUnlockConfirm && !m_menu.PendingUnlockConfirm())
    {
        m_menu.SetPendingUnlockConfirm(true);
        m_menu.ShowScreen(RecoveryScreenId::SecurityLockdown);
    }

    if (ui.activeOperation != FastbootOperationKind::None &&
        m_menu.CurrentScreen() == RecoveryScreenId::FastbootIdle)
    {
        m_menu.ShowScreen(RecoveryScreenId::FastbootFlashing);
    }

    FastbootPendingReboot pending = FastbootPendingReboot::None;
    if (m_fastboot.ConsumePendingReboot(pending))
    {
        if (pending == FastbootPendingReboot::System)
        {
            m_hw.Reboot();
        }
        else if (pending == FastbootPendingReboot::Recovery)
        {
            RebootWithMode(BootRequestMode::Recovery);
        }
        else if (pending == FastbootPendingReboot::Bootloader)
        {
            RebootWithMode(BootRequestMode::Fastboot);
        }
        else if (pending == FastbootPendingReboot::PowerOff)
        {
            m_hw.PowerOff();
        }
    }
}

void RecoveryApp::RefreshScreen() noexcept
{
    m_renderState.screen = m_menu.CurrentScreen();
    m_renderState.selectedRow = m_menu.SelectedRow();
    m_renderState.scrubSd = m_menu.ScrubSd();
    m_renderState.logScroll = m_menu.LogScroll();
    m_renderState.pendingUnlockConfirm = m_menu.PendingUnlockConfirm();
    m_renderState.wipe = m_menu.WipeState();
    m_renderState.fastboot = m_fastboot.UiState();

    m_renderer.Render(m_renderState);
    m_display.BlitRgb565(g_framebuffer);

    (void)m_menu.ConsumeDirty();
    m_fastboot.ClearDirty();
}

namespace
{

alignas(RecoveryApp) u8 g_recoveryAppStorage[sizeof(RecoveryApp)];

} // namespace

} // namespace gbx::bootloader::esp32s3

extern "C"
#if defined(__XTENSA__)
    __attribute__((section(".entry.text"), noreturn))
#endif
    void
    call_start_cpu0()
{
    gbx::bootloader::esp32s3::startup::ZeroBss();
    gbx::bootloader::esp32s3::startup::RunConstructors();

    auto* app = new (gbx::bootloader::esp32s3::g_recoveryAppStorage)
        gbx::bootloader::esp32s3::RecoveryApp();
    app->Run();
}
