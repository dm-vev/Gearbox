#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>

#include "gbx/Applications/FileManager/FileBrowserModel.hpp"
#include "gbx/Applications/Shell/ShellCommandRunner.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

using api::graphics::Rgb565Canvas;
using api::user_interface::ThemePalette;
using api::user_interface::UiThemeMode;

struct ShellViewState
{
    shell::ShellCommandRunner runner{};
    std::array<foundation::StaticString<50U>, 12U> log{};
    std::size_t logCount{0U};
    std::array<char, 65U> input{};
    std::size_t inputLen{0U};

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
};

bool HandleSysBuiltin(DesktopShell& shell, ShellViewState& st, std::string_view cmd) noexcept
{
    if (cmd == "fastboot" || cmd == "recovery" || cmd == "poweroff")
    {
        const auto act = (cmd == "fastboot") ? SystemAction::RebootFastboot
                                             : (cmd == "recovery" ? SystemAction::RebootRecovery
                                                                  : SystemAction::PowerOff);
        st.PushLine("System action requested.");
        shell.RequestSystemAction(act);
        return true;
    }
    if (cmd == "theme" || cmd == "theme day" || cmd == "theme night")
    {
        (cmd == "theme day")
            ? shell.SetThemeMode(UiThemeMode::DaylightHighContrast)
            : (cmd == "theme night" ? shell.SetThemeMode(UiThemeMode::ObsidianNight)
                                    : shell.ToggleTheme());
        st.PushLine("Theme updated.");
        return true;
    }
    if (cmd == "lang" || cmd == "lang ru" || cmd == "lang en")
    {
        (cmd == "lang ru") ? shell.SetLocale(launcher::Locale::Russian)
                           : (cmd == "lang en" ? shell.SetLocale(launcher::Locale::English)
                                               : shell.ToggleLocale());
        st.PushLine("Locale updated.");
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
    res.has_value() ? st.PushMultiline({out.data(), res.value()}) : st.PushLine("Command error.");
}

void HandleShellKey(DesktopShell& shell, ShellViewState& st, const ShellInputEvent& ev,
                    std::uint64_t nowMs) noexcept
{
    if (ev.key == ShellKey::Back)
    {
        shell.ReturnHome();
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
        st.inputLen = std::min(h.size(), st.input.size() - 1U);
        std::copy_n(h.data(), st.inputLen, st.input.data());
        st.input[st.inputLen] = '\0';
    }
}

void RenderShell(const DesktopShell& shell, Rgb565Canvas& canvas) noexcept
{
    const auto* st = shell.ActiveStateAs<ShellViewState>();
    const ThemePalette& t = shell.Theme();
    if (st != nullptr)
    {
        for (std::size_t i = 0U; i < st->logCount; ++i)
        {
            DrawClippedText(canvas, MakeRect(6, 48 + static_cast<std::int32_t>(i) * 12, 308, 11),
                            st->log[i].view(), t.m_textPrimary);
        }
        DrawInputLine(canvas, {6, 194, 308U, 20U}, "$ ", {st->input.data(), st->inputLen}, t);
    }
    DrawSoftKeys(canvas, "Back:Home", "Enter:Run", "help/fastboot", t);
}

void RenderFiles(const DesktopShell& shell, Rgb565Canvas& canvas) noexcept
{
    const auto* fb = shell.ActiveStateAs<file_manager::FileBrowserModel>();
    const ThemePalette& t = shell.Theme();
    if (fb != nullptr)
    {
        DrawClippedText(canvas, {8, 48, 304U, 12U}, fb->CurrentPath(), t.m_accentLink);
        const std::size_t total = fb->VisibleCount();
        const std::size_t sel = std::min(shell.ActiveCursor(), total > 0U ? total - 1U : 0U);
        const std::size_t top = (sel >= 6U) ? (sel - 5U) : 0U;
        for (std::size_t row = 0U; row < 6U && (top + row) < total; ++row)
        {
            const auto* e = fb->VisibleEntryAt(top + row);
            if (e == nullptr)
            {
                continue;
            }
            std::array<char, 16U> meta{};
            foundation::BufferWriter mw{meta};
            (e->kind == file_manager::FileKind::Directory)
                ? mw.write("<DIR>")
                : (e->kind == file_manager::FileKind::Device
                       ? mw.write("<DEV>")
                       : mw.write_u64(e->sizeBytes).write("B"));
            DrawFocusRow(canvas, MakeRect(6, 64 + static_cast<std::int32_t>(row) * 24, 308, 22),
                         e->name.view(), mw.view(), (top + row) == sel, t);
        }
    }
    DrawSoftKeys(canvas, "Back:Up/Home", "Enter:Open", "Arrows:Nav", t);
}

void RenderProfiles(const DesktopShell& shell, Rgb565Canvas& canvas) noexcept
{
    const ThemePalette& t = shell.Theme();
    const auto active = shell.Profiles().ActiveProfile();
    for (std::size_t i = 0U; i < profiles::ProfileSwitcherModel::kProfileCount; ++i)
    {
        const auto id = static_cast<profiles::ProfileId>(i);
        const auto& pol = profiles::ProfileSwitcherModel::PolicyFor(id);
        const std::string_view badge =
            (id == active) ? "ACTIVE" : (pol.loraRxEnabled ? "RF ON" : "RF OFF");
        DrawFocusRow(canvas, MakeRect(8, 52 + static_cast<std::int32_t>(i) * 28, 304, 24),
                     shell.IsRussian() ? pol.nameRu : pol.nameEn, badge, i == shell.ActiveCursor(),
                     t);
    }
    DrawSoftKeys(canvas, "Back:Home", "Enter:Apply", "Arrows:Pick", t);
}

} // namespace

