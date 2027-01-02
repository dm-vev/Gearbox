/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellCoreViews.cpp
 * Shell command runner view, output scrollback, and core view dispatch.
 */
#include "DesktopShellConsole.hpp"
#include "DesktopShellSeeds.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Applications/Launcher/LauncherLiveBinding.hpp"
#include "gbx/Applications/Profiles/ProfileLiveBinding.hpp"
#include "gbx/Applications/Shell/ShellCommandRunner.hpp"
#include "gbx/Applications/Shell/ShellLiveBindings.hpp"
#include "gbx/Foundation/Format.hpp"
#include <algorithm>
#include <array>
namespace gbx::apps::desktop_shell::views
{
namespace
{
using api::user_interface::UiThemeMode;
using api::user_interface::tree::kInvalidNode;
using namespace seeds;
ViewScratch g_sharedScratch{};

void SeedLocalShell(ShellViewState& st) noexcept
{
    st.logCount = 0U, st.PushLine("Gearbox6 Shell (type 'help')");
}

void SaveShellLogToSd(ShellViewState& st) noexcept
{
    std::array<char, 1664> buf{};
    foundation::BufferWriter log{buf};
    for (std::size_t i = 0; i < st.logCount; ++i)
        log.write(st.log[i].view()).write("\n");
    const bool ok = st.live && !log.truncated() && st.live->SaveLog(log.view()).is_ok();
    st.PushLine(ok ? "[INF] Saved /sd/logs/shell.log" : "[ERR] Failed writing log");
}

bool HandleSysBuiltin(DesktopShell& shell, ShellViewState& st, std::string_view cmd) noexcept
{
    if (cmd == "fastboot" || cmd == "recovery" || cmd == "poweroff")
    {
        const auto act = (cmd == "fastboot") ? SystemAction::RebootFastboot
                                             : (cmd == "recovery" ? SystemAction::RebootRecovery
                                                                  : SystemAction::PowerOff);
        return st.PushLine("[INF] System action requested"), shell.RequestSystemAction(act), true;
    }
    if (cmd == "theme" || cmd == "theme day" || cmd == "theme night")
    {
        (cmd == "theme day")
            ? shell.SetThemeMode(UiThemeMode::DaylightHighContrast)
            : (cmd == "theme night" ? shell.SetThemeMode(UiThemeMode::ObsidianNight)
                                    : shell.ToggleTheme());
        return shell.NotifySettingsChanged(), st.PushLine("[INF] Theme updated"), true;
    }
    if (cmd == "lang" || cmd == "lang ru" || cmd == "lang en")
    {
        (cmd == "lang ru") ? shell.SetLocale(launcher::Locale::Russian)
                           : (cmd == "lang en" ? shell.SetLocale(launcher::Locale::English)
                                               : shell.ToggleLocale());
        return shell.NotifySettingsChanged(), st.PushLine("[INF] Locale updated"), true;
    }
    if (cmd.starts_with("usb "))
    {
        if (!shell.LiveContext() || !shell.LiveContext()->setUsbMode)
            return st.PushLine("[ERR] USB unavailable"), true;
        const std::string_view m = cmd.substr(4U);
        if (m != "msc" && m != "cdc" && m != "off" && m != "charge")
            return st.PushLine("[ERR] Invalid USB mode"), true;
        const bool ok =
            shell.LiveContext()->setUsbMode(shell.LiveContext()->hostCtx, m == "msc"   ? 1U
                                                                          : m == "cdc" ? 2U
                                                                                       : 0U);
        st.PushLine(ok ? "[INF] USB mode updated" : "[ERR] USB mode failed");
        return true;
    }
    return (cmd == "exit") ? (shell.ReturnHome(), true) : false;
}

void ExecuteShellLine(DesktopShell& shell, ShellViewState& st, std::uint64_t nowMs) noexcept
{
    if (st.inputLen == 0U)
    {
        return;
    }
    const foundation::StaticString<64U> cmdBuf{std::string_view{st.input.data(), st.inputLen}};
    const std::string_view cmd = cmdBuf.view();
    st.SetInput("");
    std::array<char, 72U> echo{};
    st.PushMultiline(foundation::BufferWriter{echo}
                         .write(st.tab == 1U ? "ops@bridge:~$ " : "gbx$ ")
                         .write(cmd)
                         .view());
    if (shell.LiveContext() && !st.live)
        return st.PushLine("[ERR] Shell unavailable");
    if (HandleSysBuiltin(shell, st, cmd))
    {
        return;
    }
    if (cmd.starts_with("profile "))
    {
        auto profile = profiles::ProfileSwitcherModel::ParseProfileName(cmd.substr(8U));
        if (!profile)
            return st.PushLine("[ERR] Invalid profile");
        const auto* ctx = shell.LiveContext();
        if (ctx && (!ctx->profiles || !ctx->profiles->ApplyProfile(*profile).is_ok()))
            return st.PushLine("[ERR] Profile failed");
        shell.MutableProfiles().SetProfile(*profile);
        shell.NotifySettingsChanged();
    }
    using Radio = api::user_interface::StatusRadioMode;
    const auto mode = shell.StatusBar().m_radioMode;
    auto& runner = st.Runner();
    runner.SetUptimeMs(nowMs);
    runner.SetActiveProfile(shell.Profiles().ActivePolicy().nameEn);
    runner.SetActiveRadio(mode == Radio::MeshCore     ? "MeshCore"
                          : mode == Radio::Meshtastic ? "Meshtastic"
                                                      : "Off");
    std::array<char, 512U> out{};
    const auto res = st.live ? st.live->ExecuteLive(cmd, out) : runner.Execute(cmd, out);
    if (runner.ConsumeClearRequested())
    {
        st.logCount = st.scrollOffset = 0U;
        return;
    }
    st.Show(res, out);
}

void ApplyShellPopupAction(DesktopShell& shell, ShellViewState& st) noexcept
{
    st.popupOpen = false;
    st.scrollOffset = 0;
    switch (st.popupCursor)
    {
    case 0:
        st.tab = static_cast<std::uint8_t>((st.tab + 1U) % 3U);
        break;
    case 1:
        if (st.live)
            st.live->Cancel();
        st.SetInput("");
        st.PushLine("gbx$ ^C");
        break;
    case 2:
        st.SetInput("");
        break;
    case 3:
        st.large = !st.large;
        break;
    case 4:
        shell.CycleE72Theme();
        shell.NotifySettingsChanged();
        break;
    case 5:
        st.logCount = 0;
        break;
    case 6:
        SaveShellLogToSd(st);
        break;
    case 7:
        st.tab = 0;
        st.SetInput(st.Runner().HistoryPrev());
        break;
    }
}
void HandleShellKey(DesktopShell& shell, ShellViewState& st, const ShellInputEvent& ev,
                    std::uint64_t nowMs) noexcept
{
    if (st.popupOpen)
    {
        const std::size_t n = kShellOptions.size();
        return (ev.key == ShellKey::Back || ev.key == ShellKey::Menu)
                   ? static_cast<void>(st.popupOpen = false)
                   : ((ev.key == ShellKey::Up || ev.key == ShellKey::Down)
                          ? static_cast<void>(
                                st.popupCursor = static_cast<std::uint8_t>(
                                    (st.popupCursor + ((ev.key == ShellKey::Up) ? (n - 1U) : 1U)) %
                                    n))
                          : ((ev.key == ShellKey::Enter) ? ApplyShellPopupAction(shell, st)
                                                         : void()));
    }
    if (ev.key == ShellKey::Menu || ev.key == ShellKey::Back || ev.key == ShellKey::Tab)
    {
        return (ev.key == ShellKey::Menu)
                   ? static_cast<void>((st.popupOpen = true, st.popupCursor = 0U))
                   : ((ev.key == ShellKey::Back)
                          ? shell.ReturnHome()
                          : static_cast<void>(st.tab =
                                                  static_cast<std::uint8_t>((st.tab + 1U) % 3U)));
    }
    if (st.tab && shell.LiveContext())
    {
        if (st.tab == 2U && ev.key == ShellKey::Enter)
            shell.OpenApp(ActiveAppId::Terminal, nowMs);
        return;
    }
    if (EditLineInput(st.input.data(), st.input.size(), st.inputLen, ev))
    {
        return;
    }
    if (ev.key == ShellKey::Enter)
    {
        return ExecuteShellLine(shell, st, nowMs);
    }
    if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        const std::size_t maxSc = st.MaxScroll();
        (maxSc > 0U && st.inputLen == 0U && st.tab == 0U)
            ? static_cast<void>(st.scrollOffset = static_cast<std::uint8_t>(
                                    (ev.key == ShellKey::Up)
                                        ? std::min<std::size_t>(st.scrollOffset + 1U, maxSc)
                                        : (st.scrollOffset ? (st.scrollOffset - 1U) : 0U)))
            : st.SetInput((ev.key == ShellKey::Up) ? st.Runner().HistoryPrev()
                                                   : st.Runner().HistoryNext());
    }
}

void BuildShellNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* st = shell.ActiveStateAs<ShellViewState>();
    const std::uint8_t tab = (st != nullptr) ? static_cast<std::uint8_t>(st->tab % 3U) : 0U;
    AddTabStrip(b, body, {"Local", "SSH", "UART"}, tab);
    const NodeId pane = b.AddNode(body, UiNodeKind::TerminalPane, 0, UiSizeMode::Fill);
    if (st == nullptr || pane == kInvalidNode)
    {
        return;
    }
    auto& sc = SharedScratch();
    std::size_t outCount = 0U;
    const bool liveMode = shell.LiveContext() != nullptr;
    if (tab == 2U || tab == 1U)
    {
        constexpr std::array<std::string_view, 1> kLU{"Enter: serial Terminal"},
            kLS{"SSH unavailable"};
        const std::span<const std::string_view> src =
            (tab == 2U) ? (liveMode ? std::span<const std::string_view>{kLU}
                                    : std::span<const std::string_view>{kUartSeedLines})
                        : (liveMode ? std::span<const std::string_view>{kLS}
                                    : std::span<const std::string_view>{kSshSeedLines});
        for (const auto line : src)
        {
            sc.lineViews[outCount++] = line;
        }
    }
    else
    {
        outCount = st->Fill(sc.lineViews);
    }
    if (tab == 0U || (tab == 1U && !liveMode))
    {
        const std::size_t shown = std::min(st->inputLen, st->Columns() - (tab == 1U ? 15U : 6U));
        std::array<char, 54U> pbuf{};
        (void)sc.lines[0U].assign(foundation::BufferWriter{pbuf}
                                      .write(tab == 1U ? "ops@bridge:~$ " : "gbx$ ")
                                      .write({st->input.data() + (st->inputLen - shown), shown})
                                      .write("_")
                                      .view());
        sc.lineViews[outCount++] = sc.lines[0U].view();
    }
    auto& pn = b.Tree().Node(pane);
    pn.userData = sc.lineViews.data(), pn.i0 = static_cast<std::int32_t>(outCount),
    pn.i1 = st->large ? 2 : 1;
    pn.flags |= api::user_interface::tree::kFlagAccent;
    st->popupOpen ? AddPopupOverlay(b, body, kShellOptions, st->popupCursor, 4, 160) : void();
}

} // namespace

