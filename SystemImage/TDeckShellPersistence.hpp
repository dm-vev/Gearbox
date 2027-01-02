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

#include <array>
#include <cstdint>
#include <string_view>

#include "TDeckLiveServices.hpp"
#include "TDeckRadioProfile.hpp"
#include "TDeckStorageClock.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::system_image::detail
{

/// @brief Parses a signed base-10 integer within `int16_t` range without heap or exceptions.
[[nodiscard]] inline bool ParseSignedI16(std::string_view text, std::int16_t& out) noexcept
{
    if (text.empty())
    {
        return false;
    }
    std::size_t i = 0U;
    bool neg = false;
    if (text[0U] == '-')
    {
        neg = true;
        i = 1U;
    }
    else if (text[0U] == '+')
    {
        i = 1U;
    }
    if (i >= text.size())
    {
        return false;
    }
    std::int32_t acc = 0;
    for (; i < text.size(); ++i)
    {
        const char ch = text[i];
        if (ch < '0' || ch > '9')
        {
            return false;
        }
        acc = (acc * 10) + (ch - '0');
        if (acc > 32767)
        {
            return false;
        }
    }
    out = static_cast<std::int16_t>(neg ? -acc : acc);
    return true;
}

// Value 3 was RU864. It has no hardware profile and must not select RU868.
inline api::mesh_radio::RadioRegionCode ResolveRegion(std::uint8_t id) noexcept
{
    using R = api::mesh_radio::RadioRegionCode;
    constexpr std::array<R, 6U> regions{R::Eu868, R::Us915,  R::As923,
                                        R::Unset, R::Anz915, R::Ru868};
    return id < regions.size() ? regions[id] : R::Unset;
}

inline apps::desktop_shell::LiveRadioSettings
LoadRadioSettings(TDeckStorageClock& sc, api::mesh_radio::MeshProtocolKind protocol) noexcept
{
    using Scope = environment::settings_broker_service::SettingsScope;
    using Preset = api::mesh_radio::ModemPresetKind;
    auto& store = sc.Settings().Store();
    const auto number = [&](std::string_view key, std::int16_t fallback) noexcept
    {
        std::int16_t v{};
        const auto raw = store.Get(Scope::System, key);
        return raw.has_value() && ParseSignedI16(*raw, v) ? v : fallback;
    };
    const auto id = number("radio.lora_region", 0);
    const auto p = number("radio.preset", -1);
    const auto power = number("radio.power", 14);
    auto preset = protocol == api::mesh_radio::MeshProtocolKind::MeshCore ? Preset::MeshCoreStandard
                                                                          : Preset::LongFast;
    if (p >= 0 && p <= 11 && SupportedPreset(protocol, static_cast<Preset>(p)))
    {
        preset = static_cast<Preset>(p);
    }
    return {static_cast<std::uint8_t>(id >= 0 && id <= 5 ? id : 3), preset,
            static_cast<std::int8_t>(power >= -9 && power <= 22 ? power : 14)};
}

inline void LoadPersistedSettingsIntoShell(TDeckStorageClock& sc,
                                           apps::desktop_shell::DesktopShell& shell,
                                           apps::desktop_shell::DesktopShellLiveContext& liveCtx,
                                           std::uint64_t nowMs) noexcept
{
    using Scope = environment::settings_broker_service::SettingsScope;
    auto& repo = sc.Settings();
    auto& store = repo.Store();
    apps::desktop_shell::LiveSettingsSnapshot snap{};
    if (const auto t = repo.Theme(); t.has_value() && !t.value().empty())
    {
        (void)snap.theme.assign(t.value());
    }
    if (const auto l = repo.Language(); l.has_value() && !l.value().empty())
    {
        (void)snap.language.assign(l.value());
    }
    if (const auto uPin = store.Get(Scope::System, "auth.unlock_pin"); uPin.has_value())
    {
        (void)snap.unlockPin.assign(uPin.value());
    }
    if (const auto pPin = store.Get(Scope::System, "auth.panic_pin"); pPin.has_value())
    {
        (void)snap.panicPin.assign(pPin.value());
    }
    const auto host = store.Get(Scope::System, "bridge.host");
    const std::string_view resolved = (host.has_value() && !host.value().empty())
                                          ? host.value()
                                          : apps::desktop_shell::kDefaultBridgeHost;
    (void)snap.bridgeHost.assign(resolved);
    if (const auto tok = store.Get(Scope::System, "bridge.token"); tok.has_value())
    {
        (void)snap.bridgeToken.assign(tok.value());
    }
    if (const auto ssid = store.Get(Scope::System, "wifi.ssid");
        ssid.has_value() && !ssid.value().empty())
    {
        const auto* wp = repo.FindWifiProfile(ssid.value());
        if (wp && (wp->security == environment::settings_broker_service::WifiSecurityMode::Open) ==
                      wp->secret.empty())
        {
            snap.wifiSsid = wp->ssid;
            snap.wifiPassword = wp->secret;
        }
    }
    if (const auto lr = store.Get(Scope::System, "radio.lora_region");
        lr.has_value() && lr.value().size() == 1U && lr.value()[0U] >= '0' && lr.value()[0U] <= '5')
    {
        snap.loraRegion = static_cast<std::uint8_t>(lr.value()[0U] - '0');
    }
    std::int16_t tzMin = static_cast<std::int16_t>(sc.Clock().TimeZone().total_offset_minutes());
    if (const auto tz = store.Get(Scope::System, "sys.tz_offset_min"); tz.has_value())
    {
        (void)ParseSignedI16(tz.value(), tzMin);
    }
    snap.tzOffsetMinutes = tzMin;
    const auto oobe = store.Get(Scope::System, "sys.oobe_done");
    snap.oobeCompleted = (oobe.has_value() && oobe.value() == "1");
    shell.ApplyPersistedSettings(snap);
    (void)liveCtx.bridgeStatus.endpoint.assign(resolved);
    if (!snap.oobeCompleted)
    {
        shell.StartOobe(nowMs);
    }
}

inline bool
CommitWifiProfile(TDeckStorageClock& sc, const apps::desktop_shell::DesktopShellLiveContext& live,
                  const apps::desktop_shell::LiveSettingsSnapshot& snap,
                  const environment::settings_broker_service::WifiProfileRecord& backup) noexcept
{
    using namespace environment::settings_broker_service;
    auto& repo = sc.Settings();
    auto& store = repo.Store();
    const auto previous = store.Get(SettingsScope::System, "wifi.ssid");
    foundation::StaticString<32U> oldName{};
    if (previous.has_value() && !oldName.assign(*previous))
    {
        return false;
    }
    const auto ssid = snap.wifiSsid.view();
    if (!store.Set(SettingsScope::System, "wifi.ssid", ssid).is_ok())
    {
        return false;
    }
    auto profile = backup;
    profile.ssid = snap.wifiSsid;
    profile.secret = snap.wifiPassword;
    if (profile.secret.empty())
    {
        profile.security = WifiSecurityMode::Open;
    }
    else if (!backup.occupied || backup.security == WifiSecurityMode::Open)
    {
        profile.security = WifiSecurityMode::Wpa2Psk;
        for (const auto& ap : live.wifiScan)
        {
            if (ap.ssid.view() == ssid &&
                ap.security_mode == api::networking::WifiSecurityMode::Wpa3Sae)
            {
                profile.security = WifiSecurityMode::Wpa3Sae;
            }
        }
    }
    if ((ssid.empty() || repo.UpsertWifiProfile(profile).is_ok()) &&
        repo.SaveFlashState(sc.Storage()).is_ok() && sc.SyncAllMounted().is_ok())
    {
        return true;
    }
    // A late radio attachment must not consume a failed save.
    (void)store.Set(SettingsScope::System, "wifi.ssid", oldName.view());
    if (backup.occupied)
    {
        (void)repo.UpsertWifiProfile(backup);
    }
    else if (!ssid.empty())
    {
        (void)repo.RemoveWifiProfile(ssid);
    }
    return false;
}

/// @brief Flushes a `LiveSettingsSnapshot` immediately to `/flash/config/settings.gbx`.
inline bool
SavePersistedSettingsSnapshot(TDeckStorageClock& sc,
                              apps::desktop_shell::DesktopShellLiveContext& liveCtx,
                              const apps::desktop_shell::LiveSettingsSnapshot& snap) noexcept
{
    using Scope = environment::settings_broker_service::SettingsScope;
    auto& repo = sc.Settings();
    auto& store = repo.Store();
    using namespace environment::settings_broker_service;
    const auto host =
        snap.bridgeHost.empty() ? apps::desktop_shell::kDefaultBridgeHost : snap.bridgeHost.view();
    const auto ssid = snap.wifiSsid.view();
    const auto* old = repo.FindWifiProfile(ssid);
    const auto backup = old ? *old : WifiProfileRecord{};
    if (snap.loraRegion > 5U ||
        (!snap.wifiPassword.empty() && (ssid.empty() || snap.wifiPassword.size() < 8U)) ||
        (!old && !ssid.empty() && repo.WifiProfileCount() == repo.kMaxWifiProfiles))
    {
        return false;
    }
    std::array<char, 16U> numBuf{};
    const auto tzStr = foundation::BufferWriter{numBuf}.write_i64(snap.tzOffsetMinutes).view();
    const char region = static_cast<char>('0' + snap.loraRegion);
    const auto set = [&](std::string_view key, std::string_view val) noexcept
    { return store.Set(Scope::System, key, val).is_ok(); };
    if (!repo.SetTheme(snap.theme.view()).is_ok() ||
        !repo.SetLanguage(snap.language.view()).is_ok() ||
        !set("auth.unlock_pin", snap.unlockPin.view()) ||
        !set("auth.panic_pin", snap.panicPin.view()) || !set("bridge.host", host) ||
        !set("bridge.token", snap.bridgeToken.view()) ||
        !set("sys.oobe_done", snap.oobeCompleted ? "1" : "0") ||
        !set("radio.lora_region", {&region, 1U}) || !set("sys.tz_offset_min", tzStr))
    {
        return false;
    }
    if (liveCtx.configureRadio)
    {
        const auto& rf = liveCtx.radio;
        if (!set("radio.preset", foundation::BufferWriter{numBuf}
                                     .write_u64(static_cast<std::uint8_t>(rf.preset))
                                     .view()) ||
            !set("radio.power", foundation::BufferWriter{numBuf}.write_i64(rf.powerDbm).view()))
        {
            return false;
        }
    }
    if (!CommitWifiProfile(sc, liveCtx, snap, backup))
    {
        return false;
    }
    (void)liveCtx.bridgeStatus.endpoint.assign(host);
    const auto tzOff = api::system::TimeZoneOffset::from_hours_minutes(snap.tzOffsetMinutes / 60,
                                                                       snap.tzOffsetMinutes % 60);
    (void)sc.Clock().SetTimeZoneOffset(tzOff, &sc.RtcAdapter());
    return true;
}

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