void InitCoreView(DesktopShell& shell, ActiveAppId appId, std::uint64_t nowMs) noexcept
{
    if (appId == ActiveAppId::Shell)
    {
        auto* st = shell.EmplaceActiveState<ShellViewState>();
        st->PushLine("Gearbox6 Shell v0.6 ready.");
        st->PushLine("Type 'help' or 'fastboot'.");
    }
    else if (appId == ActiveAppId::FileManager)
    {
        (void)shell.EmplaceActiveState<file_manager::FileBrowserModel>();
    }
    else if (appId == ActiveAppId::Profiles)
    {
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
        auto* st = shell.ActiveStateAs<ShellViewState>();
        if (st != nullptr)
        {
            HandleShellKey(shell, *st, ev, nowMs);
        }
    }
    else if (app == ActiveAppId::Profiles)
    {
        if (ev.key == ShellKey::Back)
        {
            shell.ReturnHome();
        }
        else if (ev.key == ShellKey::Enter)
        {
            shell.MutableProfiles().SetProfile(
                static_cast<profiles::ProfileId>(shell.ActiveCursor()));
        }
        else
        {
            StepCursor(shell, ev.key, profiles::ProfileSwitcherModel::kProfileCount);
        }
    }
    else if (app == ActiveAppId::FileManager)
    {
        auto* fb = shell.ActiveStateAs<file_manager::FileBrowserModel>();
        if (fb == nullptr)
        {
            return;
        }
        if (ev.key == ShellKey::Back)
        {
            if (fb->CurrentPath() == "/")
            {
                shell.ReturnHome();
            }
            else
            {
                (void)fb->NavigateUp();
                shell.SetActiveCursor(0U);
            }
        }
        else if (ev.key == ShellKey::Enter)
        {
            const auto* e = fb->VisibleEntryAt(shell.ActiveCursor());
            if (e != nullptr && e->kind == file_manager::FileKind::Directory)
            {
                (void)fb->NavigateTo(e->path.view());
                shell.SetActiveCursor(0U);
            }
        }
        else
        {
            StepCursor(shell, ev.key, fb->VisibleCount());
        }
    }
    else
    {
        HandleFeedInput(shell, ev, nowMs);
    }
}

void TickCoreView(DesktopShell&, std::uint64_t) noexcept {}

void RenderCoreView(const DesktopShell& shell, Rgb565Canvas& canvas) noexcept
{
    const ActiveAppId app = shell.CurrentApp();
    if (app == ActiveAppId::Shell)
    {
        RenderShell(shell, canvas);
    }
    else if (app == ActiveAppId::FileManager)
    {
        RenderFiles(shell, canvas);
    }
    else if (app == ActiveAppId::Profiles)
    {
        RenderProfiles(shell, canvas);
    }
    else
    {
        RenderFeedView(shell, canvas);
    }
}

} // namespace gbx::apps::desktop_shell::views
