/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellCoreViews.cpp
 * Shell command runner view, output scrollback, and core view dispatch.
 */
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>

#include "DesktopShellSeeds.hpp"
#include "gbx/Applications/Launcher/LauncherLiveBinding.hpp"
#include "gbx/Applications/Profiles/ProfileLiveBinding.hpp"
#include "gbx/Applications/Shell/ShellCommandRunner.hpp"
#include "gbx/Applications/Shell/ShellLiveBindings.hpp"
#include "gbx/Foundation/Format.hpp"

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
            (void)log[logCount++].assign(text);
            return;
        }
        std::copy(log.begin() + 1, log.end(), log.begin());
        (void)log.back().assign(text);
    }

    void PushMultiline(std::string_view text) noexcept
    {
        for (std::size_t s = 0U; s < text.size();)
        {
            const std::size_t nl = text.find('\n', s);
            const std::size_t end = (nl == std::string_view::npos) ? text.size() : nl;
            const std::string_view seg = text.substr(s, end - s);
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
        std::copy_n(text.data(), inputLen, input.data());
        input[inputLen] = '\0';
    }
};

void InitLiveShell(ShellViewState& st) noexcept
{
    st.logCount = 0U;
    st.PushLine("Gearbox6 Shell — type 'help'");
}

bool HandleSysBuiltin(DesktopShell& shell, ShellViewState& st, std::string_view cmd) noexcept
{
    const bool sysAct = (cmd == "fastboot" || cmd == "recovery" || cmd == "poweroff");
    if (sysAct)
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
        const std::uint8_t mode = (m == "msc") ? 1U : ((m == "cdc") ? 2U : 0U);
        return (void)shell.LiveContext()->setUsbMode(shell.LiveContext()->hostCtx, mode),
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
    foundation::BufferWriter ew{echo};
    ew.write(st.tab == 1U ? "ops@bridge:~$ " : "gbx$ ").write(cmd);
    st.PushLine(ew.view());
    if (HandleSysBuiltin(shell, st, cmd))
    {
        return;
    }
    if (cmd.starts_with("profile "))
    {
        if (const auto p = profiles::ProfileSwitcherModel::ParseProfileName(cmd.substr(8U));
            p.has_value())
        {
            shell.MutableProfiles().SetProfile(p.value());
            if (auto* ctx = shell.LiveContext(); ctx != nullptr && ctx->profiles != nullptr)
            {
                static_cast<void>(ctx->profiles->ApplyProfile(p.value()));
            }
        }
    }
    const auto& pol = shell.Profiles().ActivePolicy();
    st.runner.SetUptimeMs(nowMs);
    st.runner.SetActiveProfile(pol.nameEn);
    st.runner.SetActiveRadio(pol.loraRxEnabled ? "MeshCore" : "Off");
    std::array<char, 512U> out{};
    const auto res = (shell.LiveContext() != nullptr && shell.LiveContext()->shell != nullptr)
                         ? shell.LiveContext()->shell->ExecuteLive(cmd, out)
                         : st.runner.Execute(cmd, out);
    if (cmd == "clear" || st.runner.ConsumeClearRequested())
    {
        return static_cast<void>(st.logCount = 0U);
    }
    res.has_value() ? st.PushMultiline({out.data(), res.value()})
                    : st.PushLine("[ERR] Unknown cmd");
}

