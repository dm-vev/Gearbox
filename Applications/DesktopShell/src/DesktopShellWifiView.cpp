/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellWifiView.cpp
 *
 * Real WLAN settings tab inside Profiles/Settings (subTab 4): live radio/bridge
 * status, real AP scanning, SSID/password editing, connect, and flash persist.
 */

#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>

#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

using namespace api::user_interface::tree;

constexpr std::string_view kPassMask{"********************************"};

struct WifiUiState
{
    std::array<LiveWifiScanEntry, 4U> aps{};
    std::size_t apCount{0U};
    std::size_t cursor{0U};
    std::string_view notice{};
};

WifiUiState g_wifiUi{};

template <class Field> bool EditWifiField(Field& field, const ShellInputEvent& ev) noexcept
{
    if (ev.key == ShellKey::Backspace && !field.empty())
    {
        const auto len = foundation::utf8::safe_prefix_length(field.view(), field.size() - 1U);
        field = Field{field.view().substr(0U, len)};
        return true;
    }
    return ev.key == ShellKey::Char && ev.ascii >= ' ' && ev.ascii <= '~' &&
           field.append_char(ev.ascii);
}

void RunWifiScan(DesktopShell& shell) noexcept
{
    auto* ctx = shell.LiveContext();
    g_wifiUi.apCount = 0U;
    if (ctx == nullptr || ctx->scanWifiNetworks == nullptr)
    {
        g_wifiUi.notice = shell.Tr("Wi-Fi radio unavailable", "Wi-Fi недоступен");
        return;
    }
    std::size_t found = 0U;
    const bool ok =
        ctx->scanWifiNetworks(ctx->hostCtx, g_wifiUi.aps.data(), g_wifiUi.aps.size(), found);
    g_wifiUi.apCount = ok ? std::min(found, g_wifiUi.aps.size()) : 0U;
    g_wifiUi.notice = g_wifiUi.apCount > 0U ? std::string_view{}
                                            : (ok ? shell.Tr("No networks found", "Сети не найдены")
                                                  : shell.Tr("Wi-Fi scan failed", "Ошибка поиска"));
}

void ActivateWifiRow(DesktopShell& shell) noexcept
{
    auto& ob = shell.MutableSecurity().m_oobe;
    const std::size_t cur = g_wifiUi.cursor;
    if (cur == 0U)
    {
        RunWifiScan(shell);
        return;
    }
    if (cur <= g_wifiUi.apCount)
    {
        const auto ssid = g_wifiUi.aps[cur - 1U].ssid.view();
        if (!ssid.empty() && ssid.size() <= ob.m_wifiSsid.capacity())
        {
            (void)ob.m_wifiSsid.assign(ssid);
            ob.m_wifiPassword.clear();
            g_wifiUi.cursor = g_wifiUi.apCount + 2U; // Focus password field.
            g_wifiUi.notice = shell.Tr("Enter password & Connect", "Введите пароль");
        }
        return;
    }
    if (cur == g_wifiUi.apCount + 3U)
    {
        if (ob.m_wifiSsid.empty())
        {
            g_wifiUi.notice = shell.Tr("SSID is empty", "Введите имя сети");
            return;
        }
        auto* ctx = shell.LiveContext();
        const bool ok =
            (ctx != nullptr && ctx->connectWifi != nullptr) &&
            ctx->connectWifi(ctx->hostCtx, ob.m_wifiSsid.view(), ob.m_wifiPassword.view());
        shell.NotifySettingsChanged();
        g_wifiUi.notice = ok ? shell.Tr("Connecting...", "Подключение...")
                             : shell.Tr("Connect failed", "Ошибка подключения");
        return;
    }
    if (cur == g_wifiUi.apCount + 6U)
    {
        if (ob.m_bridgeHost.empty())
        {
            (void)ob.m_bridgeHost.assign(kDefaultBridgeHost);
        }
        auto* ctx = shell.LiveContext();
        const bool ok =
            (ctx != nullptr && ctx->configureBridge != nullptr) &&
            ctx->configureBridge(ctx->hostCtx, ob.m_bridgeHost.view(), ob.m_bridgeToken.view());
        if (ctx != nullptr)
        {
            (void)ctx->bridgeStatus.endpoint.assign(ob.m_bridgeHost.view());
        }
        shell.NotifySettingsChanged();
        g_wifiUi.notice = ok ? shell.Tr("Bridge syncing...", "Синхр. Bridge...")
                             : shell.Tr("Bridge config err", "Ошибка Bridge");
    }
}

