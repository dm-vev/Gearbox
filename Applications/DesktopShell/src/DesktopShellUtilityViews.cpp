/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellUtilityViews.cpp
 * Utility desktop shell views for Calculator, Clock, Settings, and Diagnostics.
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
using profiles::ProfileId;

struct ProfileRowSpec
{
    ProfileId id;
    std::string_view en, ru, shortName;
};

constexpr std::array<ProfileRowSpec, 5U> kProfileRows{{
    {ProfileId::Normal, "General", "Обычный", "General"},
    {ProfileId::Silent, "Silent (until 18:00)", "Без звука (до 18:00)", "Silent"},
    {ProfileId::Eco, "Meeting", "Совещание", "Meeting"},
    {ProfileId::Outdoor, "Outdoor", "На улице", "Outdoor"},
    {ProfileId::Airplane, "Offline", "Автономный", "Offline"},
}};

constexpr std::array<std::string_view, 3U> kE72ThemeNames{"Zodium Graphite", "Topaz Brown",
                                                          "Silver White"};

[[nodiscard]] std::size_t RowIndexForProfile(ProfileId id) noexcept
{
    for (std::size_t i = 0U; i < kProfileRows.size(); ++i)
    {
        if (kProfileRows[i].id == id)
        {
            return i;
        }
    }
    return 0U;
}

void AddIconListRow(UiBuilder& b, NodeId parent, std::int16_t h, E72IconId icon,
                    std::string_view label, bool selected, bool checked = false) noexcept
{
    if (const NodeId row = b.AddNode(parent, UiNodeKind::ListRow, h, UiSizeMode::Fixed);
        row != kInvalidNode)
    {
        auto& rn = b.Tree().Node(row);
        rn.icon = icon;
        rn.iconSize = E72IconSize::S24;
        rn.font = E72FontFace::Row17;
        rn.i0 = 1;
        rn.i1 = 1;
        rn.flags |= (selected ? static_cast<std::uint8_t>(kFlagSelected) : 0U) |
                    (checked ? static_cast<std::uint8_t>(kFlagExpanded) : 0U);
        b.SetTexts(row, label);
    }
}

void BuildProfilesListTab(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    auto& sc = SharedScratch();
    const ProfileId active = shell.Profiles().ActiveProfile();
    const bool timed = shell.Profiles().IsTimedOverrideActive();
    const std::uint64_t remSec = shell.Profiles().RemainingOverrideMs(shell.LastNowMs()) / 1000ULL;
    const std::size_t cur = std::min(shell.ActiveCursor(), kProfileRows.size() - 1U);
    for (std::size_t i = 0U; i < kProfileRows.size(); ++i)
    {
        const auto& spec = kProfileRows[i];
        std::string_view label = shell.IsRussian() ? spec.ru : spec.en;
        if (spec.id == ProfileId::Silent && timed)
        {
            std::array<char, 32U> tb{};
            foundation::BufferWriter tw{tb};
            tw.write("Silent (").write_u64(remSec / 60ULL);
            tw.write((remSec % 60ULL) < 10ULL ? ":0" : ":").write_u64(remSec % 60ULL).write(")");
            (void)sc.labels[i].assign(tw.view());
            label = sc.labels[i].view();
        }
        AddIconListRow(b, body, 34, E72IconId::Profiles, label, i == cur, spec.id == active);
    }
}

void BuildControlPanelTab(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const std::array<std::pair<std::string_view, std::string_view>, 4U> rows{{
        {"Active profile",
         kProfileRows[RowIndexForProfile(shell.Profiles().ActiveProfile())].shortName},
        {"Theme", kE72ThemeNames[static_cast<std::size_t>(shell.E72Theme()) % 3U]},
        {"Effects", shell.ThemeEffectsEnabled() ? "On" : "Off"},
        {"Language", shell.IsRussian() ? "Russian" : "English"},
    }};
    const std::size_t cur = std::min(shell.ActiveCursor(), rows.size() - 1U);
    for (std::size_t i = 0U; i < rows.size(); ++i)
    {
        if (const NodeId r = b.AddNode(body, UiNodeKind::SettingRow, 42, UiSizeMode::Fixed);
            r != kInvalidNode)
        {
            b.Tree().Node(r).flags |= (i == cur) ? static_cast<std::uint8_t>(kFlagSelected) : 0U;
            b.SetTexts(r, rows[i].first, rows[i].second);
        }
    }
}

