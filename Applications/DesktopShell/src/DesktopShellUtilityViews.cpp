/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellUtilityViews.cpp
 * Utility desktop shell views for Calculator, Clock, Settings, and Diagnostics.
 */
#include "DesktopShellSeeds.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Applications/FileManager/FileBrowserLiveVfs.hpp"
#include "gbx/Applications/SecurityVault/TotpVaultPersistence.hpp"
#include "gbx/Applications/Shell/ShellLiveBindings.hpp"
#include "gbx/Foundation/Format.hpp"
#include <algorithm>
#include <array>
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
        rn.icon = icon, rn.iconSize = E72IconSize::S24, rn.font = E72FontFace::Row17,
        rn.i0 = rn.i1 = 1,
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
            (void)sc.labels[i].assign(foundation::BufferWriter{tb}
                                          .write("Silent (")
                                          .write_u64(remSec / 60ULL)
                                          .write((remSec % 60ULL) < 10ULL ? ":0" : ":")
                                          .write_u64(remSec % 60ULL)
                                          .write(")")
                                          .view());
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
    pn.padX = 4, pn.padY = 2, pn.gap = 1;
    const auto* ctx = shell.LiveContext();
    auto& sc = SharedScratch();
    std::array<char, 40U> buf{};
    if (const NodeId sram = b.AddNode(panel, UiNodeKind::ProgressBar, 42, UiSizeMode::Fixed);
        sram != kInvalidNode)
    {
        auto& sn = b.Tree().Node(sram);
        constexpr std::int32_t kShellKb = static_cast<std::int32_t>(sizeof(DesktopShell) / 1024U);
        sn.flags |= static_cast<std::uint8_t>(kFlagExpanded | kFlagAccent), sn.i0 = kShellKb,
                                                                            sn.i1 = 160;
        (void)sc.labels[3].assign(foundation::BufferWriter{buf}
                                      .write_u64(static_cast<std::uint64_t>(kShellKb))
                                      .write(" / 160 KB (Static)")
                                      .view());
        b.SetTexts(sram, "World0 DRAM", sc.labels[3].view());
    }
    if (const NodeId link = b.AddNode(panel, UiNodeKind::ProgressBar, 42, UiSizeMode::Fixed);
        link != kInvalidNode)
    {
        auto& prn = b.Tree().Node(link);
        prn.flags |= kFlagExpanded, prn.i1 = 100;
        if (ctx != nullptr)
        {
            const auto& bs = ctx->bridgeStatus;
            prn.i0 = bs.bridgeConnected ? 100 : (bs.wifiConnected ? 50 : 0);
            (void)sc.labels[4].assign(foundation::BufferWriter{buf}
                                          .write(bs.wifiConnected ? "Wi-Fi OK" : "Wi-Fi Off")
                                          .write(bs.bridgeConnected ? " · Bridge OK" : " · Offline")
                                          .view());
            b.SetTexts(link, "Connectivity", sc.labels[4].view());
        }
        else
        {
            prn.i0 = 0, b.SetTexts(link, "World1 PSRAM", "8.0 MB TLSF Arena");
        }
    }
    const auto& t = shell.PowerTelemetry();
    static constexpr std::array<std::string_view, 5U> kTiers{"Act", "Idle", "Dim", "Slp", "Deep"};
    (void)sc.labels[0].assign(foundation::BufferWriter{buf}
                                  .write("ESP32-S3 · ")
                                  .write_u64(t.cpuFreqMhz)
                                  .write(" MHz (")
                                  .write(kTiers[std::min<std::size_t>(t.powerTier, 4U)])
                                  .write(")")
                                  .view());
    const std::uint32_t centi = (t.batteryMv % 1000U) / 10U;
    (void)sc.labels[1].assign(foundation::BufferWriter{buf}
                                  .write_u64(t.batteryMv / 1000U)
                                  .write(centi < 10U ? ".0" : ".")
                                  .write_u64(centi)
                                  .write(" V · ")
                                  .write_u64(shell.BatteryPercent())
                                  .write("% (~")
                                  .write_u64(t.remainingHoursTenths / 10U)
                                  .write("h)")
                                  .view());
    (void)sc.labels[2].assign(foundation::BufferWriter{buf}
                                  .write_u64(t.estimatedDrawMa)
                                  .write(" mA · BL ")
                                  .write_u64(t.backlightPercent)
                                  .write("% · GPS ")
                                  .write(t.gpsSleeping ? "Off" : "On")
                                  .view());
    AddInfoRow(b, panel, "CPU", sc.labels[0].view()),
        AddInfoRow(b, panel, "Battery", sc.labels[1].view()),
        AddInfoRow(b, panel, "Power", sc.labels[2].view());
}

