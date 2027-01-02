/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellCoreViews.cpp
 * Shell command runner view, output scrollback, and core view dispatch.
 */
#include "DesktopShellSeeds.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Applications/Launcher/LauncherLiveBinding.hpp"
#include "gbx/Applications/Profiles/ProfileLiveBinding.hpp"
#include "gbx/Applications/SecurityVault/TotpVaultPersistence.hpp"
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

struct ShellViewState
{
    shell::ShellCommandRunner runner{};
    std::array<foundation::StaticString<50U>, 12U> log{};
    std::size_t logCount{0U};
    std::array<char, 65U> input{};
    std::size_t inputLen{0U};
    std::uint8_t tab{0U}, popupCursor{0U}, scrollOffset{0U};
    bool popupOpen{false};

    void PushLine(std::string_view text) noexcept
    {
        if (logCount < log.size())
        {
            return static_cast<void>(log[logCount++].assign(text));
        }
        std::copy(log.begin() + 1, log.end(), log.begin()), (void)log.back().assign(text);
    }

    void PushMultiline(std::string_view text) noexcept
    {
        for (std::size_t s = 0U; s < text.size();)
        {
            const std::size_t nl = text.find('\n', s);
            const std::string_view seg =
                text.substr(s, ((nl == std::string_view::npos) ? text.size() : nl) - s);
            for (std::size_t off = 0U; off < seg.size(); off += 48U)
            {
                PushLine(seg.substr(off, 48U));
            }
            s = (nl == std::string_view::npos) ? text.size() : (nl + 1U);
        }
    }

    void SetInput(std::string_view text) noexcept
    {
        inputLen = std::min(text.size(), input.size() - 1U);
        std::copy_n(text.data(), inputLen, input.data()), input[inputLen] = '\0';
    }
};

void SeedLocalShell(ShellViewState& st) noexcept
{
    st.logCount = 0U, st.PushLine("Gearbox6 Shell (type 'help')");
}