void BuildTelemetryTab(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const NodeId panel = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    auto& pn = b.Tree().Node(panel);
    pn.padX = 4;
    pn.padY = 2;
    pn.gap = 1;
    if (const NodeId sram = b.AddNode(panel, UiNodeKind::ProgressBar, 42, UiSizeMode::Fixed);
        sram != kInvalidNode)
    {
        auto& sn = b.Tree().Node(sram);
        sn.flags |= static_cast<std::uint8_t>(kFlagExpanded | kFlagAccent);
        sn.i0 = 242;
        sn.i1 = 256;
        b.SetTexts(sram, "World0 SRAM", "242 / 256 KB");
    }
    BuildLivePsramBar(shell.LiveContext(), b, panel);
    auto& sc = SharedScratch();
    std::array<char, 40U> buf{};
    const auto& t = shell.PowerTelemetry();
    static constexpr std::array<std::string_view, 5U> kTiers{"Act", "Idle", "Dim", "Slp", "Deep"};
    foundation::BufferWriter w0{buf};
    w0.write("ESP32-S3 · ")
        .write_u64(t.cpuFreqMhz)
        .write(" MHz (")
        .write(kTiers[std::min<std::size_t>(t.powerTier, 4U)])
        .write(")");
    static_cast<void>(sc.labels[0].assign(w0.view()));
    foundation::BufferWriter w1{buf};
    const std::uint32_t centi = (t.batteryMv % 1000U) / 10U;
    w1.write_u64(t.batteryMv / 1000U)
        .write(centi < 10U ? ".0" : ".")
        .write_u64(centi)
        .write(" V · ")
        .write_u64(shell.BatteryPercent())
        .write("% (~")
        .write_u64(t.remainingHoursTenths / 10U)
        .write("h)");
    static_cast<void>(sc.labels[1].assign(w1.view()));
    foundation::BufferWriter w2{buf};
    w2.write_u64(t.estimatedDrawMa)
        .write(" mA · BL ")
        .write_u64(t.backlightPercent)
        .write("% · GPS ")
        .write(t.gpsSleeping ? "Off" : "On");
    static_cast<void>(sc.labels[2].assign(w2.view()));
    AddInfoRow(b, panel, "CPU", sc.labels[0].view());
    AddInfoRow(b, panel, "Battery", sc.labels[1].view());
    AddInfoRow(b, panel, "Power", sc.labels[2].view());
}

void BuildBootControlTab(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 4U> kFields{{
        {"Active slot", "Slot A (verified)"},
        {"Rollback index", "14"},
        {"Bootloader", "Unlocked (dev)"},
        {"Kernel ABI", "v1.0 C2x"},
    }};
    for (const auto& [label, val] : kFields)
    {
        b.SetTexts(b.AddNode(body, UiNodeKind::SettingRow, 26, UiSizeMode::Fixed), label, val);
    }
    const std::size_t cur = shell.ActiveCursor() % 2U;
    AddIconListRow(b, body, 32, E72IconId::ControlPanel, "Reboot to Recovery", cur == 0U);
    AddIconListRow(b, body, 32, E72IconId::Terminal, "Enter Fastboot", cur == 1U);
}

void HandleControlPanelEnter(DesktopShell& shell) noexcept
{
    const std::size_t cur = shell.ActiveCursor() % 4U;
    if (cur == 0U)
    {
        const std::size_t next = (RowIndexForProfile(shell.Profiles().ActiveProfile()) + 1U) % 5U;
        shell.MutableProfiles().SetProfile(kProfileRows[next].id);
    }
    else if (cur == 1U)
    {
        shell.CycleE72Theme();
    }
    else if (cur == 2U)
    {
        shell.SetThemeEffectsEnabled(!shell.ThemeEffectsEnabled());
    }
    else
    {
        shell.ToggleLocale();
    }
    shell.NotifySettingsChanged();
}
} // namespace

