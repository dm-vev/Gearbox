/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications | Module: GbxApplications (DesktopShell)
 * File:   DesktopShell.cpp — Lifecycle, app navigation, Power Menu, and tick orchestration.
 */

#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

#include <algorithm>
#include <array>

#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

namespace gbx::apps::desktop_shell
{
static_assert(sizeof(ShellPowerTelemetry) == 12U, "ShellPowerTelemetry must be exact 12 bytes");
DesktopShell::DesktopShell() noexcept
    : m_theme(ThemePalette::ObsidianNight())
{
    static_cast<void>(m_launcher.SetUnreadCount("gbx.mesh", 0U));
    static_cast<void>(m_launcher.SetUnreadCount("gbx.telegram", 3U));
    static_cast<void>(m_launcher.SetUnreadCount("gbx.mail", 2U));
    SyncStatusBar(0ULL);
}
DesktopShell::~DesktopShell() noexcept
{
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

void DesktopShell::RecordRecentApp(ActiveAppId appId) noexcept
{
    std::array<ActiveAppId, 4U> next{appId, m_recentApps[0], m_recentApps[1], m_recentApps[2]};
    std::size_t out = 1U;
    for (const ActiveAppId prev : m_recentApps)
    {
        if (prev != appId && out < 4U)
        {
            next[out++] = prev;
        }
    }
    m_recentApps = next;
}

void DesktopShell::OpenApp(ActiveAppId appId, std::uint64_t nowMs) noexcept
{
    if (appId == ActiveAppId::None)
    {
        return;
    }
    m_modalKind = MenuModalKind::None;
    RecordRecentApp(appId);
    DestroyActiveState();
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
    if (clamped == m_batteryPercent && charging == m_charging)
    {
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
    m_statusBar.m_radioMode = pol.loraRxEnabled ? api::user_interface::StatusRadioMode::MeshCore
                                                : api::user_interface::StatusRadioMode::Off;
    m_statusBar.m_rssiBars = pol.loraRxEnabled ? 4U : 0U;
    const bool wifiOn =
        (m_liveCtx != nullptr) ? m_liveCtx->bridgeStatus.wifiConnected : pol.wifiAutoSyncEnabled;
    m_statusBar.m_wifiMode = wifiOn ? api::user_interface::StatusWifiMode::Connected
                                    : api::user_interface::StatusWifiMode::Sleeping;
    m_statusBar.m_unreadCount = 5U;
    m_statusBar.m_outboxCount = (m_liveCtx != nullptr)
                                    ? static_cast<std::uint8_t>(std::min<std::uint16_t>(
                                          m_liveCtx->bridgeStatus.pendingOutbox, 255U))
                                    : 2U;
    const std::uint64_t totalMin = (nowMs / 60000ULL) + (18ULL * 60ULL + 3ULL);
    m_statusBar.m_hour = m_liveClock.synced ? m_liveClock.hour
                                            : static_cast<std::uint8_t>((totalMin / 60ULL) % 24ULL);
    m_statusBar.m_minute =
        m_liveClock.synced ? m_liveClock.minute : static_cast<std::uint8_t>(totalMin % 60ULL);
    m_statusBar.m_batteryPercent = m_batteryPercent;
    m_statusBar.m_charging = m_charging;
    m_statusBar.m_lowWarning = (!m_charging && m_batteryPercent <= 15U);
    static_cast<void>(m_statusBar.m_localeBadge.assign(IsRussian() ? "RU" : "EN"));
    static_cast<void>(m_statusBar.m_profileLabel.assign(IsRussian() ? pol.nameRu : pol.nameEn));
}
void DesktopShell::HandleInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    m_lastNowMs = nowMs;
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
    if (m_viewMode == ShellViewMode::ActiveApp)
    {
        views::IsCoreApp(m_activeApp) ? views::TickCoreView(*this, nowMs)
                                      : views::TickPocketView(*this, nowMs);
    }
    SyncStatusBar(nowMs);
}

LiveSettingsSnapshot DesktopShell::BuildSettingsSnapshot() const noexcept
{
    constexpr std::array<std::int16_t, 6U> kTzOffsets{180, 0, 60, -300, 540, 0};
    LiveSettingsSnapshot snap{};
    const auto& ob = m_security.m_oobe;
    (void)snap.theme.assign((m_e72Theme == E72ThemeId::SilverWhite)
                                ? "silver"
                                : ((m_e72Theme == E72ThemeId::TopazBrown) ? "topaz" : "obsidian"));
    (void)snap.language.assign(IsRussian() ? "ru" : "en");
    (void)snap.unlockPin.assign(m_security.m_lock.m_unlockPin.view());
    (void)snap.panicPin.assign(m_security.m_lock.m_panicPin.view());
    (void)snap.bridgeHost.assign(ob.m_bridgeHost.view());
    (void)snap.bridgeToken.assign(ob.m_bridgeToken.view());
    (void)snap.wifiSsid.assign(ob.m_wifiSsid.view());
    (void)snap.wifiPassword.assign(ob.m_wifiPassword.view());
    snap.loraRegion = static_cast<std::uint8_t>(ob.m_loraRegion);
    snap.tzOffsetMinutes = kTzOffsets[static_cast<std::size_t>(ob.m_timezone) % kTzOffsets.size()];
    snap.oobeCompleted = ob.m_completed;
    return snap;
}
void DesktopShell::NotifySettingsChanged() noexcept
{
    if (m_liveCtx != nullptr && m_liveCtx->persistSettings != nullptr)
    {
        m_liveCtx->persistSettings(m_liveCtx->hostCtx, BuildSettingsSnapshot());
    }
}

} // namespace gbx::apps::desktop_shell
