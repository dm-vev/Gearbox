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
#include "TDeckSecuritySettings.hpp"
#include "TDeckSetupCommit.hpp"
#include "TDeckStorageClock.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Foundation/Format.hpp"
#if defined(__XTENSA__)
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#endif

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
    security_settings::Load(sc, snap);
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
        else if (const auto pw = store.Get(Scope::System, "wifi.password");
                 !wp && pw && (pw->empty() || pw->size() >= 8U) &&
                 pw->size() <= snap.wifiPassword.capacity() && snap.wifiSsid.assign(*ssid))
        {
            // Keep the legacy pair together until the next save creates its Wi-Fi profile.
            (void)snap.wifiPassword.assign(*pw);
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
    const auto tz = api::system::TimeZoneOffset::from_seconds(tzMin * 60);
    if (!sc.Clock().SetTimeZoneOffset(tz, nullptr).is_ok())
    {
        tzMin = static_cast<std::int16_t>(sc.Clock().TimeZone().total_offset_minutes());
    }
    snap.tzOffsetMinutes = tzMin;
    const auto oobe = store.Get(Scope::System, "sys.oobe_done");
    snap.oobeCompleted = oobe.has_value() && *oobe == "1" && snap.pins.configured &&
                         snap.loraRegion != 3U && snap.loraRegion <= 5U;
#if defined(__XTENSA__)
    bootloader::esp32s3::HardwareBringup::Instance().LogLine(
        snap.oobeCompleted ? "[OS] Settings loaded oobe=1" : "[OS] Settings loaded oobe=0");
#endif
    shell.ApplyPersistedSettings(snap);
    (void)liveCtx.bridgeStatus.endpoint.assign(resolved);
    if (!snap.oobeCompleted)
    {
        shell.StartOobe(nowMs);
    }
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
    (void)sc.Vfs().Unlink("/flash/sys/keymaster.ckpt", caller);
    (void)sc.Vfs().Unlink("/flash/vault.gbxv", caller);
}

/// @brief Pushes live wall-clock date/time and GNSS fix from OS services into `DesktopShell`.
inline void PushLiveClockGnss(std::uint64_t nowMs, TDeckStorageClock& sc,
                              TDeckLiveServices& services,
                              apps::desktop_shell::DesktopShell& shell) noexcept
{
    const auto utc = sc.NowUtc();
    const auto local = api::system::CivilDateTime::from_utc(utc, sc.Clock().TimeZone());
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
    if (const auto fix = services.Navigation().LatestFix();
        fix.has_value() && fix.value().valid &&
        services.Navigation().EvaluateFreshness(nowMs) ==
            environment::navigation_service::FixFreshness::Fresh)
    {
        gnss.latMicroDeg = fix.value().position.latE7 / 10;
        gnss.lonMicroDeg = fix.value().position.lonE7 / 10;
        gnss.altMm = fix.value().position.altMm;
        gnss.satellites = fix.value().satellitesUsed;
        gnss.hasFix = true;
    }
    shell.SetLiveGnss(gnss);
}

#if defined(__XTENSA__)
/// @brief Logs Frame0 render and SPI2 blit durations in microseconds.
template <typename HwT>
inline void LogFrame0Timing(HwT& hw, std::uint64_t t0, std::uint64_t t1, std::uint64_t t2) noexcept
{
    bootloader::TextBuffer<64> ft{"[OS] Frame0 render="};
    ft.AppendUint(static_cast<bootloader::u32>(t1 - t0));
    ft.Append("us blit=");
    ft.AppendUint(static_cast<bootloader::u32>(t2 - t1));
    ft.Append("us");
    hw.LogLine(ft.View());
}

#endif

} // namespace gbx::system_image::detail