void HandleProfilesInput(DesktopShell& shell, const ShellInputEvent& ev,
                         std::uint64_t nowMs) noexcept
{
    if (ev.key == ShellKey::Back || ev.key == ShellKey::Backspace)
    {
        if (shell.ActiveSubTab() != 4U || ev.key == ShellKey::Back)
            return shell.ReturnHome();
    }
    if (ev.key == ShellKey::Tab)
    {
        const auto next = static_cast<std::uint8_t>((shell.ActiveSubTab() + 1U) % 5U);
        shell.SetActiveSubTab(next);
        shell.SetActiveCursor((next == 0U) ? RowIndexForProfile(shell.Profiles().ActiveProfile())
                                           : 0U);
        return;
    }
    const std::uint8_t tab = static_cast<std::uint8_t>(shell.ActiveSubTab() % 5U);
    if (tab == 4U)
    {
        return HandleWifiSettingsInput(shell, ev, nowMs);
    }
    if (tab == 0U)
    {
        (ev.key == ShellKey::Enter)
            ? (shell.MutableProfiles().SetProfile(
                   kProfileRows[shell.ActiveCursor() % kProfileRows.size()].id),
               shell.NotifySettingsChanged())
        : (ev.key == ShellKey::Char && ev.ascii == 't')
            ? static_cast<void>(
                  shell.MutableProfiles().ActivateTimedSilent(nowMs, 30ULL * 60ULL * 1000ULL))
            : StepCursor(shell, ev.key, kProfileRows.size());
    }
    else if (tab == 1U)
    {
        (ev.key == ShellKey::Enter) ? HandleControlPanelEnter(shell)
                                    : StepCursor(shell, ev.key, 4U);
    }
    else if (tab == 3U)
    {
        const bool keyAct = (ev.key == ShellKey::Char && (ev.ascii == 'f' || ev.ascii == 'r'));
        (ev.key == ShellKey::Enter || keyAct)
            ? shell.RequestSystemAction(((ev.ascii == 'f') || (ev.key == ShellKey::Enter &&
                                                               (shell.ActiveCursor() % 2U) == 1U))
                                            ? SystemAction::RebootFastboot
                                            : SystemAction::RebootRecovery)
            : StepCursor(shell, ev.key, 2U);
    }
}

void BuildProfilesNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const std::uint8_t tab = static_cast<std::uint8_t>(shell.ActiveSubTab() % 5U);
    AddTabStrip(b, body, {"Profiles", "Control", "System", "Boot", "Wi-Fi"}, tab);
    (tab == 1U)   ? BuildControlPanelTab(shell, b, body)
    : (tab == 2U) ? BuildTelemetryTab(shell, b, body)
    : (tab == 3U) ? BuildBootControlTab(shell, b, body)
    : (tab == 4U) ? BuildWifiSettingsNodes(shell, b, body)
                  : BuildProfilesListTab(shell, b, body);
}

void InitUtilityView(DesktopShell& shell, ActiveAppId appId, std::uint64_t nowMs) noexcept
{
    switch (appId)
    {
    case ActiveAppId::PocketPim:
        return InitPimView(shell, nowMs);
    case ActiveAppId::BookReader:
        return InitBooksView(shell, nowMs);
    case ActiveAppId::SecurityVault:
        return InitVaultView(shell, nowMs);
    case ActiveAppId::OfflineMaps:
        return InitMapsView(shell, nowMs);
    case ActiveAppId::MediaPlayer:
        return InitMediaView(shell, nowMs);
    case ActiveAppId::Calculator:
    case ActiveAppId::Clock:
        return InitCalcClockView(shell, appId, nowMs);
    default:
        return;
    }
}

void HandleUtilityInput(DesktopShell& shell, const ShellInputEvent& ev,
                        std::uint64_t nowMs) noexcept
{
    switch (shell.CurrentApp())
    {
    case ActiveAppId::PocketPim:
        return HandlePimInput(shell, ev, nowMs);
    case ActiveAppId::BookReader:
        return HandleBooksInput(shell, ev, nowMs);
    case ActiveAppId::SecurityVault:
        return HandleVaultInput(shell, ev, nowMs);
    case ActiveAppId::OfflineMaps:
        return HandleMapsInput(shell, ev, nowMs);
    case ActiveAppId::MediaPlayer:
        return HandleMediaInput(shell, ev, nowMs);
    case ActiveAppId::Calculator:
    case ActiveAppId::Clock:
        return HandleCalcClockInput(shell, ev, nowMs);
    default:
        return StepCursor(shell, ev.key, 4U);
    }
}

void TickUtilityView(DesktopShell& shell, std::uint64_t nowMs) noexcept
{
    switch (shell.CurrentApp())
    {
    case ActiveAppId::MediaPlayer:
        return TickMediaView(shell, nowMs);
    case ActiveAppId::SecurityVault:
        return TickVaultView(shell, nowMs);
    case ActiveAppId::Calculator:
    case ActiveAppId::Clock:
        return TickCalcClockView(shell, nowMs);
    default:
        return;
    }
}

void BuildUtilityViewNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    switch (shell.CurrentApp())
    {
    case ActiveAppId::PocketPim:
        return BuildPimNodes(shell, b, body);
    case ActiveAppId::BookReader:
        return BuildBooksNodes(shell, b, body);
    case ActiveAppId::SecurityVault:
        return BuildVaultNodes(shell, b, body);
    case ActiveAppId::OfflineMaps:
        return BuildMapsNodes(shell, b, body);
    case ActiveAppId::MediaPlayer:
        return BuildMediaNodes(shell, b, body);
    case ActiveAppId::Calculator:
    case ActiveAppId::Clock:
        return BuildCalcClockNodes(shell, b, body);
    default:
        return;
    }
}
} // namespace gbx::apps::desktop_shell::views
