/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellStatus.hpp
 */
#pragma once
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Applications/MailClient/MailLiveBinding.hpp"
#include "gbx/Applications/MediaPlayer/MediaLiveAudioBinding.hpp"
#include "gbx/Applications/MeshCommunicator/MeshLiveBinding.hpp"
#include "gbx/Applications/TelegramCommunicator/TelegramLiveBinding.hpp"
#include <algorithm>

namespace gbx::apps::desktop_shell::indicators
{
using api::user_interface::StatusBarState;
using api::user_interface::StatusRadioMode;
using api::user_interface::StatusWifiMode;

inline void RecordRecentApp(std::array<ActiveAppId, 4U>& tasks, ActiveAppId appId) noexcept
{
    auto it = std::find(tasks.begin(), tasks.end(), appId);
    if (it == tasks.end())
    {
        it = tasks.end() - 1;
        *it = appId;
    }
    std::rotate(tasks.begin(), it, it + 1);
}

inline void ResetTasks(DesktopShell& sh, std::array<ActiveAppId, 4U>& tasks) noexcept
{
    const bool demo = sh.LiveContext() == nullptr;
    tasks.fill(ActiveAppId::None);
    if (demo)
    {
        tasks = {ActiveAppId::TelegramCommunicator, ActiveAppId::OfflineMaps,
                 ActiveAppId::PocketPim, ActiveAppId::Shell};
    }
    (void)sh.MutableLauncher().SetUnreadCount("gbx.mesh", 0U);
    (void)sh.MutableLauncher().SetUnreadCount("gbx.telegram", demo ? 3U : 0U);
    (void)sh.MutableLauncher().SetUnreadCount("gbx.mail", demo ? 2U : 0U);
}

inline void DemoStatus(const DesktopShell& sh, StatusBarState& bar) noexcept
{
    const auto& pol = sh.Profiles().ActivePolicy();
    bar.m_radioMode = pol.loraRxEnabled ? StatusRadioMode::MeshCore : StatusRadioMode::Off;
    bar.m_rssiBars = pol.loraRxEnabled ? 4U : 0U;
    bar.m_signalStale = false;
    bar.m_wifiMode = pol.wifiAutoSyncEnabled ? StatusWifiMode::Connected : StatusWifiMode::Sleeping;
    bar.m_unreadCount = 5U;
    bar.m_outboxCount = 2U;
}

inline std::uint16_t Badge(std::uint32_t count) noexcept
{
    return static_cast<std::uint16_t>(std::min<std::uint32_t>(count, UINT16_MAX));
}

inline LiveIndicators Read(const DesktopShellLiveContext& ctx, bool receive,
                           std::uint64_t nowMs) noexcept
{
    LiveIndicators result{};
    result.mailAvailable = ctx.mail != nullptr;
    result.telegramAvailable = ctx.telegram != nullptr;
    result.meshAvailable = ctx.mesh != nullptr;
    if (ctx.mail)
    {
        result.mail =
            Badge(static_cast<std::uint32_t>(ctx.mail->Model().GetFolderCounts().inboxUnread));
    }
    if (ctx.telegram)
    {
        result.telegram = Badge(ctx.telegram->Controller().TotalUnmutedUnread());
    }
    if (ctx.mesh)
    {
        result.mesh = Badge(static_cast<std::uint32_t>(ctx.mesh->Controller().TotalUnreadCount()));
        result.meshReceiving = receive && ctx.meshReceiving;
        result.meshFresh = result.meshReceiving && ctx.meshRssiDbm > -140 && ctx.meshRssiDbm < 0 &&
                           nowMs >= ctx.meshHeardMs && nowMs - ctx.meshHeardMs < 60000U;
    }
    if (ctx.media)
    {
        const auto& deck = ctx.media->Deck();
        result.mediaActive = ctx.media->MemoPlaying() ||
                             deck.GetPlaybackState() == media_player::PlaybackState::Playing ||
                             deck.GetRecorderState() == media_player::RecorderState::Recording;
    }
    result.bridgeOnline = ctx.bridgeStatus.bridgeConnected;
    return result;
}

// Reserve zero for no link. Scale the two radios over their respective useful ranges.
inline std::uint8_t Bars(int dbm, int weak, int strong) noexcept
{
    const int range = strong - weak;
    const int level = std::clamp(dbm, weak, strong) - weak;
    return static_cast<std::uint8_t>(1 + (6 * level + range / 2) / range);
}

inline void ApplyRadio(const DesktopShell& sh, const DesktopShellLiveContext& ctx,
                       const LiveIndicators& live, StatusBarState& bar) noexcept
{
    const bool wifi =
        ctx.bridgeStatus.wifiConnected && sh.ActiveProfile() != profiles::ProfileId::Airplane;
    bar.m_wifiMode = wifi ? StatusWifiMode::Connected : StatusWifiMode::Sleeping;
    bar.m_radioMode = StatusRadioMode::Off;
    if (live.meshReceiving)
    {
        bar.m_radioMode =
            ctx.mesh->Controller().ActiveProtocol() == api::mesh_radio::MeshProtocolKind::MeshCore
                ? StatusRadioMode::MeshCore
                : StatusRadioMode::Meshtastic;
    }
    int dbm = ctx.wifiRssiMeasured ? ctx.bridgeStatus.wifiRssiDbm : 0;
    if (wifi && dbm == 0)
    {
        const auto ssid = sh.Security().m_oobe.m_wifiSsid.view();
        for (const auto& ap : ctx.wifiScan)
        {
            if (!ssid.empty() && ap.ssid.view() == ssid)
            {
                dbm = ap.rssi_dbm;
                break;
            }
        }
    }
    const bool measured = wifi && dbm < 0 && dbm >= -127;
    bar.m_signalStale = !measured && !live.meshFresh;
    bar.m_rssiBars = measured         ? Bars(dbm, -90, -50)
                     : live.meshFresh ? Bars(ctx.meshRssiDbm, -130, -70)
                                      : static_cast<std::uint8_t>(wifi ? 1 : 0);
}

inline std::array<ActiveAppId, 4U> Tasks(ActiveAppId active, const LiveIndicators& data) noexcept
{
    using A = ActiveAppId;
    std::array<A, 4U> tasks{};
    std::size_t count = 0;
    if (active != A::None)
    {
        tasks[count++] = active;
    }
    if (data.mediaActive && active != A::MediaPlayer)
    {
        tasks[count++] = A::MediaPlayer;
    }
    if (data.meshReceiving && active != A::MeshCommunicator)
    {
        tasks[count] = A::MeshCommunicator;
    }
    return tasks;
}

inline void SyncLive(DesktopShell& sh, StatusBarState& bar, LiveIndicators& data,
                     std::array<ActiveAppId, 4U>& tasks, std::uint64_t nowMs) noexcept
{
    const auto& ctx = *sh.LiveContext();
    if (ctx.mesh && sh.ViewMode() == ShellViewMode::ActiveApp &&
        sh.CurrentApp() == ActiveAppId::MeshCommunicator && sh.ActiveSubTab() == 0U)
    {
        auto& mesh = ctx.mesh->Controller();
        if (const auto* thread = mesh.ActiveThread();
            thread && !thread->parked && thread->unreadCount)
        {
            mesh.MarkActiveRead();
            ctx.mesh->Changed();
        }
    }
    const auto next = Read(ctx, sh.Profiles().ActivePolicy().loraRxEnabled, nowMs);
    const auto running = Tasks(sh.CurrentApp(), next);
    const auto previous = bar;
    ApplyRadio(sh, ctx, next, bar);
    bar.m_unreadCount = Badge(static_cast<std::uint32_t>(next.mail) + next.telegram + next.mesh);
    bar.m_outboxCount = ctx.bridgeStatus.pendingOutbox;
    if (data != next || running != tasks || previous != bar)
    {
        (void)sh.MutableLauncher().SetUnreadCount("gbx.mesh", next.mesh);
        (void)sh.MutableLauncher().SetUnreadCount("gbx.telegram", next.telegram);
        (void)sh.MutableLauncher().SetUnreadCount("gbx.mail", next.mail);
        tasks = running;
        data = next;
        sh.MarkDirty();
    }
}
} // namespace gbx::apps::desktop_shell::indicators