void SaveShellLogToSd(const DesktopShell& shell, ShellViewState& st) noexcept
{
    const auto* ctx = shell.LiveContext();
    std::array<char, 64U> tmp{};
    (ctx && ctx->shell) ? (void)ctx->shell->ExecuteLive("mkdir /sd/logs", tmp) : void();
    if (ctx && ctx->vaultHooks && ctx->vaultHooks->writeFile)
    {
        std::array<char, 640U> buf{};
        foundation::BufferWriter bw{buf};
        for (std::size_t i = 0U; i < st.logCount; ++i)
        {
            bw.write(st.log[i].view()).write("\n");
        }
        const std::string_view out = bw.view();
        const bool ok =
            ctx->vaultHooks
                ->writeFile(ctx->vaultHooks->userContext, "/sd/logs/shell.log",
                            {reinterpret_cast<const std::uint8_t*>(out.data()), out.size()})
                .is_ok();
        return st.PushLine(ok ? "[INF] Saved /sd/logs/shell.log" : "[ERR] Failed writing log");
    }
    st.PushLine("[ERR] SD storage unavailable");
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
    if (cmd.starts_with("usb ") && shell.LiveContext() && shell.LiveContext()->setUsbMode)
    {
        const std::string_view m = cmd.substr(4U);
        return (void)shell.LiveContext()->setUsbMode(shell.LiveContext()->hostCtx,
                                                     (m == "msc") ? 1U : ((m == "cdc") ? 2U : 0U)),
               st.PushLine("[INF] USB mode updated"), true;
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
    st.PushLine(foundation::BufferWriter{echo}
                    .write(st.tab == 1U ? "ops@bridge:~$ " : "gbx$ ")
                    .write(cmd)
                    .view());
    if (HandleSysBuiltin(shell, st, cmd))
    {
        return;
    }
    if (cmd.starts_with("profile "))
    {
        if (const auto p = profiles::ProfileSwitcherModel::ParseProfileName(cmd.substr(8U)); p)
        {
            shell.MutableProfiles().SetProfile(*p);
            if (auto* ctx = shell.LiveContext(); ctx && ctx->profiles)
            {
                (void)ctx->profiles->ApplyProfile(*p);
            }
        }
    }
    const auto& pol = shell.Profiles().ActivePolicy();
    st.runner.SetUptimeMs(nowMs), st.runner.SetActiveProfile(pol.nameEn),
        st.runner.SetActiveRadio(pol.loraRxEnabled ? "MeshCore" : "Off");
    std::array<char, 512U> out{};
    const auto res = (shell.LiveContext() && shell.LiveContext()->shell)
                         ? shell.LiveContext()->shell->ExecuteLive(cmd, out)
                         : st.runner.Execute(cmd, out);
    if (cmd == "clear" || st.runner.ConsumeClearRequested())
    {
        return static_cast<void>(st.logCount = 0U);
    }
    res ? st.PushMultiline({out.data(), *res}) : st.PushLine("[ERR] Unknown cmd");
}

void ApplyShellPopupAction(DesktopShell& shell, ShellViewState& st) noexcept
{
    const std::uint8_t act = static_cast<std::uint8_t>(st.popupCursor % kShellOptions.size());
    st.popupOpen = false;
    st.scrollOffset = 0;
    (act == 0U)   ? static_cast<void>(st.tab = static_cast<std::uint8_t>((st.tab + 1U) % 3U))
    : (act == 1U) ? static_cast<void>((st.SetInput(""), st.PushLine("gbx$ ^C")))
    : (act == 2U) ? st.SetInput("")
    : (act == 4U) ? (shell.CycleE72Theme(), shell.NotifySettingsChanged())
    : (act == 5U) ? static_cast<void>(st.logCount = 0U)
    : (act == 6U) ? SaveShellLogToSd(shell, st)
                  : st.SetInput(st.runner.HistoryPrev());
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
        const std::size_t maxSc = (st.logCount > 7U) ? (st.logCount - 7U) : 0U;
        (maxSc > 0U && st.inputLen == 0U && st.tab == 0U)
            ? static_cast<void>(st.scrollOffset = static_cast<std::uint8_t>(
                                    (ev.key == ShellKey::Up)
                                        ? std::min<std::size_t>(st.scrollOffset + 1U, maxSc)
                                        : (st.scrollOffset ? (st.scrollOffset - 1U) : 0U)))
            : st.SetInput((ev.key == ShellKey::Up) ? st.runner.HistoryPrev()
                                                   : st.runner.HistoryNext());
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
    const bool liveMode =
        (shell.LiveContext() != nullptr &&
         (shell.LiveContext()->shell != nullptr || shell.LiveContext()->terminal != nullptr));
    if (tab == 2U || tab == 1U)
    {
        static constexpr std::array<std::string_view, 2U> kLU{"UART: Idle (115200 8N1)",
                                                              "No active serial stream."},
            kLS{"SSH: Disconnected", "Use VT100 Terminal to connect."};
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
        const std::size_t count = std::min<std::size_t>(st->logCount, 7U),
                          maxSc = (st->logCount > 7U) ? (st->logCount - 7U) : 0U,
                          start =
                              st->logCount - count - std::min<std::size_t>(st->scrollOffset, maxSc);
        for (std::size_t i = 0U; i < count; ++i)
        {
            sc.lineViews[outCount++] = st->log[start + i].view();
        }
    }
    if (tab != 2U)
    {
        const std::size_t shown = std::min<std::size_t>(st->inputLen, 30U);
        std::array<char, 54U> pbuf{};
        (void)sc.lines[0U].assign(foundation::BufferWriter{pbuf}
                                      .write(tab == 1U ? "ops@bridge:~$ " : "gbx$ ")
                                      .write({st->input.data() + (st->inputLen - shown), shown})
                                      .write("_")
                                      .view());
        sc.lineViews[outCount++] = sc.lines[0U].view();
    }
    auto& pn = b.Tree().Node(pane);
    pn.userData = sc.lineViews.data(), pn.i0 = static_cast<std::int32_t>(outCount), pn.i1 = 1;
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
        return SeedLocalShell(*shell.EmplaceActiveState<ShellViewState>());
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

void TickCoreView(DesktopShell&, std::uint64_t) noexcept {}
void BuildCoreViewNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const ActiveAppId app = shell.CurrentApp();
    (app == ActiveAppId::Shell)         ? BuildShellNodes(shell, b, body)
    : (app == ActiveAppId::FileManager) ? BuildFilesNodes(shell, b, body)
    : (app == ActiveAppId::Profiles)    ? BuildProfilesNodes(shell, b, body)
                                        : BuildFeedViewNodes(shell, b, body);
}

} // namespace gbx::apps::desktop_shell::views
