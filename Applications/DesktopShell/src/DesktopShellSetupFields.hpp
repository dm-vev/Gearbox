// Gearbox6 OS - first-boot credential entry and masked form rows.
#pragma once

#include "DesktopShellWifiSetup.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"

namespace gbx::apps::desktop_shell::setup
{
inline constexpr std::array<LoraRegionId, 5U> kRegionIds{LoraRegionId::Eu868, LoraRegionId::Us915,
                                                         LoraRegionId::As923, LoraRegionId::Anz915,
                                                         LoraRegionId::Ru868};
inline constexpr std::array<std::int16_t, 6U> kTzOffsets{180, 0, 60, -300, 540, 0};

inline bool ApplyRegion(DesktopShell& shell, LoraRegionId id) noexcept
{
    if (auto* ctx = shell.LiveContext())
    {
        auto cfg = ctx->radio;
        cfg.region = static_cast<std::uint8_t>(id);
        if (!ctx->configureRadio || !ctx->configureRadio(ctx->hostCtx, cfg))
        {
            (void)ctx->meshStatus.assign("Radio busy or unavailable");
            return false;
        }
        ctx->meshStatus.clear();
    }
    shell.MutableSetup().m_loraRegion = id;
    return true;
}

inline bool ApplyTimezone(DesktopShell& shell, std::size_t index) noexcept
{
    auto& ob = shell.MutableSetup();
    auto* live = shell.LiveContext();
    if (index >= kTzOffsets.size())
        return false;
    const auto minutes = kTzOffsets[index];
    if (live && (!live->applyTimeZone || !live->applyTimeZone(live->hostCtx, minutes)))
    {
        ob.m_invalid = true;
        return false;
    }
    ob.m_timezone = static_cast<TimezoneId>(index);
    auto clock = shell.LiveClock();
    clock.tzOffsetMinutes = minutes;
    shell.SetLiveWallClock(clock);
    return true;
}

inline std::span<const std::string_view> TimezoneChoices(bool russian) noexcept
{
    static constexpr std::array<std::string_view, 6U> en{
        "UTC+3 Moscow",   "UTC+0 London", "UTC+1 Berlin",
        "UTC-5 New York", "UTC+9 Tokyo",  "UTC+0 Universal",
    };
    static constexpr std::array<std::string_view, 6U> ru{
        "UTC+3 Москва",   "UTC+0 Лондон", "UTC+1 Берлин",
        "UTC-5 Нью-Йорк", "UTC+9 Токио",  "UTC+0 Всемирное время",
    };
    return russian ? ru : en;
}

inline std::string_view StepTitle(const DesktopShell& sh, OobeStep step) noexcept
{
    switch (step)
    {
    case OobeStep::Language:
        return sh.Tr("Language", "Язык");
    case OobeStep::Wifi:
        return "Wi-Fi";
    case OobeStep::LoraRegion:
        return sh.Tr("Region", "Регион");
    case OobeStep::Timezone:
        return sh.Tr("Time zone", "Часовой пояс");
    case OobeStep::Pin:
        return "PIN";
    default:
        return sh.Tr("Bridge", "Мост");
    }
}

inline void BuildFields(const DesktopShell& sh, const OobeConfig& ob, OobeStep step, UiBuilder& b,
                        NodeId paper) noexcept
{
    std::array<char, 79U> mask{};
    mask.fill('*');
    if (step == OobeStep::Pin)
    {
        views::AddFormRow(b, paper, "PIN", {mask.data(), ob.m_pin.size()},
                          sh.Tr("4-8 digits", "4–8 цифр"), ob.m_cursor == 0U, 92);
        views::AddFormRow(b, paper, sh.Tr("Panic PIN", "PIN тревоги"),
                          {mask.data(), ob.m_panicDraft.size()},
                          sh.Tr("Different PIN", "Другой PIN"), ob.m_cursor == 1U, 92);
        return;
    }
    views::AddFormRow(b, paper, sh.Tr("Host", "Хост"), ob.m_bridgeHost.view(), "IPv4[:port]",
                      ob.m_cursor == 0U, 60);
    views::AddFormRow(b, paper, sh.Tr("Token", "Токен"), {mask.data(), ob.m_bridgeToken.size()},
                      sh.Tr("Pairing token", "Код связи"), ob.m_cursor == 1U, 60);
    views::AddInfoRow(b, paper, sh.Tr("Skip pairing", "Пропустить"), "", ob.m_cursor == 2U, true);
}

inline bool EditFields(OobeConfig& ob, OobeStep step, const ShellInputEvent& ev) noexcept
{
    if (step == OobeStep::Pin)
    {
        return AppendOrBackspace(ob.m_cursor == 0U ? ob.m_pin : ob.m_panicDraft, ev, true);
    }
    if (step != OobeStep::Bridge)
    {
        return false;
    }
    if (ob.m_cursor == 0U)
    {
        if (ev.key == ShellKey::Char && ob.m_bridgeHost.view() == kDefaultBridgeHost)
        {
            ob.m_bridgeHost.clear();
        }
        return AppendOrBackspace(ob.m_bridgeHost, ev, false);
    }
    return ob.m_cursor == 1U && AppendOrBackspace(ob.m_bridgeToken, ev, false);
}

inline bool AcceptBridge(DesktopShell& shell, OobeConfig& ob) noexcept
{
    if (ob.m_cursor == 2U)
    {
        (void)ob.m_bridgeHost.assign(kDefaultBridgeHost);
        ob.m_bridgeToken.clear();
    }
    else if (ob.m_bridgeHost.empty() || ob.m_bridgeToken.empty())
    {
        return false;
    }
    auto* live = shell.LiveContext();
    return !live ||
           (live->configureBridge &&
            live->configureBridge(live->hostCtx, ob.m_bridgeHost.view(), ob.m_bridgeToken.view()));
}

inline bool SaveSetup(DesktopShell& shell, const LiveSettingsSnapshot& snap) noexcept
{
    auto* live = shell.LiveContext();
    if (!live)
    {
        return true;
    }
    live->settingsSaved = false;
    if (live->persistSettings)
    {
        live->persistSettings(live->hostCtx, snap);
    }
    return live->settingsSaved;
}
inline bool AcceptWifi(DesktopShell& shell, OobeConfig& ob, const ShellInputEvent& ev) noexcept
{
    if (!setup::HandleWifi(shell, ob, ev))
    {
        return false;
    }
    if (ob.m_wifiOnly)
    {
        auto snap = shell.BuildSettingsSnapshot();
        snap.wifiSsid = ob.m_ssidDraft;
        snap.wifiPassword = ob.m_keyDraft;
        if (!setup::SaveSetup(shell, snap))
        {
            return false;
        }
    }
    ob.m_wifiSsid = ob.m_ssidDraft;
    ob.m_wifiPassword = ob.m_keyDraft;
    setup::LeaveWifi(shell);
    return true;
}

inline bool CompleteSetup(DesktopShell& shell, ShellSecurityBundle& security) noexcept
{
    auto& ob = security.m_oobe;
    if (!setup::AcceptBridge(shell, ob))
    {
        ob.m_invalid = true;
        return false;
    }
    auto snap = shell.BuildSettingsSnapshot();
    auto* live = shell.LiveContext();
    if (live && !snap.pins.Enroll(ob.m_pin.view(), ob.m_panicDraft.view()))
    {
        live->settingsSaved = false;
        return false;
    }
    snap.oobeCompleted = true;
    snap.finishingSetup = true;
    if (!setup::SaveSetup(shell, snap))
    {
        return false;
    }
    if (live)
    {
        shell.RestoreSecurity(snap);
    }
    else
    {
        security.m_lock.m_unlockPin = ob.m_pin;
        security.m_lock.m_panicPin = ob.m_panicDraft;
    }
    api::security::secure_zero_memory(&ob.m_pin, sizeof(ob.m_pin));
    api::security::secure_zero_memory(&ob.m_panicDraft, sizeof(ob.m_panicDraft));
    ob.m_completed = true;
    return true;
}
} // namespace gbx::apps::desktop_shell::setup
