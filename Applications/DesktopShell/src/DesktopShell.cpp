// Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
// Layer: Applications. Desktop shell lifecycle and tick scheduling.
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "DesktopShellEmulatorSession.hpp"
#include "DesktopShellGameSession.hpp"
#include "DesktopShellStatus.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Applications/Shell/ShellLiveBindings.hpp"
#include <algorithm>
#include <array>

namespace gbx::apps::desktop_shell
{
static_assert(sizeof(ShellPowerTelemetry) == 12U, "ShellPowerTelemetry must be exact 12 bytes");
DesktopShell::DesktopShell() noexcept
    : m_theme(ThemePalette::ObsidianNight())
{
    BindLiveContext(nullptr);
}
void DesktopShell::BindLiveContext(DesktopShellLiveContext* ctx) noexcept
{
    const bool changed = ctx != m_liveCtx;
    if (changed)
    {
        if (m_activeApp == ActiveAppId::Terminal || m_activeApp == ActiveAppId::Shell ||
            m_activeApp == ActiveAppId::Emulators || m_activeApp == ActiveAppId::NativeGames ||
            m_activeApp == ActiveAppId::Roguelike || m_activeApp == ActiveAppId::SecurityVault)
            ReturnHome();
        ScrubClipboard();
        m_security = {};
    }
    m_liveCtx = ctx;
    if (!ctx)
    {
        (void)m_security.m_lock.m_unlockPin.assign("1234");
        (void)m_security.m_lock.m_panicPin.assign("9119");
        (void)m_security.m_oobe.m_pin.assign("1234");
    }
    if (changed && m_activeApp == ActiveAppId::PocketPim)
    {
        views::InitPimView(*this, m_lastNowMs);
    }
    m_agenda = {};
    m_indicators = {};
    indicators::ResetTasks(*this, m_recentApps);
    SyncStatusBar(m_lastNowMs);
    MarkDirty();
}
DesktopShell::~DesktopShell() noexcept
{
    if (m_security.localExpiryMs)
        ScrubClipboard();
    views::FlushGameSession(*this);
    views::CloseLiveEmulator(*this);
    DestroyActiveState();
}

std::string_view DesktopShell::ActiveTitle() const noexcept
{
    switch (m_viewMode)
    {
    case ShellViewMode::LockScreen:
        return Tr("Locked", "Заблокировано");
    case ShellViewMode::OobeWizard:
        return Tr("Setup", "Настройка");
    case ShellViewMode::HomeGrid:
        return (m_profiles.ActiveProfile() == profiles::ProfileId::Airplane)
                   ? Tr("Offline", "Автоном.")
                   : m_statusBar.m_profileLabel.view();
    case ShellViewMode::MainMenu:
        return (m_activeFolder == e72_ui::E72FolderId::Office)
                   ? Tr("Office", "Офис")
                   : ((m_activeFolder == e72_ui::E72FolderId::Media)
                          ? Tr("Media", "Медиа")
                          : ((m_activeFolder == e72_ui::E72FolderId::Games)
                                 ? Tr("Applications", "Приложения")
                                 : ((m_activeFolder == e72_ui::E72FolderId::ControlPanel)
                                        ? Tr("Ctrl. panel", "Пан. упр.")
                                        : Tr("Menu", "Меню"))));
    case ShellViewMode::TaskSwitcher:
        return Tr("Menu", "Меню");
    case ShellViewMode::UniversalSearch:
        return Tr("Search", "Поиск");
    default:
        break;
    }
    if (m_activeApp == ActiveAppId::TelegramCommunicator ||
        m_activeApp == ActiveAppId::MeshCommunicator)
    {
        return (m_activeApp == ActiveAppId::TelegramCommunicator) ? Tr("Telegram", "Телеграм")
                                                                  : Tr("LoRa Mesh", "LoRa Mesh");
    }
    std::string_view fallback = Tr("App", "Прилож.");
    for (const auto& entry : views::kApps)
    {
        if (entry.app == m_activeApp)
        {
            const std::string_view name = IsRussian() ? entry.ru : entry.en;
            if (entry.subTab == m_activeSubTab)
            {
                return name;
            }
            fallback = name;
        }
    }
    return fallback;
}

void DesktopShell::OpenApp(ActiveAppId appId, std::uint64_t nowMs) noexcept
{
    if (appId == ActiveAppId::None)
    {
        return;
    }
    m_modalKind = MenuModalKind::None;
    if (!m_liveCtx)
    {
        indicators::RecordRecentApp(m_recentApps, appId);
    }
    views::FlushGameSession(*this);
    views::CloseLiveEmulator(*this);
    DestroyActiveState();
    m_security.lastActivityMs = nowMs;
    m_activeApp = appId;
    m_activeCursor = 0U;
    m_activeSubTab = 0U;
    m_activeEmulatorCore = 0U;
    m_activeDetailOpen = false;
    m_lastTickMs = nowMs;
    m_lastNowMs = (nowMs >= m_lastNowMs) ? nowMs : m_lastNowMs;
    m_viewMode = ShellViewMode::ActiveApp;
    views::IsCoreApp(appId) ? views::InitCoreView(*this, appId, nowMs)
                            : views::InitPocketView(*this, appId, nowMs);
    MarkDirty();
    SyncStatusBar(nowMs);
}
void DesktopShell::OpenCatalogApp(std::string_view appId, std::uint64_t nowMs) noexcept
{
    if (!appId.empty() && m_liveCtx != nullptr && m_liveCtx->launchGbxPackage != nullptr)
    {
        if (m_liveCtx->launchGbxPackage(m_liveCtx->hostCtx, appId))
            return;
    }
    for (const auto& entry : views::kApps)
    {
        if (!entry.id.empty() && entry.id == appId)
        {
            OpenApp(entry.app, nowMs);
            if (entry.app != ActiveAppId::Emulators)
                m_activeSubTab = entry.subTab;
            return;
        }
    }
}
void DesktopShell::ReturnHome() noexcept
{
    views::FlushGameSession(*this);
    views::CloseLiveEmulator(*this);
    DestroyActiveState();
    m_activeApp = ActiveAppId::None;
    m_agenda = {};
    m_modalKind = MenuModalKind::None;
    m_activeFolder = e72_ui::E72FolderId::Root;
    m_viewMode = ShellViewMode::HomeGrid;
    m_activeDetailOpen = false;
    MarkDirty();
    SyncStatusBar(m_lastNowMs);
}
bool DesktopShell::NeedsGpsFix() const noexcept
{
    return m_viewMode == ShellViewMode::ActiveApp && m_activeApp == ActiveAppId::OfflineMaps;
}

void DesktopShell::SetLiveWallClock(const LiveWallClockSnapshot& c) noexcept
{
    const bool hmChg = (m_liveClock.synced != c.synced) || (m_liveClock.hour != c.hour) ||
                       (m_liveClock.minute != c.minute);
    const bool dateChg = (m_liveClock.year != c.year) || (m_liveClock.month != c.month) ||
                         (m_liveClock.day != c.day) || (m_liveClock.weekday != c.weekday);
    const bool secChg = (m_viewMode == ShellViewMode::ActiveApp) &&
                        (m_activeApp == ActiveAppId::Clock) && (m_liveClock.second != c.second);
    m_liveClock = c;
    if (!hmChg && !dateChg && !secChg)
    {
        return;
    }
    if (dateChg || secChg || m_viewMode == ShellViewMode::HomeGrid)
    {
        MarkDirty();
        return;
    }
    MarkDirtyRect({0, 0, kDisplayWidth, 24U});
    MarkDirtyRect({0, 214, kDisplayWidth, 26U});
}

void DesktopShell::SetBatteryState(std::uint8_t percent, bool charging) noexcept
{
    const std::uint8_t clamped = (percent <= 100U) ? percent : 100U;
    const bool firstLiveSample = m_liveCtx && !m_batteryKnown;
    m_batteryKnown = true;
    if (!firstLiveSample && clamped == m_batteryPercent && charging == m_charging)
    {
        m_batteryKnown = true;
        return;
    }
    m_batteryPercent = clamped;
    m_charging = charging;
    SyncStatusBar(m_lastNowMs);
    (m_viewMode == ShellViewMode::ActiveApp && m_activeApp == ActiveAppId::Profiles)
        ? MarkDirty()
        : MarkDirtyRect({0, 0, kDisplayWidth, 24U});
}

void DesktopShell::SetPowerTelemetry(const ShellPowerTelemetry& telemetry) noexcept
{
    if (telemetry != m_powerTelemetry)
    {
        m_powerTelemetry = telemetry;
        MarkDirty();
    }
}

void DesktopShell::SyncStatusBar(std::uint64_t nowMs) noexcept
{
    const auto& pol = m_profiles.ActivePolicy();
    if (m_liveCtx)
    {
        indicators::SyncLive(*this, m_statusBar, m_indicators, m_recentApps, nowMs);
        if (m_recentApps[m_taskCursor] == ActiveAppId::None)
        {
            m_taskCursor = 0;
        }
    }
    else
    {
        indicators::DemoStatus(*this, m_statusBar);
    }
    const auto minutes = m_liveCtx ? 0ULL : nowMs / 60000ULL + (18ULL * 60ULL + 3ULL);
    m_statusBar.m_hour =
        m_liveClock.synced ? m_liveClock.hour : static_cast<std::uint8_t>(minutes / 60 % 24);
    m_statusBar.m_minute =
        m_liveClock.synced ? m_liveClock.minute : static_cast<std::uint8_t>(minutes % 60);
    m_statusBar.m_batteryPercent = m_liveCtx && !m_batteryKnown ? 0U : m_batteryPercent;
    m_statusBar.m_charging = m_charging;
    m_statusBar.m_lowWarning = (!m_charging && m_batteryPercent <= 15U);
    const bool russian = m_inputLanguage ? m_inputLanguage == 'R' : IsRussian();
    static_cast<void>(m_statusBar.m_localeBadge.assign(russian ? "RU" : "EN"));
    static_cast<void>(m_statusBar.m_profileLabel.assign(IsRussian() ? pol.nameRu : pol.nameEn));
}
void DesktopShell::SaveRadioRegion(std::uint8_t region) noexcept
{
    m_security.m_oobe.m_loraRegion = static_cast<LoraRegionId>(region);
    NotifySettingsChanged();
}

void DesktopShell::SetInputLayout(bool russian) noexcept
{
    m_inputLanguage = russian ? 'R' : 'E';
    SyncStatusBar(m_lastNowMs);
    MarkDirty();
}

void DesktopShell::HandleInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    if (!m_touch.scrolling && m_touch.router.IsCoasting())
        m_touch.router.Reset();
    m_lastNowMs = nowMs;
    TickSecurity(nowMs, ev.pressed && ev.key != ShellKey::None);
    if (ev.key == ShellKey::Power)
    {
        if (ev.pressed)
        {
            m_security.m_powerHeld = true;
            m_security.m_powerMenuOpenedOnHold = false;
            m_security.m_powerDownMs = nowMs;
        }
        else if (m_security.m_powerHeld)
        {
            m_security.m_powerHeld = false;
            if (!m_security.m_powerMenuOpenedOnHold && m_viewMode != ShellViewMode::LockScreen)
            {
                LockScreen(nowMs);
            }
        }
        return;
    }
    if (!ev.pressed || ev.key == ShellKey::None)
    {
        return;
    }
    if (m_modalKind == MenuModalKind::PowerMenu)
    {
        HandlePowerMenuInput(ev, nowMs);
    }
    else if (m_modalKind != MenuModalKind::None)
    {
        HandleModalInput(ev, nowMs);
    }
    else if (m_viewMode == ShellViewMode::LockScreen || m_viewMode == ShellViewMode::OobeWizard)
    {
        (m_viewMode == ShellViewMode::LockScreen) ? HandleLockScreenInput(ev, nowMs)
                                                  : HandleOobeInput(ev, nowMs);
    }
    else if (m_viewMode == ShellViewMode::ActiveApp)
    {
        views::IsCoreApp(m_activeApp) ? views::HandleCoreInput(*this, ev, nowMs)
                                      : views::HandlePocketInput(*this, ev, nowMs);
    }
    else
    {
        (m_viewMode == ShellViewMode::HomeGrid)
            ? HandleHomeInput(ev, nowMs)
            : ((m_viewMode == ShellViewMode::MainMenu)
                   ? HandleMenuInput(ev, nowMs)
                   : ((m_viewMode == ShellViewMode::TaskSwitcher) ? HandleTaskInput(ev, nowMs)
                                                                  : HandleSearchInput(ev, nowMs)));
    }
    MarkDirty();
    SyncStatusBar(nowMs);
}
void DesktopShell::Tick(std::uint64_t nowMs) noexcept
{
    m_lastNowMs = nowMs;
    TickSecurity(nowMs, false);
    const bool wasAnimating = m_animator.IsAnimating();
    m_animator.Tick(nowMs);
    if (wasAnimating && !m_animator.IsAnimating())
    {
        MarkDirty();
    }
    StepTouchGestures(nowMs);
    if (m_security.m_powerHeld && !m_security.m_powerMenuOpenedOnHold &&
        nowMs >= m_security.m_powerDownMs &&
        (nowMs - m_security.m_powerDownMs) >= kPowerLongPressMs)
    {
        m_security.m_powerMenuOpenedOnHold = true;
        OpenPowerMenu(nowMs);
    }
    static_cast<void>(m_profiles.Tick(nowMs));
    if (m_activeApp == ActiveAppId::SecurityVault && m_viewMode != ShellViewMode::ActiveApp)
        views::TickVaultView(*this, nowMs);
    if (m_viewMode == ShellViewMode::ActiveApp)
    {
        views::IsCoreApp(m_activeApp) ? views::TickCoreView(*this, nowMs)
                                      : views::TickPocketView(*this, nowMs);
    }
    SyncStatusBar(nowMs);
}

} // namespace gbx::apps::desktop_shell
