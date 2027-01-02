/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications | Module: GbxApplications (DesktopShell)
 * File:   DesktopShell.cpp — Lifecycle, app navigation, Power Menu, and tick orchestration.
 */

#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

#include "DesktopShellStatus.hpp"
#include <algorithm>
#include <array>

#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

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
    if (ctx != m_liveCtx && m_activeApp == ActiveAppId::SecurityVault)
        ReturnHome();
    if (ctx != m_liveCtx)
    {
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
        static_cast<void>(m_liveCtx->launchGbxPackage(m_liveCtx->hostCtx, appId));
    }
    for (const auto& entry : views::kApps)
    {
        if (!entry.id.empty() && entry.id == appId)
        {
            OpenApp(entry.app, nowMs);
            m_activeSubTab = entry.subTab;
            return;
        }
    }
}
void DesktopShell::ReturnHome() noexcept
{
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
bool DesktopShell::NeedsContinuousTick() const noexcept
{
    return (m_viewMode == ShellViewMode::ActiveApp &&
            (m_activeApp == ActiveAppId::Emulators || m_activeApp == ActiveAppId::MediaPlayer ||
             m_activeApp == ActiveAppId::Clock || m_activeApp == ActiveAppId::SecurityVault)) ||
           (m_viewMode == ShellViewMode::LockScreen &&
            m_security.m_lock.m_lockoutUntilMs > m_lastNowMs) ||
           m_security.m_powerHeld;
}
bool DesktopShell::NeedsRender(std::uint64_t nowMs) const noexcept
{
    if ((m_liveCtx && m_liveCtx->commsDirty) || m_dirty || m_animator.IsAnimating() ||
        (nowMs / 60000ULL) != m_lastRenderedMinute)
    {
        return true;
    }
    const std::uint64_t intervalMs = (m_activeApp == ActiveAppId::SecurityVault) ? 1000ULL : 16ULL;
    return NeedsContinuousTick() && (nowMs - m_lastRealtimeRenderMs) >= intervalMs;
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
    if (m_batteryKnown && clamped == m_batteryPercent && charging == m_charging)
    {
        return;
    }
    m_batteryKnown = true;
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
    static_cast<void>(m_statusBar.m_localeBadge.assign(IsRussian() ? "RU" : "EN"));
    static_cast<void>(m_statusBar.m_profileLabel.assign(IsRussian() ? pol.nameRu : pol.nameEn));
}
void DesktopShell::HandleInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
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
        if (m_liveCtx && IsOobeActive() &&
            m_security.m_oobe.m_step == static_cast<std::uint8_t>(OobeStep::Pin) &&
            (ev.key == ShellKey::Enter || ev.key == ShellKey::Right || ev.key == ShellKey::Tab) &&
            m_security.m_oobe.m_pin.size() < 4U && !m_security.pins.configured)
            return;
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
