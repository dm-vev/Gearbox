// Gearbox6 OS - first-boot credential entry and masked form rows.
#pragma once

#include "DesktopShellWifiSetup.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"

namespace gbx::apps::desktop_shell::setup
{
inline void BuildFields(const OobeConfig& ob, OobeStep step, UiBuilder& b, NodeId paper) noexcept
{
    std::array<char, 32U> mask{};
    mask.fill('*');
    if (step == OobeStep::Pin)
    {
        views::AddFormRow(b, paper, "PIN", {mask.data(), ob.m_pin.size()}, "4-8 digits",
                          ob.m_cursor == 0U, 92);
        views::AddFormRow(b, paper, "Panic PIN", {mask.data(), ob.m_panicDraft.size()},
                          "Different PIN", ob.m_cursor == 1U, 92);
        return;
    }
    views::AddFormRow(b, paper, "Host", ob.m_bridgeHost.view(), "IPv4[:port]", ob.m_cursor == 0U,
                      60);
    views::AddFormRow(b, paper, "Token", {mask.data(), ob.m_bridgeToken.size()}, "Pairing token",
                      ob.m_cursor == 1U, 60);
    views::AddInfoRow(b, paper, "Skip pairing", "", ob.m_cursor == 2U, true);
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