void BuildBootControlTab(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* ctx = shell.LiveContext();
    const std::pair<std::string_view, std::string_view> fields[4]{
        {"Active slot", "Slot A"},
        {"Target", ctx ? "ESP32-S3 T-Deck" : "Host Simulator"},
        {"Bridge", ctx ? ctx->bridgeStatus.endpoint.view() : "Offline"},
        {"Kernel ABI", "v1.0 C2x"}};
    for (const auto& [label, val] : fields)
    {
        b.SetTexts(b.AddNode(body, UiNodeKind::SettingRow, 26, UiSizeMode::Fixed), label, val);
    }
    const std::size_t cur = shell.ActiveCursor() % 2U;
    AddIconListRow(b, body, 32, E72IconId::ControlPanel, "Reboot to Recovery", cur == 0U),
        AddIconListRow(b, body, 32, E72IconId::Terminal, "Enter Fastboot", cur == 1U);
}

void HandleControlPanelEnter(DesktopShell& shell) noexcept
{
    const std::size_t cur = shell.ActiveCursor() % 4U;
    (cur == 0U)
        ? shell.MutableProfiles().SetProfile(
              kProfileRows[(RowIndexForProfile(shell.Profiles().ActiveProfile()) + 1U) % 5U].id)
    : (cur == 1U) ? shell.CycleE72Theme()
    : (cur == 2U) ? shell.SetThemeEffectsEnabled(!shell.ThemeEffectsEnabled())
                  : shell.ToggleLocale();
    shell.NotifySettingsChanged();
}
} // namespace

