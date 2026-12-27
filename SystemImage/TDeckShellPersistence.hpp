/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckShellPersistence.hpp
 *
 * Loads and persists DesktopShell preferences (theme, language, unlock/panic
 * PINs, OOBE completion, timezone, Wi-Fi profile, and CompanionBridge endpoint)
 * to `/flash`, wipes secrets on PanicWipe, and pushes live clock/GNSS snapshots.
 */

#pragma once

#include <cstdint>
#include <string_view>

#include "TDeckLiveServices.hpp"
#include "TDeckStorageClock.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

namespace gbx::system_image::detail
{

/// @brief Loads persisted theme, language, PINs, OOBE flag, and bridge host into `shell`.
inline void LoadPersistedSettingsIntoShell(TDeckStorageClock& sc,
                                           apps::desktop_shell::DesktopShell& shell,
                                           apps::desktop_shell::DesktopShellLiveContext& liveCtx,
                                           std::uint64_t nowMs) noexcept
{
    using Scope = environment::settings_broker_service::SettingsScope;
    using apps::desktop_shell::DesktopShell;
    auto& repo = sc.Settings();
    auto& store = repo.Store();
    if (const auto t = repo.Theme(); t.has_value() && t.value() == "daylight")
    {
        shell.SetThemeMode(DesktopShell::UiThemeMode::DaylightHighContrast);
    }
    if (const auto l = repo.Language(); l.has_value() && l.value() == "ru")
    {
        shell.SetLocale(DesktopShell::Locale::Russian);
    }
    const auto uPin = store.Get(Scope::System, "auth.unlock_pin");
    const auto pPin = store.Get(Scope::System, "auth.panic_pin");
    if (uPin.has_value() || pPin.has_value())
    {
        shell.ConfigurePins(uPin.has_value() ? uPin.value() : std::string_view{},
                            pPin.has_value() ? pPin.value() : std::string_view{});
    }
    const auto host = store.Get(Scope::System, "bridge.host");
    const std::string_view resolved = (host.has_value() && !host.value().empty())
                                          ? host.value()
                                          : apps::desktop_shell::kDefaultBridgeHost;
    (void)liveCtx.bridgeStatus.endpoint.assign(resolved);
    const auto oobe = store.Get(Scope::System, "sys.oobe_done");
    if (!oobe.has_value() || oobe.value() != "1")
    {
        shell.StartOobe(nowMs);
    }
}

/// @brief Flushes a `LiveSettingsSnapshot` immediately to `/flash/config/settings.gbx`.
inline void
SavePersistedSettingsSnapshot(TDeckStorageClock& sc,
                              apps::desktop_shell::DesktopShellLiveContext& liveCtx,
                              const apps::desktop_shell::LiveSettingsSnapshot& snap) noexcept
{
    using Scope = environment::settings_broker_service::SettingsScope;
    auto& repo = sc.Settings();
    auto& store = repo.Store();
    (void)repo.SetTheme(snap.theme.view());
    (void)repo.SetLanguage(snap.language.view());
    (void)store.Set(Scope::System, "auth.unlock_pin", snap.unlockPin.view());
    (void)store.Set(Scope::System, "auth.panic_pin", snap.panicPin.view());
    const std::string_view host = snap.bridgeHost.view().empty()
                                      ? apps::desktop_shell::kDefaultBridgeHost
                                      : snap.bridgeHost.view();
    (void)store.Set(Scope::System, "bridge.host", host);
    (void)store.Set(Scope::System, "bridge.token", snap.bridgeToken.view());
    (void)store.Set(Scope::System, "sys.oobe_done", snap.oobeCompleted ? "1" : "0");
    (void)liveCtx.bridgeStatus.endpoint.assign(host);
    if (!snap.wifiSsid.view().empty())
    {
        environment::settings_broker_service::WifiProfileRecord rec{};
        rec.occupied = true;
        (void)rec.ssid.assign(snap.wifiSsid.view());
        (void)rec.secret.assign(snap.wifiPassword.view());
        (void)repo.UpsertWifiProfile(rec);
    }
    const auto tzOff = api::system::TimeZoneOffset::from_hours_minutes(snap.tzOffsetMinutes / 60,
                                                                       snap.tzOffsetMinutes % 60);
    (void)sc.Clock().SetTimeZoneOffset(tzOff, &sc.RtcAdapter());
    (void)repo.SaveFlashState(sc.Storage());
    (void)sc.SyncAllMounted();
}

/// @brief Wipes `/flash/sys/` secrets, settings, PINs, and bridge credentials on PanicWipe.
inline void WipeFlashSecrets(TDeckStorageClock& sc,
                             apps::desktop_shell::DesktopShellLiveContext& liveCtx) noexcept
{
    const auto caller = VfsStorageFileAdapter::SystemCaller();
    std::uint64_t cookie = 0ULL;
    for (int i = 0; i < 64; ++i)
    {
        GbxDirectoryEntry entry{};
        const auto ok = sc.Vfs().ReadDir("/flash/sys", cookie, entry, caller);
        if (!ok.has_value() || !ok.value())
        {
            break;
        }
        foundation::StaticString<64U> path{};
        if (entry.type != GBX_NODE_DIRECTORY && path.append("/flash/sys/") &&
            path.append(std::string_view{entry.name, entry.name_length}))
        {
            (void)sc.Vfs().Unlink(path.view(), caller);
        }
        cookie = entry.next_cookie;
    }
    (void)sc.Vfs().Unlink("/flash/config/settings.gbx", caller);
    (void)sc.Vfs().Unlink("/flash/config/wifi.gbx", caller);
    sc.Settings().Store().Clear();
    liveCtx.bridgeStatus.endpoint.clear();
    liveCtx.bridgeStatus.wifiConnected = false;
    liveCtx.bridgeStatus.bridgeConnected = false;
}

/// @brief Pushes live wall-clock date/time and GNSS fix from OS services into `DesktopShell`.
inline void PushLiveClockGnss(TDeckStorageClock& sc, TDeckLiveServices& services,
                              apps::desktop_shell::DesktopShell& shell) noexcept
{
    const auto local = sc.NowLocal();
    const auto utc = sc.NowUtc();
    apps::desktop_shell::LiveWallClockSnapshot wc{};
    wc.year = static_cast<std::uint16_t>(local.year);
    wc.month = local.month;
    wc.day = local.day;
    wc.weekday = local.weekday;
    wc.hour = local.hour;
    wc.minute = local.minute;
    wc.second = local.second;
    wc.tzOffsetMinutes = static_cast<std::int16_t>(sc.Clock().TimeZone().total_offset_minutes());
    wc.utcEpochSeconds =
        static_cast<std::uint64_t>(utc.unix_seconds > 0LL ? utc.unix_seconds : 0LL);
    wc.synced = (sc.Clock().SyncSource() != api::system::TimeSyncSource::Unsynced);
    shell.SetLiveWallClock(wc);
    apps::desktop_shell::LiveGnssSnapshot gnss{};
    if (const auto fix = services.Navigation().LatestFix(); fix.has_value() && fix.value().valid)
    {
        gnss.latMicroDeg = fix.value().position.latE7 / 10;
        gnss.lonMicroDeg = fix.value().position.lonE7 / 10;
        gnss.altMm = fix.value().position.altMm;
        gnss.satellites = fix.value().satellitesUsed;
        gnss.hasFix = true;
    }
    shell.SetLiveGnss(gnss);
}

} // namespace gbx::system_image::detail
