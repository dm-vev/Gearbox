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

/// @brief Loads persisted theme, language, PINs, Wi-Fi, LoRa, TZ, OOBE, and bridge host into
/// `shell`.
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
        (void)snap.wifiSsid.assign(ssid.value());
        if (const auto* wp = repo.FindWifiProfile(ssid.value()); wp != nullptr)
        {
            (void)snap.wifiPassword.assign(wp->secret.view());
        }
        else if (const auto pw = store.Get(Scope::System, "wifi.password"); pw.has_value())
        {
            (void)snap.wifiPassword.assign(pw.value());
        }
    }
    if (const auto lr = store.Get(Scope::System, "radio.lora_region");
        lr.has_value() && lr.value().size() == 1U && lr.value()[0U] >= '0' && lr.value()[0U] <= '3')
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

/// @brief Flushes a `LiveSettingsSnapshot` immediately to `/flash/config/settings.gbx`.
inline void
SavePersistedSettingsSnapshot(TDeckStorageClock& sc,
                              apps::desktop_shell::DesktopShellLiveContext* liveCtx,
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
    std::array<char, 16U> numBuf{};
    const auto lrStr = foundation::BufferWriter{numBuf}
                           .write_u64(static_cast<std::uint64_t>(snap.loraRegion % 4U))
                           .view();
    (void)store.Set(Scope::System, "radio.lora_region", lrStr);
    const auto tzStr = foundation::BufferWriter{numBuf}
                           .write_i64(static_cast<std::int64_t>(snap.tzOffsetMinutes))
                           .view();
    (void)store.Set(Scope::System, "sys.tz_offset_min", tzStr);
    (void)store.Set(Scope::System, "wifi.ssid", snap.wifiSsid.view());
    (void)store.Set(Scope::System, "wifi.password", snap.wifiPassword.view());
    if (liveCtx != nullptr)
    {
        (void)liveCtx->bridgeStatus.endpoint.assign(host);
    }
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
    const auto saveSt = repo.SaveFlashState(sc.Storage());
#if defined(__XTENSA__)
    auto& hw = bootloader::esp32s3::HardwareBringup::Instance();
    if (saveSt.is_ok())
    {
        const bool exists = sc.Storage().FlashFileExists("config/settings.gbx");
        hw.LogLine(exists ? (snap.oobeCompleted ? "[OS] Settings saved oobe=1"
                                                : "[OS] Settings saved oobe=0")
                          : "[OS] Settings save MISSING");
    }
    else
    {
        bootloader::TextBuffer<64> msg{"[OS] Settings save FAIL rc="};
        msg.AppendUint(static_cast<bootloader::u32>(saveSt.code()));
        hw.LogLine(msg.View());
    }
#else
    (void)saveSt;
#endif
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
    (void)sc.Vfs().Unlink("/flash/sys/keymaster.ckpt", caller);
    (void)sc.Vfs().Unlink("/flash/vault.gbxv", caller);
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

/// @brief Applies power target CPU frequency, display sleep, backlight, GPS, and LoRa mode.
template <typename ShellT, typename TargetT, typename ReadingT, typename PowerT, typename DisplayT,
          typename PeriphT, typename CpuT, typename LoraT, typename SleepFn>
inline std::uint8_t ApplyHardwarePowerTarget(ShellT& shell, const TargetT& t, const ReadingT& br,
                                             PowerT& power, DisplayT& display, PeriphT& periph,
                                             CpuT cpu, LoraT lora, SleepFn&& applySleep,
                                             std::uint8_t lastBl) noexcept
{
    if (power.CurrentFrequency() != cpu)
    {
        (void)power.SetCpuFrequency(cpu);
    }
    applySleep();
    if (!t.displaySleep && display.BacklightPercent() != t.targetBacklightPercent)
    {
        lastBl = t.targetBacklightPercent;
        display.SetBacklightPercent(t.targetBacklightPercent);
    }
    if (const bool gpsBackup = !shell.NeedsGpsFix(); periph.IsGpsInBackup() != gpsBackup)
    {
        periph.SetGpsBackupMode(gpsBackup);
    }
    if (periph.LoraPowerMode() != lora)
    {
        periph.ConfigureLoraPowerMode(lora);
    }
    if (shell.CurrentApp() == apps::desktop_shell::ActiveAppId::Profiles)
    {
        const auto rem = static_cast<std::uint16_t>(t.estimatedRemainingMinutes / 6U);
        shell.SetPowerTelemetry({br.voltageMv, t.targetCpuFreqMhz, t.estimatedCurrentMa, rem,
                                 static_cast<std::uint8_t>(t.tier), t.targetBacklightPercent,
                                 static_cast<std::uint8_t>(t.loraMode), periph.IsGpsInBackup()});
    }
    return lastBl;
}
#endif

} // namespace gbx::system_image::detail
