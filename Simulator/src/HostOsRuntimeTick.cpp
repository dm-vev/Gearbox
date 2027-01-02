/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   HostOsRuntimeTick.cpp
 *
 * Periodic tick loop, power/battery telemetry updates, framebuffer rendering,
 * input notifications, and system/Wi-Fi callbacks for `HostOsRuntime`.
 */

#include "gbx/Simulator/HostOsRuntime.hpp"

#include "TDeckInputPump.hpp"
#include "TDeckPlusCrypto.hpp"
#include "TDeckShellPersistence.hpp"
#include "gbx/Applications/Terminal/TerminalLiveSession.hpp"
#include "gbx/Simulator/HostNetworkCallbacks.hpp"

namespace gbx::simulator
{
namespace
{

namespace sys = gbx::system_image;
using gbx::apps::desktop_shell::ActiveAppId;
using gbx::apps::desktop_shell::SystemAction;

HostOsRuntime* g_tickActiveHostOs = nullptr;

} // namespace

namespace host_os_detail
{
void SetActiveHostOs(HostOsRuntime* os) noexcept
{
    g_tickActiveHostOs = os;
}
} // namespace host_os_detail

void HostOsRuntime::TickBootMode(std::uint64_t nowMs) noexcept
{
    m_bootRunner.Tick(nowMs);
    const HostBootTransition tr = m_bootRunner.ConsumeTransition();
    if (tr == HostBootTransition::RebootNormal)
    {
        m_bootRunner.Leave();
        m_activeMode = HostBootMode::NormalOs;
        m_config.initialMode = HostBootMode::NormalOs;
        m_rebootRequested = true;
    }
    else if (tr == HostBootTransition::RebootRecovery)
    {
        EnterBootMode(HostBootMode::Recovery, nowMs);
    }
    else if (tr == HostBootTransition::RebootFastboot)
    {
        EnterBootMode(HostBootMode::Fastboot, nowMs);
    }
    else if (tr == HostBootTransition::PowerOff)
    {
        m_exitRequested = true;
    }
}

void HostOsRuntime::Tick(std::uint64_t nowMs) noexcept
{
    if (!m_booted || m_shell == nullptr || m_services == nullptr)
    {
        return;
    }
    if (m_modeSwitchRequested)
    {
        m_modeSwitchRequested = false;
        EnterBootMode(m_pendingMode, nowMs);
        return;
    }
    if (m_activeMode != HostBootMode::NormalOs)
    {
        TickBootMode(nowMs);
        return;
    }
    (void)m_kernel.FeedCore0Watchdog(nowMs);
    m_kernel.RunCore1Step(nowMs);
    (void)m_kernel.CheckWatchdogs(nowMs);
    m_radioGnss.Tick(nowMs, HostRtcHardwarePort::ReadHostUtcSeconds());
    if (m_services->IsAudioStreamActive() || m_lastServiceMs == 0ULL ||
        (nowMs - m_lastServiceMs) >= 20ULL)
    {
        m_lastServiceMs = nowMs;
        m_services->TickAll(nowMs);
        m_assembly.TickCore0(nowMs);
    }
    const auto utcNow = m_storageClock.NowUtc();
    const std::uint64_t epochSec =
        static_cast<std::uint64_t>(utcNow.unix_seconds > 0LL ? utcNow.unix_seconds : 0LL);
    const bool synced =
        (m_storageClock.Clock().SyncSource() != api::system::TimeSyncSource::Unsynced);
    m_bridgeTransport.Poll(nowMs, epochSec, synced);
    const auto* ra = m_assembly.RadioAudio();
    m_audioBridge.PumpCapture(ra != nullptr && ra->IsRecording());
    if (m_shell->CurrentApp() == ActiveAppId::Terminal && m_liveCtx.terminal != nullptr)
    {
        std::array<char, 256U> sshRx{};
        (void)m_liveCtx.terminal->PollReceive(sshRx);
    }
    if (m_lastBatteryMs == 0ULL || (nowMs - m_lastBatteryMs) >= 1000ULL)
    {
        m_lastBatteryMs = nowMs;
        RefreshPowerTelemetry(nowMs);
    }
    if (m_lastLivePushMs == 0ULL || (nowMs - m_lastLivePushMs) >= 1000ULL)
    {
        m_lastLivePushMs = nowMs;
        sys::detail::PushLiveClockGnss(nowMs, m_storageClock, *m_services, *m_shell);
    }
    if (m_shell->IsAnimating() || m_shell->NeedsContinuousTick() ||
        (nowMs - m_lastTickMs) >= 1000ULL)
    {
        m_lastTickMs = nowMs;
        m_shell->Tick(nowMs);
    }
}

void HostOsRuntime::RefreshPowerTelemetry(std::uint64_t nowMs) noexcept
{
    std::uint8_t pct = 88U;
    bool charging = true;
    std::uint16_t mv = 4080U;
    ReadHostBatteryStatus(pct, charging, mv);
    m_shell->SetBatteryState(pct, charging);
    const auto target = m_powerSup.Evaluate({nowMs, m_lastInputMs,
                                             sys::detail::MapProfile(m_shell->ActiveProfile()),
                                             m_shell->IsAnimating(), m_shell->NeedsContinuousTick(),
                                             m_shell->NeedsGpsFix(), charging, mv, pct, false});
    m_lastBacklightPct = target.targetBacklightPercent;
    if (m_shell->CurrentApp() == ActiveAppId::Profiles)
    {
        const auto rem = static_cast<std::uint16_t>(target.estimatedRemainingMinutes / 6U);
        m_shell->SetPowerTelemetry({mv, target.targetCpuFreqMhz, target.estimatedCurrentMa, rem,
                                    static_cast<std::uint8_t>(target.tier),
                                    target.targetBacklightPercent,
                                    static_cast<std::uint8_t>(target.loraMode), true});
    }
}

void HostOsRuntime::Render() noexcept
{
    if (!m_booted || m_psram == nullptr)
    {
        return;
    }
    if (m_activeMode != HostBootMode::NormalOs)
    {
        m_bootRunner.Render();
    }
    else if (m_shell != nullptr)
    {
        m_shell->Render(m_psram->FramebufferPixels());
        if (auto* osSvc = m_assembly.OsServices(); osSvc != nullptr)
        {
            osSvc->CompositeOverlay(m_psram->FramebufferPixels(), m_lastTickMs);
        }
    }
}

void HostOsRuntime::NotifyUserInput(std::uint64_t nowMs) noexcept
{
    m_lastInputMs = nowMs;
    if (m_sleeping)
    {
        m_sleeping = false;
        if (m_shell != nullptr)
        {
            m_shell->MarkDirty();
        }
    }
}

void HostOsRuntime::ToggleImeLayout(std::uint64_t nowMs) noexcept
{
    if (m_services != nullptr && m_shell != nullptr)
    {
        m_services->Ime().ToggleLayout();
        m_shell->MarkDirty();
        m_lastInputMs = nowMs;
    }
}

void HostOsRuntime::ToggleGps() noexcept
{
    m_radioGnss.SetGpsEnabled(!m_radioGnss.IsGpsEnabled());
}

void HostOsRuntime::EnterBootMode(HostBootMode mode, std::uint64_t nowMs) noexcept
{
    if (mode == HostBootMode::NormalOs)
    {
        m_bootRunner.Leave();
        m_activeMode = HostBootMode::NormalOs;
        if (m_shell != nullptr)
        {
            m_shell->MarkDirty();
        }
        return;
    }
    if (m_psram == nullptr)
    {
        return;
    }
    SyncStorage();
    m_sleeping = false;
    m_activeMode = mode;
    m_bootRunner.Enter(mode, m_psram->FramebufferPixels(), m_config.fastbootTcpPort, nowMs,
                       &m_storageClock);
}

void HostOsRuntime::HandleBootInput(const bootloader::BootInputEvent& ev,
                                    std::uint64_t nowMs) noexcept
{
    if (m_activeMode != HostBootMode::NormalOs)
    {
        m_bootRunner.HandleInput(ev, nowMs);
    }
}

void HostOsRuntime::SyncStorage() noexcept
{
    (void)m_storageClock.SyncAllMounted();
    (void)m_norFlash.Flush();
    (void)m_bootFlash.Flush();
    (void)m_sdBackend.Flush();
}

std::span<std::uint16_t> HostOsRuntime::FramebufferPixels() noexcept
{
    return (m_psram != nullptr) ? m_psram->FramebufferPixels() : std::span<std::uint16_t>{};
}

HostOsHealth HostOsRuntime::QueryHealth() const noexcept
{
    bool gnssValid = false;
    if (m_services != nullptr)
    {
        const auto fix = m_services->Navigation().LatestFix();
        gnssValid = fix.has_value() && fix->valid;
    }
    return {m_booted,
            m_flashMounted,
            m_sdMounted,
            m_all18Bound,
            (m_shell != nullptr) && m_shell->Security().m_oobe.m_completed,
            gnssValid,
            m_audioBridge.IsSinkAttached(),
            m_bridgeTransport.IsAttached(),
            m_radioGnss.IsLoraUdpOpen(),
            m_daemonsStarted,
            m_packagesRegistered};
}

void HostOsRuntime::OnSystemAction(void* ctx, SystemAction action) noexcept
{
    auto* self = static_cast<HostOsRuntime*>(ctx);
    if (self == nullptr)
    {
        return;
    }
    self->m_lastAction = action;
    if (action == SystemAction::EnterSleep)
    {
        self->m_sleeping = true;
        return;
    }
    if (action == SystemAction::PanicWipe)
    {
        if (auto* osSvc = self->m_assembly.OsServices(); osSvc != nullptr)
        {
            osSvc->ExecutePanicWipe();
        }
        sys::detail::WipeFlashSecrets(self->m_storageClock, self->m_liveCtx);
        self->SyncStorage();
        self->m_rebootRequested = true;
        return;
    }
    self->SyncStorage();
    if (action == SystemAction::RebootNormal)
    {
        self->m_rebootRequested = true;
    }
    else if (action == SystemAction::RebootRecovery)
    {
        self->m_pendingMode = HostBootMode::Recovery;
        self->m_modeSwitchRequested = true;
    }
    else if (action == SystemAction::RebootFastboot)
    {
        self->m_pendingMode = HostBootMode::Fastboot;
        self->m_modeSwitchRequested = true;
    }
    else
    {
        self->m_exitRequested = true;
    }
}

bool HostOsRuntime::HookScanWifi(void*, apps::desktop_shell::LiveWifiScanEntry* outEntries,
                                 std::size_t maxEntries, std::size_t& outCount) noexcept
{
    return HostScanWifiNetworks(outEntries, maxEntries, outCount);
}

bool HostOsRuntime::HookConnectWifi(void*, std::string_view ssid, std::string_view) noexcept
{
    if (g_tickActiveHostOs == nullptr || ssid.empty())
    {
        return false;
    }
    g_tickActiveHostOs->m_liveCtx.bridgeStatus.wifiConnected = true;
    g_tickActiveHostOs->m_liveCtx.bridgeStatus.wifiRssiDbm = -48;
    if (auto* bridge = g_tickActiveHostOs->m_assembly.BridgeSync(); bridge != nullptr)
    {
        bridge->UpdateWifiLink(true, -48, {192U, 168U, 1U, 50U}, {192U, 168U, 1U, 1U});
    }
    return true;
}

} // namespace gbx::simulator
