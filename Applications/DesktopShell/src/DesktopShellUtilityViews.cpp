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

void BuildTelemetryTab(UiBuilder& b, NodeId body) noexcept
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
    if (const NodeId psram = b.AddNode(panel, UiNodeKind::ProgressBar, 42, UiSizeMode::Fixed);
        psram != kInvalidNode)
    {
        auto& prn = b.Tree().Node(psram);
        prn.flags |= kFlagExpanded;
        prn.i0 = 18;
        prn.i1 = 80;
        b.SetTexts(psram, "World1 PSRAM", "1.8 / 8.0 MB");
    }
    AddInfoRow(b, panel, "CPU", "ESP32-S3 · 240 MHz");
    AddInfoRow(b, panel, "Battery", "3.98 V · 78%");
    AddInfoRow(b, panel, "SX1262 Temp", "31 °C");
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
}

} // namespace

void HandleProfilesInput(DesktopShell& shell, const ShellInputEvent& ev,
                         std::uint64_t nowMs) noexcept
{
    if (ev.key == ShellKey::Back)
    {
        shell.ReturnHome();
        return;
    }
    if (ev.key == ShellKey::Tab)
    {
        const auto next = static_cast<std::uint8_t>((shell.ActiveSubTab() + 1U) % 4U);
        shell.SetActiveSubTab(next);
        shell.SetActiveCursor((next == 0U) ? RowIndexForProfile(shell.Profiles().ActiveProfile())
                                           : 0U);
        return;
    }
    const std::uint8_t tab = static_cast<std::uint8_t>(shell.ActiveSubTab() % 4U);
    if (tab == 0U)
    {
        (ev.key == ShellKey::Enter)
            ? shell.MutableProfiles().SetProfile(
                  kProfileRows[shell.ActiveCursor() % kProfileRows.size()].id)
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
    const std::uint8_t tab = static_cast<std::uint8_t>(shell.ActiveSubTab() % 4U);
    AddTabStrip(b, body, {"Profiles", "Control", "System", "Boot"}, tab);
    (tab == 1U)   ? BuildControlPanelTab(shell, b, body)
    : (tab == 2U) ? BuildTelemetryTab(b, body)
    : (tab == 3U) ? BuildBootControlTab(shell, b, body)
                  : BuildProfilesListTab(shell, b, body);
}

void InitUtilityView(DesktopShell& shell, ActiveAppId appId, std::uint64_t nowMs) noexcept
{
    if (appId == ActiveAppId::PocketPim)
    {
        InitPimView(shell, nowMs);
    }
    else if (appId == ActiveAppId::BookReader)
    {
        InitBooksView(shell, nowMs);
    }
    else if (appId == ActiveAppId::SecurityVault)
    {
        InitVaultView(shell, nowMs);
    }
    else if (appId == ActiveAppId::OfflineMaps)
    {
        InitMapsView(shell, nowMs);
    }
    else if (appId == ActiveAppId::MediaPlayer)
    {
        InitMediaView(shell, nowMs);
    }
    else if (appId == ActiveAppId::Calculator || appId == ActiveAppId::Clock)
    {
        InitCalcClockView(shell, appId, nowMs);
    }
}

void HandleUtilityInput(DesktopShell& shell, const ShellInputEvent& ev,
                        std::uint64_t nowMs) noexcept
{
    const ActiveAppId app = shell.CurrentApp();
    if (app == ActiveAppId::PocketPim)
    {
        HandlePimInput(shell, ev, nowMs);
    }
    else if (app == ActiveAppId::BookReader)
    {
        HandleBooksInput(shell, ev, nowMs);
    }
    else if (app == ActiveAppId::SecurityVault)
    {
        HandleVaultInput(shell, ev, nowMs);
    }
    else if (app == ActiveAppId::OfflineMaps)
    {
        HandleMapsInput(shell, ev, nowMs);
    }
    else if (app == ActiveAppId::MediaPlayer)
    {
        HandleMediaInput(shell, ev, nowMs);
    }
    else if (app == ActiveAppId::Calculator || app == ActiveAppId::Clock)
    {
        HandleCalcClockInput(shell, ev, nowMs);
    }
    else
    {
        StepCursor(shell, ev.key, 4U);
    }
}

void TickUtilityView(DesktopShell& shell, std::uint64_t nowMs) noexcept
{
    const ActiveAppId app = shell.CurrentApp();
    if (app == ActiveAppId::MediaPlayer)
    {
        TickMediaView(shell, nowMs);
    }
    else if (app == ActiveAppId::SecurityVault)
    {
        TickVaultView(shell, nowMs);
    }
    else if (app == ActiveAppId::Calculator || app == ActiveAppId::Clock)
    {
        TickCalcClockView(shell, nowMs);
    }
}

void BuildUtilityViewNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const ActiveAppId app = shell.CurrentApp();
    if (app == ActiveAppId::PocketPim)
    {
        BuildPimNodes(shell, b, body);
    }
    else if (app == ActiveAppId::BookReader)
    {
        BuildBooksNodes(shell, b, body);
    }
    else if (app == ActiveAppId::SecurityVault)
    {
        BuildVaultNodes(shell, b, body);
    }
    else if (app == ActiveAppId::OfflineMaps)
    {
        BuildMapsNodes(shell, b, body);
    }
    else if (app == ActiveAppId::MediaPlayer)
    {
        BuildMediaNodes(shell, b, body);
    }
    else if (app == ActiveAppId::Calculator || app == ActiveAppId::Clock)
    {
        BuildCalcClockNodes(shell, b, body);
    }
}

} // namespace gbx::apps::desktop_shell::views
