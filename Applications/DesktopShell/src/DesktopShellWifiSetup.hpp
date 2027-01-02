/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellWifiSetup.hpp
 *
 * Fixed-capacity Wi-Fi wizard fields, scan picker and masked rendering.
 */
#pragma once

#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Foundation/Format.hpp"
#include <algorithm>

namespace gbx::apps::desktop_shell::setup
{
using namespace api::user_interface::tree;
template <std::size_t Cap>
bool AppendOrBackspace(foundation::StaticString<Cap>& field, const ShellInputEvent& ev,
                       bool digitsOnly) noexcept
{
    if (ev.key == ShellKey::Backspace && !field.empty())
    {
        const auto previous = field;
        (void)field.assign(previous.view().substr(0U, previous.size() - 1U));
        return true;
    }
    if (ev.key == ShellKey::Backspace)
    {
        return true;
    }
    if (ev.key != ShellKey::Char)
    {
        return false;
    }
    const bool ok =
        digitsOnly ? (ev.ascii >= '0' && ev.ascii <= '9') : (ev.ascii >= 32 && ev.ascii <= 126);
    if (ok && field.size() < Cap)
    {
        (void)field.append_char(ev.ascii);
    }
    return true;
}

inline void ResetDraft(OobeConfig& ob) noexcept
{
    ob.m_ssidDraft = ob.m_wifiSsid;
    ob.m_keyDraft = ob.m_wifiPassword;
    ob.m_wifiInvalid = false;
    ob.m_cursor = ob.m_wifiSsid.empty() ? 0U : 2U;
}

using Scans = std::span<const api::networking::WifiScanEntry>;
inline Scans Networks(const DesktopShell& shell) noexcept
{
    const auto* ctx = shell.LiveContext();
    return ctx ? ctx->wifiScan.first(std::min<std::size_t>(ctx->wifiScan.size(), 250U)) : Scans{};
}

inline void RequestScan(DesktopShell& shell) noexcept
{
    if (auto* ctx = shell.LiveContext())
    {
        ctx->wifiScanRequested = true;
        ctx->wifiScanFailed = false;
        ctx->wifiScan = {};
    }
}

inline void LeaveWifi(DesktopShell& shell) noexcept
{
    if (auto* ctx = shell.LiveContext())
    {
        ctx->wifiScanRequested = false;
        ctx->wifiScanCancel = true;
    }
}

inline bool HandleWifi(DesktopShell& shell, OobeConfig& ob, const ShellInputEvent& ev) noexcept
{
    using Mode = api::networking::WifiSecurityMode;
    const auto scans = Networks(shell);
    const std::size_t count = scans.size() + 4U;
    auto& cursor = ob.m_cursor;
    ob.m_wifiInvalid = false;
    if (cursor >= count)
    {
        cursor = 0U;
    }
    if (ev.key == ShellKey::Up || ev.key == ShellKey::Down || ev.key == ShellKey::Tab)
    {
        cursor = static_cast<std::uint8_t>((cursor + (ev.key == ShellKey::Up ? count - 1U : 1U)) %
                                           count);
        return false;
    }
    if (ev.key == ShellKey::Char && cursor == 0U)
    {
        cursor = 1U;
    }
    if (cursor == 1U && AppendOrBackspace(ob.m_ssidDraft, ev, false))
    {
        ob.m_keyDraft.clear();
        return false;
    }
    if (cursor == 2U && AppendOrBackspace(ob.m_keyDraft, ev, false))
    {
        return false;
    }
    if ((ev.key != ShellKey::Right && ev.key != ShellKey::Enter) || cursor >= count)
    {
        return false;
    }
    if (cursor == 0U)
    {
        ob.m_keyDraft.clear();
        ob.m_ssidDraft.clear();
    }
    else if (cursor == count - 1U)
    {
        RequestScan(shell);
        cursor = 0U;
        return false;
    }
    else if (cursor >= 3U)
    {
        const auto& ap = scans[cursor - 3U];
        ob.m_ssidDraft = ap.ssid;
        ob.m_keyDraft.clear();
        cursor = ap.ssid.empty() ? 1U : 2U;
        return false;
    }
    else if (cursor == 1U && !ob.m_ssidDraft.empty())
    {
        cursor = 2U;
        return false;
    }
    else
    {
        ob.m_wifiInvalid =
            ob.m_ssidDraft.empty() || (!ob.m_keyDraft.empty() && ob.m_keyDraft.size() < 8U);
        for (const auto& ap : scans)
        {
            if (ap.ssid.view() == ob.m_ssidDraft.view() &&
                ((ap.security_mode == Mode::Open) != ob.m_keyDraft.empty() ||
                 ap.security_mode == Mode::Wpa2Enterprise || ap.security_mode == Mode::Wpa3Sae))
            {
                ob.m_wifiInvalid = true;
            }
        }
    }
    return !ob.m_wifiInvalid;
}

inline std::string_view Caption(const DesktopShell& shell, OobeStep step) noexcept
{
    const auto* live = shell.LiveContext();
    if (live && !live->settingsSaved)
    {
        return shell.Tr("Save failed. Retry", "Сбой записи. Повтор");
    }
    const auto& ob = shell.Security().m_oobe;
    if (ob.m_invalid)
    {
        if (step == OobeStep::Pin)
        {
            return shell.Tr("Use distinct 4-8 digit PINs", "Разные PIN, 4–8 цифр");
        }
        if (step == OobeStep::Timezone)
        {
            return shell.Tr("Clock unavailable", "Часы недоступны");
        }
        return shell.Tr("Check host and token", "Проверьте параметры");
    }
    if (live && step == OobeStep::Wifi)
    {
        if (live->wifiScanning || live->wifiScanRequested)
        {
            return shell.Tr("Scanning...", "Поиск...");
        }
        if (live->wifiScanFailed)
        {
            return shell.Tr("Scan unavailable", "Поиск недоступен");
        }
        if (live->wifiScan.empty())
        {
            return shell.Tr("No networks found", "Нет сетей");
        }
        return "Wi-Fi";
    }
    if (live && step == OobeStep::LoraRegion && !live->meshStatus.empty())
    {
        return live->meshStatus.view();
    }
    return shell.Tr("First-Boot Wizard", "Первый запуск");
}

inline void BuildWifi(const DesktopShell& shell, const OobeConfig& ob, UiBuilder& b,
                      NodeId paper) noexcept
{
    const auto cursor = ob.m_cursor;
    views::AddInfoRow(b, paper, "Wi-Fi",
                      ob.m_wifiOnly ? shell.Tr("Disconnect", "Отключить")
                                    : shell.Tr("Skip (offline)", "Пропустить"),
                      cursor == 0U, true);
    views::AddFormRow(b, paper, "SSID", ob.m_ssidDraft.view(),
                      shell.Tr("Custom network", "Имя сети"), cursor == 1U, 52, true, 26);
    std::array<char, 64U> mask{};
    mask.fill('*');
    views::AddFormRow(b, paper, shell.Tr("Key", "Ключ"), {mask.data(), ob.m_keyDraft.size()},
                      shell.Tr("Empty for open", "Пусто для открытой"), cursor == 2U, 52, true, 26);
    const auto scans = Networks(shell);
    if (ob.m_wifiInvalid)
    {
        views::AddInfoRow(b, paper, shell.Tr("Check SSID / key", "Проверьте SSID / ключ"),
                          "Open / WPA2", false, true);
        return;
    }
    const std::size_t start = cursor > 4U ? cursor - 4U : 0U;
    for (std::size_t i = start; i <= scans.size() && i < start + 2U; ++i)
    {
        if (i == scans.size())
        {
            views::AddInfoRow(b, paper, shell.Tr("Rescan", "Повторить поиск"), "", cursor == i + 3U,
                              true);
            break;
        }
        const auto& ap = scans[i];
        std::array<char, 40U> text{};
        foundation::BufferWriter label{text};
        label.write(api::networking::wifi_security_mode_name(ap.security_mode));
        if (ap.rssi_dbm < 0)
        {
            label.write(" ").write_i64(ap.rssi_dbm).write(" dBm");
        }
        views::AddInfoRow(b, paper,
                          ap.ssid.empty() ? shell.Tr("Hidden", "Скрытая") : ap.ssid.view(),
                          label.view(), cursor == i + 3U, true);
    }
}
} // namespace gbx::apps::desktop_shell::setup