ViewScratch& SharedScratch() noexcept
{
    return g_sharedScratch;
}

void InitCoreView(DesktopShell& shell, ActiveAppId appId, std::uint64_t nowMs) noexcept
{
    if (appId == ActiveAppId::Shell)
    {
        auto& state = *shell.EmplaceActiveState<ShellViewState>();
        state.live = shell.LiveContext() ? shell.LiveContext()->shell : nullptr;
        return SeedLocalShell(state);
    }
    if (appId != ActiveAppId::Profiles)
    {
        return (appId == ActiveAppId::FileManager) ? InitFilesView(shell, nowMs)
                                                   : InitFeedView(shell, appId, nowMs);
    }
    auto* ctx = shell.LiveContext();
    (ctx && ctx->launcher) ? (void)ctx->launcher->SyncPackages() : void();
    shell.SetActiveSubTab(0U);
    const auto id = shell.Profiles().ActiveProfile();
    shell.SetActiveCursor(id == profiles::ProfileId::Outdoor ? 3U
                          : id == profiles::ProfileId::Eco   ? 2U
                                                             : static_cast<std::size_t>(id));
}
void HandleCoreInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    const ActiveAppId app = shell.CurrentApp();
    if (app == ActiveAppId::Shell)
    {
        auto* st = shell.ActiveStateAs<ShellViewState>();
        return st ? HandleShellKey(shell, *st, ev, nowMs) : void();
    }
    if (app != ActiveAppId::Profiles)
    {
        return (app == ActiveAppId::FileManager) ? HandleFilesInput(shell, ev, nowMs)
                                                 : HandleFeedInput(shell, ev, nowMs);
    }
    const auto prev = shell.ActiveProfile();
    HandleProfilesInput(shell, ev, nowMs);
    auto* ctx = shell.LiveContext();
    (ctx && ctx->profiles && shell.ActiveProfile() != prev)
        ? (void)ctx->profiles->ApplyProfile(shell.ActiveProfile())
        : void();
}

void TickCoreView(DesktopShell& sh, std::uint64_t) noexcept
{
    if (sh.CurrentApp() != ActiveAppId::Shell)
        return;
    auto* st = sh.ActiveStateAs<ShellViewState>();
    if (!st || !st->live || !st->live->Pending())
        return;
    std::array<char, 512> out{};
    const auto n = st->live->Poll(out);
    if (!n && n.error().code() == foundation::StatusCode::WouldBlock)
        return;
    st->Show(n, out);
    sh.MarkDirty();
}
void BuildCoreViewNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const ActiveAppId app = shell.CurrentApp();
    (app == ActiveAppId::Shell)         ? BuildShellNodes(shell, b, body)
    : (app == ActiveAppId::FileManager) ? BuildFilesNodes(shell, b, body)
    : (app == ActiveAppId::Profiles)    ? BuildProfilesNodes(shell, b, body)
                                        : BuildFeedViewNodes(shell, b, body);
}

} // namespace gbx::apps::desktop_shell::views
