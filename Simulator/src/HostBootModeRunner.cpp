/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   HostBootModeRunner.cpp
 *
 * Implements the interactive Host Recovery & Fastboot runtime using real
 * `RecoveryMenu`, `RecoveryRenderer`, `BootMetadataStore`, and `FastbootServer`.
 * Platform flash/TCP/security adapters live in `HostBootAdapters.cpp`.
 */

#include "gbx/Simulator/HostBootModeRunner.hpp"

#include "gbx/Bootloader/LockdownPolicy.hpp"

namespace gbx::simulator
{
namespace
{

namespace bl = gbx::bootloader;

constexpr bl::u32 kLfsOffset = 0x520000U;
constexpr bl::u32 kLfsSize = 0x200000U;

} // namespace

HostBootModeRunner::HostBootModeRunner(HostBootFlash& bootFlash,
                                       HostNorFlashPort& norFlash) noexcept
    : m_norFlash(norFlash)
    , m_flash(bootFlash, norFlash)
    , m_store(m_flash)
    , m_fastboot(m_flash, m_transport, m_security, m_actions, m_staging.data(), m_staging.size())
{
}

void HostBootModeRunner::Enter(HostBootMode mode, std::span<std::uint16_t> framebuffer,
                               std::uint16_t fastbootTcpPort, std::uint64_t nowMs,
                               system_image::TDeckStorageClock* storageClock) noexcept
{
    m_fbPixels = framebuffer.size() >= bl::kFramebufferPixels ? framebuffer.data() : nullptr;
    m_fastbootPort = fastbootTcpPort;
    m_storageClock = storageClock;
    m_rescueMscActive = false;
    m_transition = HostBootTransition::None;
    m_actions.Reset();
    m_actions.SetNowMs(static_cast<bl::u32>(nowMs));
    LoadMetadata();
    ProbeSdUpdate();
    SyncMenuContext();
    m_fastboot.Reset();
    if (mode == HostBootMode::Fastboot)
    {
        m_menu.Enter(bl::RecoveryScreenId::FastbootIdle, false);
        m_transport.StartListen(m_fastbootPort);
    }
    else
    {
        m_transport.StopListen();
        m_menu.Enter(bl::RecoveryScreenId::RecoveryMain, false);
    }
    m_active = true;
    Render();
}

void HostBootModeRunner::Leave() noexcept
{
    m_transport.StopListen();
    m_active = false;
    m_transition = HostBootTransition::None;
}

void HostBootModeRunner::HandleInput(const bl::BootInputEvent& ev, std::uint64_t nowMs) noexcept
{
    if (!m_active)
    {
        return;
    }
    if (m_rescueMscActive)
    {
        if (ev.pressed && (ev.key == bl::BootInputKey::Back || ev.key == bl::BootInputKey::Enter))
        {
            m_rescueMscActive = false;
            m_menu.MarkDirty();
            Render();
        }
        return;
    }
    m_actions.SetNowMs(static_cast<bl::u32>(nowMs));
    const auto prevScreen = m_menu.CurrentScreen();
    const auto req = m_menu.HandleInput(ev);
    if (m_menu.CurrentScreen() == bl::RecoveryScreenId::ApplyUpdateSd &&
        prevScreen != bl::RecoveryScreenId::ApplyUpdateSd)
    {
        ProbeSdUpdate();
        SyncMenuContext();
    }
    if (req.kind != bl::RecoveryActionKind::None)
    {
        HandleAction(req);
    }
    Render();
}

void HostBootModeRunner::Tick(std::uint64_t nowMs) noexcept
{
    if (!m_active)
    {
        return;
    }
    m_actions.SetNowMs(static_cast<bl::u32>(nowMs));
    m_menu.Tick(static_cast<bl::u32>(nowMs));
    m_transport.PollNetwork();
    m_fastboot.Poll();
    bl::FastbootPendingReboot pending = bl::FastbootPendingReboot::None;
    if (m_fastboot.ConsumePendingReboot(pending))
    {
        m_transition = (pending == bl::FastbootPendingReboot::System)
                           ? HostBootTransition::RebootNormal
                           : ((pending == bl::FastbootPendingReboot::Recovery)
                                  ? HostBootTransition::RebootRecovery
                                  : ((pending == bl::FastbootPendingReboot::Bootloader)
                                         ? HostBootTransition::RebootFastboot
                                         : HostBootTransition::PowerOff));
    }
    if (m_actions.Transition() != HostBootTransition::None)
    {
        m_transition = m_actions.Transition();
    }
    if (m_menu.ConsumeDirty() || m_fastboot.UiState().dirty)
    {
        Render();
    }
}

void HostBootModeRunner::Render() noexcept
{
    if (!m_active || m_fbPixels == nullptr)
    {
        return;
    }
    m_state.screen = m_menu.CurrentScreen();
    m_state.selectedRow = m_menu.SelectedRow();
    m_state.scrubSd = m_menu.ScrubSd();
    m_state.logScroll = m_menu.LogScroll();
    m_state.pendingUnlockConfirm = m_menu.PendingUnlockConfirm();
    m_state.wipe = m_menu.WipeState();
    m_state.fastboot = m_fastboot.UiState();
    bl::RecoveryRenderer renderer{m_fbPixels};
    renderer.Render(m_state);
    if (m_rescueMscActive)
    {
        bl::Canvas c{m_fbPixels};
        c.FillRect(16, 76, 288, 88, bl::palette::kBar);
        c.DrawText(160, 92, "Rescue USB Mass Storage", bl::palette::kInk, 2, 0.5F);
        c.DrawText(160, 114, "SD image synced to sdcard.img", bl::palette::kMeta, 2, 0.5F);
        c.DrawText(160, 138, "Press Back or Enter to return", bl::palette::kBlue, 2, 0.5F);
    }
    (void)m_menu.ConsumeDirty();
    m_fastboot.ClearDirty();
}

HostBootTransition HostBootModeRunner::ConsumeTransition() noexcept
{
    const auto t = m_transition;
    m_transition = HostBootTransition::None;
    return t;
}

bool HostBootModeRunner::InjectFastbootCommand(std::string_view cmd, std::span<char> outResp,
                                               std::size_t& outLen) noexcept
{
    outLen = 0U;
    if (!m_active)
    {
        return false;
    }
    m_transport.QueueInjectedRx(cmd);
    m_fastboot.Poll();
    outLen = m_transport.TakeTx(outResp);
    Render();
    return outLen > 0U;
}

void HostBootModeRunner::LoadMetadata() noexcept
{
    m_state = {};
    m_state.productName = "T-Deck Plus";
    m_state.otaValid = m_store.LoadOta(m_state.ota);
    if (!m_state.otaValid)
    {
        m_state.ota = bl::BootMetadataStore::DefaultOta();
        m_state.ota.slots[0].health_state = bl::BootSlotHealthState::ConfirmedHealthy;
        m_state.ota.slots[0].image_size_bytes = 1048576U;
        m_state.ota.slots[0].image_version_code = 1U;
        m_state.ota.slots[1].health_state = bl::BootSlotHealthState::ConfirmedHealthy;
        m_state.ota.slots[1].image_size_bytes = 1048576U;
        m_state.ota.slots[1].image_version_code = 1U;
        m_state.otaValid = m_store.CommitOta(m_state.ota).is_ok();
    }
    m_state.bcbValid = m_store.LoadControlBlock(m_state.bcb);
    if (!m_state.bcbValid)
    {
        m_state.bcb = bl::BootMetadataStore::DefaultControlBlock();
        m_state.bcbValid = m_store.CommitControlBlock(m_state.bcb).is_ok();
    }
    m_security.SetOwnerKeyPresent(m_state.bcb.owner_key_present != 0U);
    m_state.eventLogValid = m_store.LoadEventLog(m_state.eventLog);
    if (!m_state.eventLogValid)
    {
        m_state.eventLog = bl::BootMetadataStore::EmptyEventLog();
    }
    m_state.security = m_security.ReadSnapshot();
}

void HostBootModeRunner::SyncMenuContext() noexcept
{
    m_menu.SetContext(m_state.ota, m_state.otaValid, m_state.bcb, m_state.bcbValid,
                      m_state.security, m_state.sdUpdate);
}

void HostBootModeRunner::HandleAction(const bl::RecoveryActionRequest& action) noexcept
{
    switch (action.kind)
    {
    case bl::RecoveryActionKind::RebootSystem:
        m_transition = HostBootTransition::RebootNormal;
        break;
    case bl::RecoveryActionKind::EnterFastbootMode:
        m_menu.Enter(bl::RecoveryScreenId::FastbootIdle, false);
        m_transport.StartListen(m_fastbootPort);
        break;
    case bl::RecoveryActionKind::PowerOff:
        m_transition = HostBootTransition::PowerOff;
        break;
    case bl::RecoveryActionKind::ExecuteWipeXip:
        ExecuteWipeXip();
        break;
    case bl::RecoveryActionKind::ExecuteFactoryReset:
        ExecuteFactoryReset();
        break;
    case bl::RecoveryActionKind::SwitchSlot:
    case bl::RecoveryActionKind::ConfirmActiveSlot:
    case bl::RecoveryActionKind::MarkActiveBad:
        HandleSlotAction(action);
        break;
    case bl::RecoveryActionKind::ConfirmPhysicalUnlock:
    case bl::RecoveryActionKind::CancelPhysicalUnlock:
    case bl::RecoveryActionKind::AttemptLockdown:
        HandleLockdownAction(action.kind);
        break;
    case bl::RecoveryActionKind::InstallSdUpdate:
        ExecuteSdUpdate();
        break;
    case bl::RecoveryActionKind::RescueMassStorage:
        ExecuteRescueMassStorage();
        break;
    default:
        break;
    }
}

void HostBootModeRunner::HandleSlotAction(const bl::RecoveryActionRequest& action) noexcept
{
    if (action.kind == bl::RecoveryActionKind::SwitchSlot)
    {
        m_state.ota.active_slot = action.targetSlot;
    }
    else if (action.kind == bl::RecoveryActionKind::ConfirmActiveSlot)
    {
        (void)m_state.ota.confirm_active_slot();
    }
    else
    {
        const std::size_t idx = (m_state.ota.active_slot == bl::BootSlotId::SlotB) ? 1U : 0U;
        m_state.ota.slots[idx].health_state = bl::BootSlotHealthState::Corrupt;
        m_state.ota.slots[idx].remaining_boot_attempts = 0U;
    }
    m_state.otaValid = m_store.CommitOta(m_state.ota).is_ok();
    SyncMenuContext();
    m_menu.MarkDirty();
}

void HostBootModeRunner::HandleLockdownAction(bl::RecoveryActionKind kind) noexcept
{
    if (kind == bl::RecoveryActionKind::ConfirmPhysicalUnlock)
    {
        m_fastboot.ConfirmPhysicalUnlock();
        m_menu.SetPendingUnlockConfirm(false);
        m_state.bcbValid = m_store.LoadControlBlock(m_state.bcb);
    }
    else if (kind == bl::RecoveryActionKind::CancelPhysicalUnlock)
    {
        m_fastboot.CancelPhysicalUnlock();
        m_menu.SetPendingUnlockConfirm(false);
    }
    else
    {
        const char* reason = nullptr;
        m_state.security = m_security.ReadSnapshot();
        if (bl::LockdownGuard::RequestLock(m_state.bcb, m_state.security, reason))
        {
            m_state.bcbValid = m_store.CommitControlBlock(m_state.bcb).is_ok();
        }
    }
    SyncMenuContext();
    m_menu.MarkDirty();
}

void HostBootModeRunner::ExecuteWipeXip() noexcept
{
    m_menu.BeginWipe(false, 32U);
    m_menu.ShowScreen(bl::RecoveryScreenId::WipeProgress);
    for (bl::u32 i = 0U; i < 32U; ++i)
    {
        m_menu.RecordWipeSector(0x720000U + (i * bl::kDefaultFlashSectorBytes), false);
    }
    m_menu.FinishWipe(true, "XIP cache wiped");
}

void HostBootModeRunner::ExecuteFactoryReset() noexcept
{
    const bl::u32 sectors = kLfsSize / bl::kDefaultFlashSectorBytes;
    m_menu.BeginWipe(true, sectors);
    m_menu.ShowScreen(bl::RecoveryScreenId::WipeProgress);
    for (bl::u32 i = 0U; i < sectors; ++i)
    {
        const bl::u32 addr = kLfsOffset + (i * bl::kDefaultFlashSectorBytes);
        const bool ok = m_flash.EraseSector(addr).is_ok();
        m_menu.RecordWipeSector(addr, true);
        if (!ok)
        {
            m_menu.FinishWipe(false, "Flash erase error");
            return;
        }
    }
    (void)m_norFlash.Flush();
    m_menu.FinishWipe(true, "Factory reset complete");
}

} // namespace gbx::simulator
