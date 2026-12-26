#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>

#include "gbx/Applications/Shell/ShellCommandRunner.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

using api::user_interface::UiThemeMode;

ViewScratch g_sharedScratch{};

constexpr std::array<std::string_view, 4U> kQuickCmds{"help", "status", "uname", "fastboot"};

struct ShellViewState
{
    shell::ShellCommandRunner runner{};
    std::array<foundation::StaticString<50U>, 12U> log{};
    std::size_t logCount{0U};
    std::array<char, 65U> input{};
    std::size_t inputLen{0U};
    std::uint8_t quickIdx{0U};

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
            if (seg.empty())
            {
                s = (nl == std::string_view::npos) ? text.size() : (nl + 1U);
                continue;
            }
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

bool HandleSysBuiltin(DesktopShell& shell, ShellViewState& st, std::string_view cmd) noexcept
{
    if (cmd == "fastboot" || cmd == "recovery" || cmd == "poweroff")
    {
        const auto act = (cmd == "fastboot") ? SystemAction::RebootFastboot
                                             : (cmd == "recovery" ? SystemAction::RebootRecovery
                                                                  : SystemAction::PowerOff);
        st.PushLine("> System action requested.");
        shell.RequestSystemAction(act);
        return true;
    }
    if (cmd == "theme" || cmd == "theme day" || cmd == "theme night")
    {
        (cmd == "theme day")
            ? shell.SetThemeMode(UiThemeMode::DaylightHighContrast)
            : (cmd == "theme night" ? shell.SetThemeMode(UiThemeMode::ObsidianNight)
                                    : shell.ToggleTheme());
        st.PushLine("- Theme updated.");
        return true;
    }
    if (cmd == "lang" || cmd == "lang ru" || cmd == "lang en")
    {
        (cmd == "lang ru") ? shell.SetLocale(launcher::Locale::Russian)
                           : (cmd == "lang en" ? shell.SetLocale(launcher::Locale::English)
                                               : shell.ToggleLocale());
        st.PushLine("- Locale updated.");
        return true;
    }
    if (cmd == "exit")
    {
        shell.ReturnHome();
        return true;
    }
    return false;
}

void ExecuteShellLine(DesktopShell& shell, ShellViewState& st, std::uint64_t nowMs) noexcept
{
    if (st.inputLen == 0U)
    {
        return;
    }
    const foundation::StaticString<64U> cmdBuf{std::string_view{st.input.data(), st.inputLen}};
    const std::string_view cmd = cmdBuf.view();
    st.input[0U] = '\0';
    st.inputLen = 0U;
    std::array<char, 72U> echo{};
    foundation::BufferWriter ew{echo};
    ew.write("$ ").write(cmd);
    st.PushLine(ew.view());
    if (HandleSysBuiltin(shell, st, cmd))
    {
        return;
    }
    if (cmd.starts_with("profile "))
    {
        const auto p = profiles::ProfileSwitcherModel::ParseProfileName(cmd.substr(8U));
        if (p.has_value())
        {
            shell.MutableProfiles().SetProfile(p.value());
        }
    }
    const auto& pol = shell.Profiles().ActivePolicy();
    st.runner.SetUptimeMs(nowMs);
    st.runner.SetActiveProfile(pol.nameEn);
    st.runner.SetActiveRadio(pol.loraRxEnabled ? "MeshCore" : "Off");
    std::array<char, 512U> out{};
    const auto res = st.runner.Execute(cmd, out);
    if (st.runner.ConsumeClearRequested())
    {
        st.logCount = 0U;
        return;
    }
    res.has_value() ? st.PushMultiline({out.data(), res.value()}) : st.PushLine("! Command error.");
}

void HandleShellKey(DesktopShell& shell, ShellViewState& st, const ShellInputEvent& ev,
                    std::uint64_t nowMs) noexcept
{
    if (ev.key == ShellKey::Back)
    {
        shell.ReturnHome();
        return;
    }
    if (ev.key == ShellKey::Tab)
    {
        st.quickIdx = static_cast<std::uint8_t>((st.quickIdx + 1U) % kQuickCmds.size());
        st.SetInput(kQuickCmds[st.quickIdx]);
        return;
    }
    if (EditLineInput(st.input.data(), st.input.size(), st.inputLen, ev))
    {
        return;
    }
    if (ev.key == ShellKey::Enter)
    {
        ExecuteShellLine(shell, st, nowMs);
    }
    else if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        const auto h = (ev.key == ShellKey::Up) ? st.runner.HistoryPrev() : st.runner.HistoryNext();
        st.SetInput(h);
    }
}

void BuildShellNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* st = shell.ActiveStateAs<ShellViewState>();
    const NodeId pane = b.AddNode(body, UiNodeKind::TerminalPane, 0, UiSizeMode::Fill);
    if (st == nullptr || pane == api::user_interface::tree::kInvalidNode)
    {
        return;
    }
    auto& sc = SharedScratch();
    const std::size_t count = std::min(st->logCount, sc.lineViews.size());
    const std::size_t start = st->logCount - count;
    for (std::size_t i = 0U; i < count; ++i)
    {
        sc.lineViews[i] = st->log[start + i].view();
    }
    auto& pn = b.Tree().Node(pane);
    pn.userData = sc.lineViews.data();
    pn.i0 = static_cast<std::int32_t>(count);
    pn.i1 = 1;

    AddActionStrip(b, body, {"help", "status", "uname", "fastboot"},
                   static_cast<std::int8_t>(st->quickIdx));

    const std::size_t shownLen = std::min<std::size_t>(st->inputLen, 44U);
    const std::size_t tailStart = st->inputLen - shownLen;
    std::array<char, 54U> pbuf{};
    foundation::BufferWriter pw{pbuf};
    pw.write("gbx$ ").write({st->input.data() + tailStart, shownLen}).write("_");
    (void)sc.lines[0U].assign(pw.view());
    const NodeId inp = b.AddNode(body, UiNodeKind::TextInput, 26, UiSizeMode::Fixed);
    b.SetTexts(inp, sc.lines[0U].view());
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
        st->PushLine("# Gearbox6 Shell v0.6 ready");
        st->PushLine("- Tab: quick cmds | Up/Dn: history");
    }
    else if (appId == ActiveAppId::FileManager)
    {
        InitFilesView(shell, nowMs);
    }
    else if (appId == ActiveAppId::Profiles)
    {
        shell.SetActiveSubTab(0U);
        shell.SetActiveCursor(static_cast<std::size_t>(shell.Profiles().ActiveProfile()));
    }
    else
    {
        InitFeedView(shell, appId, nowMs);
    }
}

void HandleCoreInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    const ActiveAppId app = shell.CurrentApp();
    if (app == ActiveAppId::Shell)
    {
        if (auto* st = shell.ActiveStateAs<ShellViewState>(); st != nullptr)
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
        HandleProfilesInput(shell, ev, nowMs);
    }
    else
    {
        HandleFeedInput(shell, ev, nowMs);
    }
}

void TickCoreView(DesktopShell&, std::uint64_t) noexcept {}

void BuildCoreViewNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const ActiveAppId app = shell.CurrentApp();
    if (app == ActiveAppId::Shell)
    {
        BuildShellNodes(shell, b, body);
    }
    else if (app == ActiveAppId::FileManager)
    {
        BuildFilesNodes(shell, b, body);
    }
    else if (app == ActiveAppId::Profiles)
    {
        BuildProfilesNodes(shell, b, body);
    }
    else
    {
        BuildFeedViewNodes(shell, b, body);
    }
}

} // namespace gbx::apps::desktop_shell::views