void HandleProfilesInput(DesktopShell& shell, const ShellInputEvent& ev,
                         std::uint64_t nowMs) noexcept
{
    if (ev.key == ShellKey::Back)
    {
        return shell.ReturnHome();
    }
    if (ev.key == ShellKey::Tab)
    {
        const auto next = static_cast<std::uint8_t>((shell.ActiveSubTab() + 1U) % 4U);
        return shell.SetActiveSubTab(next),
               shell.SetActiveCursor(
                   (next == 0U) ? RowIndexForProfile(shell.Profiles().ActiveProfile()) : 0U);
    }
    const std::uint8_t tab = static_cast<std::uint8_t>(shell.ActiveSubTab() % 4U);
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
    else if (tab == 1U || tab == 3U)
    {
        if (tab == 1U)
        {
            return (ev.key == ShellKey::Enter) ? HandleControlPanelEnter(shell)
                                               : StepCursor(shell, ev.key, 4U);
        }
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
    const std::uint8_t tab = static_cast<std::uint8_t>(shell.ActiveSubTab() % 4U);
    AddTabStrip(b, body, {"Profiles", "Control", "System", "Boot"}, tab);
    (tab == 1U)   ? BuildControlPanelTab(shell, b, body)
    : (tab == 2U) ? BuildTelemetryTab(shell, b, body)
    : (tab == 3U) ? BuildBootControlTab(shell, b, body)
                  : BuildProfilesListTab(shell, b, body);
}

void InitUtilityView(DesktopShell& sh, ActiveAppId id, std::uint64_t ms) noexcept
{
    (id == ActiveAppId::PocketPim)                                ? InitPimView(sh, ms)
    : (id == ActiveAppId::BookReader)                             ? InitBooksView(sh, ms)
    : (id == ActiveAppId::SecurityVault)                          ? InitVaultView(sh, ms)
    : (id == ActiveAppId::OfflineMaps)                            ? InitMapsView(sh, ms)
    : (id == ActiveAppId::MediaPlayer)                            ? InitMediaView(sh, ms)
    : (id == ActiveAppId::Calculator || id == ActiveAppId::Clock) ? InitCalcClockView(sh, id, ms)
                                                                  : void();
}
void HandleUtilityInput(DesktopShell& sh, const ShellInputEvent& ev, std::uint64_t ms) noexcept
{
    const ActiveAppId id = sh.CurrentApp();
    (id == ActiveAppId::PocketPim)                                ? HandlePimInput(sh, ev, ms)
    : (id == ActiveAppId::BookReader)                             ? HandleBooksInput(sh, ev, ms)
    : (id == ActiveAppId::SecurityVault)                          ? HandleVaultInput(sh, ev, ms)
    : (id == ActiveAppId::OfflineMaps)                            ? HandleMapsInput(sh, ev, ms)
    : (id == ActiveAppId::MediaPlayer)                            ? HandleMediaInput(sh, ev, ms)
    : (id == ActiveAppId::Calculator || id == ActiveAppId::Clock) ? HandleCalcClockInput(sh, ev, ms)
                                                                  : StepCursor(sh, ev.key, 4U);
}
void TickUtilityView(DesktopShell& sh, std::uint64_t ms) noexcept
{
    const ActiveAppId id = sh.CurrentApp();
    (id == ActiveAppId::MediaPlayer)                              ? TickMediaView(sh, ms)
    : (id == ActiveAppId::SecurityVault)                          ? TickVaultView(sh, ms)
    : (id == ActiveAppId::Calculator || id == ActiveAppId::Clock) ? TickCalcClockView(sh, ms)
                                                                  : void();
}
void BuildUtilityViewNodes(const DesktopShell& sh, UiBuilder& b, NodeId body) noexcept
{
    const ActiveAppId id = sh.CurrentApp();
    (id == ActiveAppId::PocketPim)                                ? BuildPimNodes(sh, b, body)
    : (id == ActiveAppId::BookReader)                             ? BuildBooksNodes(sh, b, body)
    : (id == ActiveAppId::SecurityVault)                          ? BuildVaultNodes(sh, b, body)
    : (id == ActiveAppId::OfflineMaps)                            ? BuildMapsNodes(sh, b, body)
    : (id == ActiveAppId::MediaPlayer)                            ? BuildMediaNodes(sh, b, body)
    : (id == ActiveAppId::Calculator || id == ActiveAppId::Clock) ? BuildCalcClockNodes(sh, b, body)
                                                                  : void();
}
void LoadFilePreviewLines(DesktopShell& shell, std::span<foundation::StaticString<46U>> dst,
                          std::size_t& outCount) noexcept
{
    outCount = 0U;
    const auto* ctx = shell.LiveContext();
    auto* vfs = ctx ? ctx->files : nullptr;
    const auto* ent = vfs ? vfs->SelectedEntry() : nullptr;
    if (!vfs || !ent || ent->kind == file_manager::FileKind::Directory)
    {
        return static_cast<void>(dst[outCount++].assign(
            !vfs ? "Open a live VFS file to preview"
                 : (ent ? "Directory — press Enter to open" : "No file selected")));
    }
    if (ctx->vaultHooks && ctx->vaultHooks->readFile)
    {
        std::array<std::uint8_t, 256U> raw{};
        const auto n =
            ctx->vaultHooks->readFile(ctx->vaultHooks->userContext, ent->path.view(), raw);
        if (n && *n > 0U)
        {
            return seeds::FillPreviewLines(dst, outCount,
                                           {reinterpret_cast<const char*>(raw.data()), *n});
        }
    }
    if (ctx->shell)
    {
        std::array<char, 80U> cmd{};
        std::array<char, 256U> out{};
        const auto n = ctx->shell->ExecuteLive(
            foundation::BufferWriter{cmd}.write("cat ").write(ent->path.view()).view(), out);
        if (n && *n > 0U)
        {
            return seeds::FillPreviewLines(dst, outCount, {out.data(), *n});
        }
    }
    std::array<char, 192U> info{};
    const auto n = vfs->FormatSelectedInfo(info);
    n ? seeds::FillPreviewLines(dst, outCount, {info.data(), *n})
      : static_cast<void>(dst[outCount++].assign("Empty or unreadable file"));
}

} // namespace gbx::apps::desktop_shell::views
