/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellSettingsView.cpp
 *
 * Scrollable 10-item Control Panel Settings tab (Profile, Theme, Effects,
 * Language, Wi-Fi & Bridge, LoRa Region, Timezone, USB Mode, Lock, Setup
 * Wizard), localized tab titles, and exact 5-tab + scrolled touch dispatch.
 */

#include "DesktopShellSetupFields.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>

namespace gbx::apps::desktop_shell::views
{
namespace
{

using namespace api::user_interface::tree;
using profiles::ProfileId;

constexpr std::size_t kSettingsCount = 10U;
constexpr std::size_t kVisibleSettings = 6U;
constexpr std::int16_t kRowHeight = 26;

constexpr std::array<ProfileId, 5U> kProfileOrder{
    ProfileId::Normal, ProfileId::Silent, ProfileId::Eco, ProfileId::Outdoor, ProfileId::Airplane};
constexpr std::array<std::string_view, 5U> kProfileEn{"General", "Silent", "Meeting", "Outdoor",
                                                      "Offline"};
constexpr std::array<std::string_view, 5U> kProfileRu{"Обычный", "Без звука", "Совещание",
                                                      "На улице", "Автономный"};
constexpr std::array<std::string_view, 3U> kThemeNames{"Zodium Graphite", "Topaz Brown",
                                                       "Silver White"};
constexpr std::array<std::string_view, setup::kRegionIds.size()> kLoraLabels{
    "EU868", "US915", "AS923", "ANZ915", "RU868"};
std::size_t RegionIndex(LoraRegionId region) noexcept
{
    const auto& ids = setup::kRegionIds;
    return static_cast<std::size_t>(std::find(ids.begin(), ids.end(), region) - ids.begin());
}

constexpr std::array<std::string_view, 6U> kTzLabels{"UTC+3", "UTC+0", "UTC+1",
                                                     "UTC-5", "UTC+9", "UTC"};
constexpr std::array<std::string_view, 3U> kUsbEn{"Charge", "SD Storage", "CDC Serial"};
constexpr std::array<std::string_view, 3U> kUsbRu{"Зарядка", "Диск SD", "CDC Serial"};

std::uint8_t g_usbMode = 0U;

[[nodiscard]] std::size_t ProfileIdx(ProfileId id) noexcept
{
    for (std::size_t i = 0U; i < kProfileOrder.size(); ++i)
    {
        if (kProfileOrder[i] == id)
        {
            return i;
        }
    }
    return 0U;
}

[[nodiscard]] std::string_view NetworkSummary(const DesktopShell& shell) noexcept
{
    const auto* ctx = shell.LiveContext();
    if (ctx != nullptr && ctx->bridgeStatus.bridgeConnected)
    {
        return shell.Tr("Bridge OK", "Bridge OK");
    }
    if (ctx != nullptr && ctx->bridgeStatus.wifiConnected)
    {
        return shell.Tr("Wi-Fi OK", "Wi-Fi OK");
    }
    return shell.Tr("Configure >", "Настроить >");
}

void AddSettingRow(UiBuilder& b, NodeId parent, std::string_view key, std::string_view val,
                   bool selected) noexcept
{
    const NodeId r = b.AddNode(parent, UiNodeKind::SettingRow, kRowHeight, UiSizeMode::Fixed);
    if (r != kInvalidNode)
    {
        b.Tree().Node(r).flags |= selected ? static_cast<std::uint8_t>(kFlagSelected) : 0U;
        b.SetTexts(r, key, val);
    }
}

void ActivateSettingsRow(DesktopShell& shell, std::size_t row, std::uint64_t nowMs) noexcept
{
    const auto& ob = shell.Security().m_oobe;
    switch (row)
    {
    case 0U:
    {
        const std::size_t next = (ProfileIdx(shell.Profiles().ActiveProfile()) + 1U) % 5U;
        shell.MutableProfiles().SetProfile(kProfileOrder[next]);
        shell.NotifySettingsChanged();
        return;
    }
    case 1U:
        shell.CycleE72Theme();
        shell.NotifySettingsChanged();
        return;
    case 2U:
        shell.SetThemeEffectsEnabled(!shell.ThemeEffectsEnabled());
        shell.NotifySettingsChanged();
        return;
    case 3U:
        shell.ToggleLocale();
        shell.NotifySettingsChanged();
        return;
    case 4U:
        shell.SetActiveSubTab(4U);
        shell.SetActiveCursor(0U);
        return;
    case 5U:
    {
        const auto& ids = setup::kRegionIds;
        const auto current = RegionIndex(ob.m_loraRegion);
        const auto next = current < ids.size() ? (current + 1U) % ids.size() : 0U;
        if (setup::ApplyRegion(shell, ids[next]))
            shell.NotifySettingsChanged();
        return;
    }
    case 6U:
        if (setup::ApplyTimezone(shell, (static_cast<std::size_t>(ob.m_timezone) + 1U) %
                                            setup::kTzOffsets.size()))
            shell.NotifySettingsChanged();
        return;
    case 7U:
        g_usbMode = static_cast<std::uint8_t>((g_usbMode + 1U) % 3U);
        if (auto* ctx = shell.LiveContext(); ctx != nullptr && ctx->setUsbMode != nullptr)
        {
            (void)ctx->setUsbMode(ctx->hostCtx, g_usbMode);
        }
        return;
    case 8U:
        shell.LockScreen(nowMs);
        return;
    case 9U:
        shell.StartOobe(nowMs);
        return;
    default:
        return;
    }
}

} // namespace

std::string_view SettingsTabTitle(const DesktopShell& shell) noexcept
{
    switch (shell.ActiveSubTab() % 5U)
    {
    case 1U:
        return shell.Tr("Settings", "Настройки");
    case 2U:
        return shell.Tr("System", "Система");
    case 3U:
        return shell.Tr("Boot", "Загрузка");
    case 4U:
        return shell.Tr("Wi-Fi & Bridge", "Wi-Fi и Bridge");
    default:
        return shell.Tr("Profiles", "Профили");
    }
}

void BuildSettingsTabNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto& ob = shell.Security().m_oobe;
    const bool ru = shell.IsRussian();
    const std::size_t pIdx = ProfileIdx(shell.Profiles().ActiveProfile());
    const std::size_t lIdx = RegionIndex(ob.m_loraRegion);
    const std::size_t tIdx = static_cast<std::size_t>(ob.m_timezone) % kTzLabels.size();
    const std::size_t uIdx = static_cast<std::size_t>(g_usbMode) % 3U;

