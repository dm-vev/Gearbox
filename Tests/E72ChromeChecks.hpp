// E72 system chrome checks in TestDesktopShell's test namespace.
#pragma once

namespace chrome_checks
{
using namespace gbx::api::user_interface::tree;
using namespace gbx::api::input;

const UiNode* FindNode(UiNodeKind kind, std::size_t index = 0) noexcept
{
    const auto& tree = DesktopShell::LastUiTree();
    for (NodeId id = 0; id < tree.NodeCount(); ++id)
    {
        const auto& node = tree.Node(id);
        if (node.kind == kind && index-- == 0)
            return &node;
    }
    return nullptr;
}

void Contact(TouchPhase phase, std::int16_t x, std::int16_t y, std::uint64_t ms) noexcept
{
    const auto time = gbx::foundation::MonotonicTime{ms * 1'000'000ULL};
    (void)g_shell.HandleTouch(TouchEvent::single(0U, phase, {x, y}, time));
}

void Tap(std::int16_t x, std::int16_t y, std::uint64_t ms) noexcept
{
    Contact(TouchPhase::Began, x, y, ms);
    Contact(TouchPhase::Ended, x, y, ms + 10);
}

bool CheckPowerRows(DesktopShell::E72ThemeId theme, Locale locale) noexcept
{
    using gbx::api::power::WakeSource;
    gbx::apps::desktop_shell::DesktopShellLiveContext live{};
    // Binding a live context resets recent apps. Keep the switcher fixture intact.
    DesktopShell shell;
    shell.BindLiveContext(&live);
    shell.SetThemeEffectsEnabled(false);
    shell.SetE72Theme(theme);
    shell.SetLocale(locale);
    shell.OpenApp(ActiveAppId::Profiles, 90000);
    shell.HandleInput({ShellKey::Tab, 0, true}, 90001);
    shell.HandleInput({ShellKey::Tab, 0, true}, 90002);
    shell.Render(g_fb);
    const auto& tree = DesktopShell::LastUiTree();
    const auto* missing = FindNode(UiNodeKind::InfoRow, 7);
    const bool unknown =
        Expect(missing && tree.TextOf(missing->text0) == shell.Tr("Battery", "Батарея") &&
                   tree.TextOf(missing->text1) == shell.Tr("Unavailable", "Нет данных") &&
                   !FindNode(UiNodeKind::InfoRow, 9),
               "Unknown battery and no wake use the localized System layout");
    gbx::apps::desktop_shell::ShellPowerTelemetry power{};
    power.batteryMv = 3450;
    power.powerTier = 5U;
    power.wakeReason = static_cast<std::uint8_t>(WakeSource::PhysicalKeyboard);
    shell.SetPowerTelemetry(power);
    shell.SetBatteryState(5, false, true, true, true);
    shell.Render(g_fb);
    const auto* cpu = FindNode(UiNodeKind::InfoRow, 6);
    const auto* battery = FindNode(UiNodeKind::InfoRow, 7);
    const auto* wake = FindNode(UiNodeKind::InfoRow, 9);
    const auto* bar = FindNode(UiNodeKind::SoftKeyBar);
    const bool visible =
        Expect(cpu && tree.TextOf(cpu->text1).ends_with("Standby") && battery &&
                   tree.TextOf(battery->text1).starts_with("3450 mV · 5%") && wake &&
                   tree.TextOf(wake->text0) == shell.Tr("Last wake", "Пробуждение") &&
                   tree.TextOf(wake->text1) == "PhysicalKeyboard" && bar && wake->h >= 14 &&
                   wake->y + wake->h <= bar->y,
               "Standby, live battery and wake fit above the soft keys");
    return unknown && visible;
}

bool CheckSettings() noexcept
{
    const auto& tree = DesktopShell::LastUiTree();
    g_shell.MutableProfiles().SetProfile(ProfileId::Eco);
    g_shell.OpenApp(ActiveAppId::Profiles, 90000);
    g_shell.Render(g_fb);
    const auto* meeting = FindNode(UiNodeKind::ListRow, 2);
    const auto label = g_shell.Tr("Meeting", "Совещание");
    if (!Expect(meeting && (meeting->flags & kFlagSelected) && tree.TextOf(meeting->text0) == label,
                "Profile selection follows display order"))
        return false;
    PressKey(ShellKey::Tab, 0, 90001);
    g_shell.Render(g_fb);
    const auto* profile = FindNode(UiNodeKind::SettingRow);
    if (!Expect(profile && tree.TextOf(profile->text1) == label,
                "Control and Profiles show the same active profile"))
        return false;
    PressKey(ShellKey::Up, 0, 90002);
    g_shell.Render(g_fb);
    const auto* last = FindNode(UiNodeKind::SettingRow, 2);
    const auto* scroll = FindNode(UiNodeKind::Scrollbar);
    if (!Expect(last && last->h >= 54 && last->y + last->h <= 216 &&
                    (last->flags & kFlagSelected) && !FindNode(UiNodeKind::SettingRow, 3) &&
                    scroll && scroll->i0 == 3 && scroll->i1 == 4 && scroll->i2 == 1,
                "Control scrolls three readable settings"))
        return false;
    PressKey(ShellKey::Tab, 0, 90003);
    g_shell.Render(g_fb);
    const auto* usage = FindNode(UiNodeKind::InfoRow);
    if (!Expect(usage && tree.TextOf(usage->text1) == g_shell.Tr("Unavailable", "Нет данных"),
                "System shows a localized fallback for missing readings"))
        return false;
    PressKey(ShellKey::Tab, 0, 90004);
    g_shell.Render(g_fb);
    const auto* fastboot = FindNode(UiNodeKind::ListRow, 1);
    return Expect(fastboot && fastboot->y + fastboot->h <= 216, "Boot actions fit above soft keys");
}

bool CheckSwitcher() noexcept
{
    g_shell.OpenApp(ActiveAppId::Clock, 90010);
    g_shell.ReturnHome();
    PressKey(ShellKey::Back, 0, 90011);
    g_shell.Render(g_fb);
    const auto* tasks = FindNode(UiNodeKind::TaskCarousel);
    if (!Expect(tasks && tasks->i0 >= 2, "Recent tasks available"))
        return false;
    Tap(120, 75, 90020);
    Tap(92, 115, 90040);
    if (!Expect(g_shell.ViewMode() == ShellViewMode::TaskSwitcher,
                "Switcher title and gap between cards do not open an app"))
        return false;
    Tap(120, 115, 90060);
    return Expect(g_shell.ViewMode() == ShellViewMode::ActiveApp &&
                      g_shell.CurrentApp() == ActiveAppId::Profiles,
                  "Touch opens the second card instead of the highlighted first card");
}

bool CheckDialogs() noexcept
{
    const auto& tree = DesktopShell::LastUiTree();
    g_shell.ReturnHome();
    g_shell.SetPocketGuardEnabled(true);
    g_shell.LockScreen(90100);
    g_shell.Render(g_fb);
    const auto* hint = FindNode(UiNodeKind::Label, 1);
    if (!Expect(hint && tree.TextOf(hint->text0).find(g_shell.Tr("Swipe", "Свайп")) !=
                            std::string_view::npos,
                "Pocket Guard instruction survives UTF-8 formatting"))
        return false;
    using gbx::apps::desktop_shell::MenuModalKind;
    Contact(TouchPhase::Began, 24, 230, 90110);
    g_shell.OpenPowerMenu(90120);
    g_shell.Render(g_fb);
    Contact(TouchPhase::Ended, 24, 230, 90130);
    if (!Expect(g_actionCount == 0 && g_shell.ActiveModal() == MenuModalKind::PowerMenu,
                "A press that started before the power menu cannot confirm an action"))
        return false;
    Tap(290, 230, 90140);
    if (!Expect(g_actionCount == 0 && g_shell.ActiveModal() == MenuModalKind::None &&
                    g_shell.IsLocked() && g_shell.Security().m_lock.m_pocketGuardArmed,
                "Cancel dismisses the power menu and leaves Pocket Guard armed"))
        return false;
    g_shell.SetPocketGuardEnabled(false);
    g_shell.LockScreen(90200);
    for (int i = 0; i < 8; ++i)
        PressKey(ShellKey::Char, '1', 90201 + i);
    g_shell.Render(g_fb);
    const auto* mask = FindNode(UiNodeKind::Label, 1);
    if (!Expect(mask && tree.TextOf(mask->text0) == "* * * * * * * * " &&
                    FindNode(UiNodeKind::ListRow, 11),
                "All eight masked positions and twelve keys"))
        return false;
    g_shell.OpenPowerMenu(90220);
    g_shell.Render(g_fb);
    Tap(290, 230, 90230);
    if (!Expect(g_actionCount == 0 && g_shell.ViewMode() == ShellViewMode::LockScreen &&
                    !g_shell.Security().m_lock.m_enteredPin.empty() &&
                    g_shell.ActiveModal() == MenuModalKind::None,
                "Cancel closes only the power menu over a locked keypad"))
        return false;
    g_shell.ReturnHome();
    g_shell.OpenPowerMenu(90300);
    g_shell.Render(g_fb);
    g_shell.HandleTouchGesture({TouchGestureKind::Tap, 24, 230, 24, 230, 0, 0}, 90301);
    return Expect(g_actionCount == 1 && g_lastAction == SystemAction::EnterSleep,
                  "Select confirms the current power item");
}

bool CheckPolicy() noexcept
{
    const auto& tree = DesktopShell::LastUiTree();
    if (!Expect(g_shell.SetSecurityPolicy({}), "Reset demo policy"))
        return false;
    g_shell.OpenApp(ActiveAppId::SecurityVault, 90400);
    PressKey(ShellKey::Tab, 0, 90401);
    PressKey(ShellKey::Tab, 0, 90402);
    PressKey(ShellKey::Enter, 0, 90403);
    g_shell.Render(g_fb);
    const auto* autoLock = FindNode(UiNodeKind::SettingRow);
    const auto* wipe = FindNode(UiNodeKind::SettingRow, 2);
    const auto* notice = FindNode(UiNodeKind::Label);
    if (!Expect(autoLock && g_shell.Security().policy.lockMinutes == 2 &&
                    tree.TextOf(autoLock->text1) == g_shell.Tr("2 minutes", "2 минуты") && wipe &&
                    notice && wipe->y + wipe->h <= notice->y && notice->y + notice->h <= 216 &&
                    tree.TextOf(notice->text0) == g_shell.Tr("Policy saved", "Политика сохранена"),
                "Updated policy value and save feedback fit above the soft keys"))
        return false;
    PressKey(ShellKey::Up, 0, 90404);
    g_shell.Render(g_fb);
    const auto* pin = FindNode(UiNodeKind::SettingRow, 1);
    const auto* lock = FindNode(UiNodeKind::SettingRow, 2);
    const auto* scroll = FindNode(UiNodeKind::Scrollbar);
    if (!Expect(scroll && scroll->i0 == 3 && scroll->i1 == 5 && scroll->i2 == 2 && pin &&
                    tree.TextOf(pin->text0) ==
                        g_shell.Tr("Change master PIN", "Сменить мастер-PIN") &&
                    lock && (lock->flags & kFlagSelected) &&
                    tree.TextOf(lock->text0) == g_shell.Tr("Lock vault", "Заблокировать"),
                "Five policy actions include distinct PIN change and lock rows"))
        return false;
    Tap(160, 185, 90405);
    g_shell.Render(g_fb);
    return Expect(FindNode(UiNodeKind::TextInput) && !FindNode(UiNodeKind::SettingRow),
                  "Tapping the scrolled lock action opens the vault unlock dialog");
}

bool CheckSetup() noexcept
{
    const auto& tree = DesktopShell::LastUiTree();
    g_shell.ReturnHome();
    g_shell.StartOobe(90500);
    PressKey(ShellKey::Enter, 0, 90501);
    PressKey(ShellKey::Enter, 0, 90502);
    PressKey(ShellKey::Enter, 0, 90503);
    PressKey(ShellKey::Up, 0, 90504);
    g_shell.Render(g_fb);
    const auto* first = FindNode(UiNodeKind::ListRow);
    const auto* last = FindNode(UiNodeKind::ListRow, 4);
    const auto* scroll = FindNode(UiNodeKind::Scrollbar);
    const auto* step = FindNode(UiNodeKind::ProgressBar);
    return Expect(
        first && last && scroll && step && scroll->i0 == 5 && scroll->i1 == 6 && scroll->i2 == 1 &&
            scroll->y == first->y && scroll->y + scroll->h == last->y + last->h &&
            last->x + last->w <= scroll->x && last->y + last->h <= 216 &&
            (last->flags & kFlagSelected) &&
            tree.TextOf(step->text0) == g_shell.Tr("Time zone 4/6", "Часовой пояс 4/6") &&
            tree.TextOf(last->text0) == g_shell.Tr("UTC+0 Universal", "UTC+0 Всемирное время"),
        "Setup scrolls to the last time zone with a full localized title");
}
} // namespace chrome_checks

bool TestSystemChrome() noexcept
{
    using Theme = DesktopShell::E72ThemeId;
    for (auto theme : {Theme::ZodiumGraphite, Theme::TopazBrown, Theme::SilverWhite})
    {
        for (auto locale : {Locale::English, Locale::Russian})
        {
            ResetShell();
            g_shell.SetThemeEffectsEnabled(false);
            g_shell.SetE72Theme(theme);
            g_shell.SetLocale(locale);
            if (!chrome_checks::CheckPowerRows(theme, locale) || !chrome_checks::CheckSettings() ||
                !chrome_checks::CheckSwitcher() || !chrome_checks::CheckDialogs() ||
                !chrome_checks::CheckPolicy() || !chrome_checks::CheckSetup())
                return false;
        }
    }
    return true;
}
