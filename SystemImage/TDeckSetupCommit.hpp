// Gearbox6 OS - ordered settings, profile and wall-clock commits.
#pragma once

#include "TDeckSecuritySettings.hpp"
#include "TDeckStorageClock.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellLiveContext.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::system_image::detail
{
inline bool PersistZone(TDeckStorageClock& sc, std::int16_t minutes, bool completing) noexcept
{
    auto& clock = sc.Clock();
    if (!completing && clock.TimeZone().total_offset_minutes() == minutes)
    {
        return true;
    }
    const auto offset = api::system::TimeZoneOffset::from_seconds(minutes * 60);
    return clock.SetTimeZoneOffset(offset, nullptr).is_ok() &&
           clock.PersistState(sc.Storage(), &sc.RtcAdapter()).is_ok();
}

// The preceding synchronized checkpoint contains all setup values and a zero marker.
// A failed final write or flush must leave setup retryable, including after a reset.
inline bool PublishCompletion(TDeckStorageClock& sc) noexcept
{
    using Scope = environment::settings_broker_service::SettingsScope;
    auto& repo = sc.Settings();
    const auto publish = [&](std::string_view flag) noexcept
    {
        return repo.Store().Set(Scope::System, "sys.oobe_done", flag).is_ok() &&
               repo.SaveSettings(sc.Storage()).is_ok() && sc.SyncAllMounted().is_ok();
    };
    if (publish("1"))
    {
        return true;
    }
    (void)publish("0");
    return false;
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
    const auto marker = store.Get(Scope::System, "sys.oobe_done");
    const bool completing =
        snap.oobeCompleted && (snap.finishingSetup || !marker.has_value() || *marker != "1");
    if (snap.loraRegion > 5U || snap.loraRegion == 3U ||
        (snap.oobeCompleted && !snap.pins.configured) ||
        (snap.finishingSetup && !snap.pins.panicEnabled) ||
        (snap.pins.panicEnabled && snap.pins.unlock == snap.pins.panic) ||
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
        !repo.SetLanguage(snap.language.view()).is_ok() || !set("bridge.host", host) ||
        !set("bridge.token", snap.bridgeToken.view()) ||
        !set("sys.oobe_done", snap.oobeCompleted && !completing ? "1" : "0") ||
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
    security_settings::Update update{store};
    if (!update.Apply(snap) || !PersistZone(sc, snap.tzOffsetMinutes, completing) ||
        !CommitWifiProfile(sc, liveCtx, snap, backup) || (completing && !PublishCompletion(sc)))
    {
        return false;
    }
    update.Commit();
    (void)liveCtx.bridgeStatus.endpoint.assign(host);
    return true;
}

} // namespace gbx::system_image::detail