    const std::array<std::pair<std::string_view, std::string_view>, kSettingsCount> rows{{
        {shell.Tr("Profile", "Профиль"), ru ? kProfileRu[pIdx] : kProfileEn[pIdx]},
        {shell.Tr("Theme", "Тема"), kThemeNames[static_cast<std::size_t>(shell.E72Theme()) % 3U]},
        {shell.Tr("Effects", "Эффекты"),
         shell.ThemeEffectsEnabled() ? shell.Tr("On", "Вкл") : shell.Tr("Off", "Выкл")},
        {shell.Tr("Language", "Язык"), ru ? "Русский" : "English"},
        {shell.Tr("Wi-Fi & Bridge", "Wi-Fi и Bridge"), NetworkSummary(shell)},
        {shell.Tr("LoRa Region", "Регион LoRa"),
         lIdx < kLoraLabels.size() ? kLoraLabels[lIdx] : shell.Tr("Unset", "Не задан")},
        {shell.Tr("Timezone", "Часовой пояс"), kTzLabels[tIdx]},
        {shell.Tr("USB Mode", "Режим USB"), ru ? kUsbRu[uIdx] : kUsbEn[uIdx]},
        {shell.Tr("Lock Device", "Блокировка"), shell.Tr("Enter", "Открыть")},
        {shell.Tr("Setup Wizard", "Мастер настройки"), shell.Tr("Run >", "Запуск >")},
    }};

    const std::size_t cur = std::min(shell.ActiveCursor(), kSettingsCount - 1U);
    const std::size_t top = (cur >= kVisibleSettings) ? (cur - kVisibleSettings + 1U) : 0U;
    for (std::size_t i = 0U; i < kVisibleSettings && (top + i) < kSettingsCount; ++i)
    {
        const std::size_t idx = top + i;
        AddSettingRow(b, body, rows[idx].first, rows[idx].second, idx == cur);
    }
    const NodeId sb = b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, 48, 6, 154);
    if (sb != kInvalidNode)
    {
        auto& sn = b.Tree().Node(sb);
        sn.i0 = static_cast<std::int32_t>(kVisibleSettings);
        sn.i1 = static_cast<std::int32_t>(kSettingsCount);
        sn.i2 = static_cast<std::int32_t>(top);
    }
}

void HandleSettingsTabInput(DesktopShell& shell, const ShellInputEvent& ev,
                            std::uint64_t nowMs) noexcept
{
    if (ev.key == ShellKey::Enter)
    {
        ActivateSettingsRow(shell, shell.ActiveCursor() % kSettingsCount, nowMs);
        return;
    }
    StepCursor(shell, ev.key, kSettingsCount);
}

bool HandleProfilesAppTouch(DesktopShell& shell, std::int32_t x, std::int32_t y,
                            std::uint64_t nowMs) noexcept
{
    if (y >= 22 && y <= 45)
    {
        const std::uint8_t tab =
            static_cast<std::uint8_t>(std::clamp<std::int32_t>((x * 5) / 320, 0, 4));
        shell.SetActiveSubTab(tab);
        shell.SetActiveCursor(0U);
        return true;
    }
    if (y <= 45 || y > 215)
    {
        return true;
    }
    const std::uint8_t tab = static_cast<std::uint8_t>(shell.ActiveSubTab() % 5U);
    if (tab == 0U)
    {
        const std::size_t row =
            static_cast<std::size_t>(std::clamp<std::int32_t>((y - 46) / 33, 0, 4));
        shell.SetActiveCursor(row);
        shell.HandleInput({ShellKey::Enter, '\0', true}, nowMs);
        return true;
    }
    if (tab == 1U)
    {
        const std::size_t cur = std::min(shell.ActiveCursor(), kSettingsCount - 1U);
        const std::size_t top = (cur >= kVisibleSettings) ? (cur - kVisibleSettings + 1U) : 0U;
        const std::size_t row = top + static_cast<std::size_t>((y - 46) / kRowHeight);
        if (row < kSettingsCount)
        {
            shell.SetActiveCursor(row);
            ActivateSettingsRow(shell, row, nowMs);
        }
        return true;
    }
    if (tab == 3U && y >= 140)
    {
        const std::size_t row = (y >= 174) ? 1U : 0U;
        shell.SetActiveCursor(row);
        shell.HandleInput({ShellKey::Enter, '\0', true}, nowMs);
        return true;
    }
    if (tab == 4U)
    {
        return HandleWifiSettingsTouch(shell, y, nowMs);
    }
    return true;
}

} // namespace gbx::apps::desktop_shell::views