void ApplyShellPopupAction(DesktopShell& shell, ShellViewState& st) noexcept
{
    const std::uint8_t act = static_cast<std::uint8_t>(st.popupCursor % kShellOptions.size());
    st.popupOpen = false;
    (act == 0U)   ? static_cast<void>(st.tab = static_cast<std::uint8_t>((st.tab + 1U) % 3U))
    : (act == 1U) ? static_cast<void>((st.SetInput(""), st.PushLine("gbx$ ^C")))
    : (act == 2U) ? st.SetInput("")
    : (act == 4U) ? (shell.CycleE72Theme(), shell.NotifySettingsChanged())
    : (act == 5U) ? static_cast<void>(st.logCount = 0U)
    : (act == 6U) ? st.PushLine("[INF] Saved SD:/logs/shell.log")
                  : static_cast<void>(0);
}
void HandleShellKey(DesktopShell& shell, ShellViewState& st, const ShellInputEvent& ev,
                    std::uint64_t nowMs) noexcept
{
    if (st.popupOpen)
    {
        const std::size_t n = kShellOptions.size();
        (ev.key == ShellKey::Back || ev.key == ShellKey::Backspace || ev.key == ShellKey::Menu)
            ? static_cast<void>(st.popupOpen = false)
            : ((ev.key == ShellKey::Up || ev.key == ShellKey::Down)
                   ? static_cast<void>(
                         st.popupCursor = static_cast<std::uint8_t>(
                             (st.popupCursor + ((ev.key == ShellKey::Up) ? (n - 1U) : 1U)) % n))
                   : ((ev.key == ShellKey::Enter) ? ApplyShellPopupAction(shell, st)
                                                  : static_cast<void>(0)));
        return;
    }
    const bool isBack =
        (ev.key == ShellKey::Back) || (ev.key == ShellKey::Backspace && st.inputLen == 0U);
    if (ev.key == ShellKey::Menu || isBack || ev.key == ShellKey::Tab)
    {
        (ev.key == ShellKey::Menu)
            ? static_cast<void>((st.popupOpen = true, st.popupCursor = 0U))
            : (isBack ? shell.ReturnHome()
                      : static_cast<void>(st.tab = static_cast<std::uint8_t>((st.tab + 1U) % 3U)));
        return;
    }
    if (!EditLineInput(st.input.data(), st.input.size(), st.inputLen, ev))
    {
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
    const bool isLive = (shell.LiveContext() != nullptr && shell.LiveContext()->shell != nullptr);
    if (tab == 2U)
    {
        if (isLive)
            sc.lineViews[outCount++] = "USB-CDC / UART0 live",
            sc.lineViews[outCount++] = "Open VT100 Terminal app for serial I/O.";
        else
            for (const auto line : kUartSeedLines) sc.lineViews[outCount++] = line;
    }
    else
    {
        if (tab == 1U)
        {
            if (isLive)
                sc.lineViews[outCount++] = "SSH client runs in VT100 Terminal app.",
                sc.lineViews[outCount++] = "Open Ctrl. panel -> Terminal -> SSH.";
            else
                for (const auto line : kSshSeedLines) sc.lineViews[outCount++] = line;
        }
        else
        {
            const std::size_t count = std::min<std::size_t>(st->logCount, 7U);
            const std::size_t maxSc = (st->logCount > 7U) ? (st->logCount - 7U) : 0U;
            const std::size_t off = std::min<std::size_t>(st->scrollOffset, maxSc);
            const std::size_t start = st->logCount - count - off;
            for (std::size_t i = 0U; i < count; ++i)
                sc.lineViews[outCount++] = st->log[start + i].view();
        }
        const std::size_t shown = std::min<std::size_t>(st->inputLen, 30U);
        std::array<char, 54U> pbuf{};
        foundation::BufferWriter pw{pbuf};
        pw.write(tab == 1U ? "ops@bridge:~$ " : "gbx$ ")
            .write({st->input.data() + (st->inputLen - shown), shown})
            .write("_");
        (void)sc.lines[0U].assign(pw.view());
        sc.lineViews[outCount++] = sc.lines[0U].view();
    }
    auto& pn = b.Tree().Node(pane);
    pn.userData = sc.lineViews.data();
    pn.i0 = static_cast<std::int32_t>(outCount);
    pn.i1 = 1;
    if (st->popupOpen)
    {
        AddPopupOverlay(b, body, kShellOptions, st->popupCursor, 4, 160);
    }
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
        auto* st = shell.EmplaceActiveState<ShellViewState>();
        if (shell.LiveContext() && shell.LiveContext()->shell)
            return InitLiveShell(*st);
        for (const std::string_view line : {"gbx$ uname -a", "Gearbox6 Host Simulator"})
            st->PushLine(line);
        return;
    }
    if (appId == ActiveAppId::FileManager)
    {
        return InitFilesView(shell, nowMs);
    }
    if (appId != ActiveAppId::Profiles)
    {
        return InitFeedView(shell, appId, nowMs);
    }
    if (auto* ctx = shell.LiveContext(); ctx && ctx->launcher)
    {
        (void)ctx->launcher->SyncPackages();
    }
    shell.SetActiveSubTab(0U),
        shell.SetActiveCursor(static_cast<std::size_t>(shell.Profiles().ActiveProfile()));
}
void HandleCoreInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    const ActiveAppId app = shell.CurrentApp();
    if (app == ActiveAppId::Shell)
    {
        if (auto* st = shell.ActiveStateAs<ShellViewState>())
        {
            HandleShellKey(shell, *st, ev, nowMs);
        }
    }
    else if (app == ActiveAppId::FileManager)
    {
        HandleFilesInput(shell, ev, nowMs);
    }
    else if (app == ActiveAppId::Profiles)
    {
        const auto prev = shell.ActiveProfile();
        HandleProfilesInput(shell, ev, nowMs);
        if (auto* ctx = shell.LiveContext(); ctx && ctx->profiles && shell.ActiveProfile() != prev)
        {
            (void)ctx->profiles->ApplyProfile(shell.ActiveProfile());
        }
    }
    else
    {
        HandleFeedInput(shell, ev, nowMs);
    }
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