void AddWifiSettingRow(UiBuilder& b, NodeId parent, std::string_view key, std::string_view val,
                       bool selected) noexcept
{
    if (const NodeId r = b.AddNode(parent, UiNodeKind::SettingRow, 24, UiSizeMode::Fixed);
        r != kInvalidNode)
    {
        b.Tree().Node(r).flags |= selected ? static_cast<std::uint8_t>(kFlagSelected) : 0U;
        b.SetTexts(r, key, val);
    }
}

constexpr std::size_t kWifiVisibleRows = 6U;

struct WifiRowView
{
    std::string_view key;
    std::string_view val;
};

} // namespace

void HandleWifiSettingsInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t) noexcept
{
    auto& ob = shell.MutableSecurity().m_oobe;
    const std::size_t rowCount = 7U + g_wifiUi.apCount; // Scan + APs + SSID/Pass/Conn + Bridge/Tok/Sync.
    if (g_wifiUi.cursor >= rowCount)
    {
        g_wifiUi.cursor = 0U;
    }
    if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        const std::size_t step = (ev.key == ShellKey::Up) ? (rowCount - 1U) : 1U;
        g_wifiUi.cursor = (g_wifiUi.cursor + step) % rowCount;
        return;
    }
    if (g_wifiUi.cursor == g_wifiUi.apCount + 1U && EditWifiField(ob.m_wifiSsid, ev))
        return;
    if (g_wifiUi.cursor == g_wifiUi.apCount + 2U && EditWifiField(ob.m_wifiPassword, ev))
        return;
    if (g_wifiUi.cursor == g_wifiUi.apCount + 4U && EditWifiField(ob.m_bridgeHost, ev))
        return;
    if (g_wifiUi.cursor == g_wifiUi.apCount + 5U && EditWifiField(ob.m_bridgeToken, ev))
        return;
    if (ev.key == ShellKey::Enter)
    {
        ActivateWifiRow(shell);
    }
}

bool HandleWifiSettingsTouch(DesktopShell& shell, std::int32_t y, std::uint64_t) noexcept
{
    const std::size_t rowCount = 7U + g_wifiUi.apCount;
    if (g_wifiUi.cursor >= rowCount)
    {
        g_wifiUi.cursor = 0U;
    }
    if (y < 70)
    {
        return true;
    }
    const std::size_t top =
        (g_wifiUi.cursor >= kWifiVisibleRows) ? (g_wifiUi.cursor - kWifiVisibleRows + 1U) : 0U;
    const std::size_t row = top + static_cast<std::size_t>((y - 70) / 24);
    if (row >= rowCount)
    {
        return true;
    }
    g_wifiUi.cursor = row;
    const bool isAction = (row == 0U) || (row <= g_wifiUi.apCount) ||
                          (row == g_wifiUi.apCount + 3U) || (row == g_wifiUi.apCount + 6U);
    if (isAction)
    {
        ActivateWifiRow(shell);
    }
    return true;
}

void BuildWifiSettingsNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* ctx = shell.LiveContext();
    const auto& ob = shell.Security().m_oobe;
    const bool wifiUp = (ctx != nullptr && ctx->bridgeStatus.wifiConnected);
    const bool brUp = (ctx != nullptr && ctx->bridgeStatus.bridgeConnected);

    std::array<char, 40U> stBuf{};
    foundation::BufferWriter sw{stBuf};
    sw.write(wifiUp ? "Connected" : "Offline");
    if (wifiUp && ctx->bridgeStatus.wifiRssiDbm != 0)
    {
        const std::int32_t rssi = ctx->bridgeStatus.wifiRssiDbm;
        sw.write(" · ").write(rssi < 0 ? "-" : "");
        sw.write_u64(static_cast<std::uint64_t>(rssi < 0 ? -rssi : rssi)).write(" dBm");
    }
    sw.write(brUp ? " · Bridge OK" : "");
    AddWifiSettingRow(b, body, "WLAN", sw.view(), false);

    const std::size_t rowCount = 7U + g_wifiUi.apCount;
    const std::size_t cur = (g_wifiUi.cursor < rowCount) ? g_wifiUi.cursor : 0U;
    const std::size_t top = (cur >= kWifiVisibleRows) ? (cur - kWifiVisibleRows + 1U) : 0U;
    std::array<std::array<char, 20U>, 4U> rssiBufs{};
    std::array<WifiRowView, 11U> rows{};
    std::size_t n = 0U;
    rows[n++] = {shell.Tr("Scan WLAN", "Поиск WLAN"),
                 g_wifiUi.notice.empty() ? shell.Tr("Enter", "Поиск") : g_wifiUi.notice};
    for (std::size_t i = 0U; i < g_wifiUi.apCount; ++i)
    {
        const std::int32_t rssi = g_wifiUi.aps[i].rssiDbm;
        foundation::BufferWriter rw{rssiBufs[i]};
        rw.write(rssi < 0 ? "-" : "")
            .write_u64(static_cast<std::uint64_t>(rssi < 0 ? -rssi : rssi))
            .write(" dBm");
        rows[n++] = {g_wifiUi.aps[i].ssid.view(), rw.view()};
    }
    const std::size_t maskLen = std::min(ob.m_wifiPassword.size(), kPassMask.size());
    const std::size_t tokMask = std::min(ob.m_bridgeToken.size(), kPassMask.size());
    rows[n++] = {"SSID",
                 ob.m_wifiSsid.empty() ? shell.Tr("<empty>", "<пусто>") : ob.m_wifiSsid.view()};
    rows[n++] = {shell.Tr("Pass", "Пароль"),
                 maskLen > 0U ? kPassMask.substr(0U, maskLen) : shell.Tr("<none>", "<нет>")};
    rows[n++] = {shell.Tr("Connect Wi-Fi", "Подключить Wi-Fi"), wifiUp ? "OK" : "Enter"};
    rows[n++] = {"Bridge",
                 ob.m_bridgeHost.empty() ? kDefaultBridgeHost : ob.m_bridgeHost.view()};
    rows[n++] = {"Token",
                 tokMask > 0U ? kPassMask.substr(0U, tokMask) : shell.Tr("<unset>", "<нет>")};
    rows[n++] = {shell.Tr("Sync Bridge", "Синхр. Bridge"), brUp ? "Online" : "Enter"};

    for (std::size_t vi = 0U; vi < kWifiVisibleRows && (top + vi) < n; ++vi)
    {
        const std::size_t idx = top + vi;
        AddWifiSettingRow(b, body, rows[idx].key, rows[idx].val, idx == cur);
    }
    if (n > kWifiVisibleRows)
    {
        const NodeId sb = b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, 70, 6, 144);
        if (sb != kInvalidNode)
        {
            auto& sn = b.Tree().Node(sb);
            sn.i0 = static_cast<std::int32_t>(kWifiVisibleRows);
            sn.i1 = static_cast<std::int32_t>(n);
            sn.i2 = static_cast<std::int32_t>(top);
        }
    }
}

} // namespace gbx::apps::desktop_shell::views
