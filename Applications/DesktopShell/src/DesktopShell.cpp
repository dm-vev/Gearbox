#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

#include <algorithm>
#include <array>

#include "gbx/Api/Graphics/Rgb565Canvas.hpp"
#include "gbx/Api/UserInterface/UiLayoutEngine.hpp"
#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell
{
namespace
{

using api::graphics::Rgb565Canvas;
using namespace api::user_interface::tree;

static_assert(sizeof(ShellPowerTelemetry) == 12U, "ShellPowerTelemetry must be exact 12 bytes");

// Static .bss scene graph buffer (zero MCU stack bloat, zero heap).
UiTree g_uiTree{};

void FormatClock(std::uint8_t hour, std::uint8_t minute, bool ru24h,
                 std::span<char, 16U> out) noexcept
{
    foundation::BufferWriter w{out};
    const std::uint8_t h =
        ru24h ? hour : ((hour % 12U == 0U) ? 12U : static_cast<std::uint8_t>(hour % 12U));
    if (ru24h && h < 10U)
    {
        w.write("0");
    }
    w.write_u64(h).write(minute < 10U ? ":0" : ":").write_u64(minute);
    if (!ru24h)
    {
        w.write(hour >= 12U ? " pm" : " am");
    }
}

} // namespace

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
    if (m_viewMode == ShellViewMode::HomeGrid)
    {
        return (m_profiles.ActiveProfile() == profiles::ProfileId::Airplane)
                   ? Tr("Offline", "Автоном.")
                   : m_statusBar.m_profileLabel.view();
    }
    if (m_viewMode == ShellViewMode::MainMenu)
    {
        switch (m_activeFolder)
        {
        case e72_ui::E72FolderId::Office:
            return Tr("Office", "Офис");
        case e72_ui::E72FolderId::Media:
            return Tr("Media", "Медиа");
        case e72_ui::E72FolderId::Games:
            return Tr("Applications", "Приложения");
        case e72_ui::E72FolderId::ControlPanel:
            return Tr("Ctrl. panel", "Пан. упр.");
        default:
            return Tr("Menu", "Меню");
        }
    }
    if (m_viewMode == ShellViewMode::TaskSwitcher)
    {
        return Tr("Menu", "Меню");
    }
    if (m_viewMode == ShellViewMode::UniversalSearch)
    {
        return Tr("Search", "Поиск");
    }
    if (m_activeApp == ActiveAppId::TelegramCommunicator)
    {
        return Tr("Telegram", "Телеграм");
    }
    if (m_activeApp == ActiveAppId::MeshCommunicator)
    {
        return Tr("LoRa Mesh", "LoRa Mesh");
    }
    std::string_view fallback = Tr("App", "Прилож.");
    for (const auto& entry : views::kApps)
    {
        if (entry.app == m_activeApp)
        {
            if (entry.subTab == m_activeSubTab)
            {
                return IsRussian() ? entry.ru : entry.en;
            }
            fallback = IsRussian() ? entry.ru : entry.en;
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
    m_dirty = true;
    SyncStatusBar(nowMs);
}

void DesktopShell::OpenCatalogApp(std::string_view appId, std::uint64_t nowMs) noexcept
{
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
    m_dirty = true;
    SyncStatusBar(m_lastNowMs);
}

bool DesktopShell::NeedsContinuousTick() const noexcept
{
    return m_viewMode == ShellViewMode::ActiveApp &&
           (m_activeApp == ActiveAppId::Emulators || m_activeApp == ActiveAppId::MediaPlayer ||
            m_activeApp == ActiveAppId::Clock || m_activeApp == ActiveAppId::SecurityVault);
}

bool DesktopShell::NeedsRender(std::uint64_t nowMs) const noexcept
{
    if (m_dirty || m_animator.IsAnimating() || (nowMs / 60000ULL) != m_lastRenderedMinute)
    {
        return true;
    }
    const std::uint64_t intervalMs = (m_activeApp == ActiveAppId::SecurityVault) ? 1000ULL : 33ULL;
    return NeedsContinuousTick() && (nowMs - m_lastRealtimeRenderMs) >= intervalMs;
}

bool DesktopShell::NeedsGpsFix() const noexcept
{
    return m_viewMode == ShellViewMode::ActiveApp && m_activeApp == ActiveAppId::OfflineMaps;
}

void DesktopShell::SetPowerTelemetry(const ShellPowerTelemetry& telemetry) noexcept
{
    if (telemetry != m_powerTelemetry)
    {
        m_powerTelemetry = telemetry;
        m_dirty = true;
    }
}

void DesktopShell::SyncStatusBar(std::uint64_t nowMs) noexcept
{
    const auto& pol = m_profiles.ActivePolicy();
    m_statusBar.m_radioMode = pol.loraRxEnabled ? api::user_interface::StatusRadioMode::MeshCore
                                                : api::user_interface::StatusRadioMode::Off;
    m_statusBar.m_rssiBars = pol.loraRxEnabled ? 4U : 0U;
    m_statusBar.m_wifiMode = pol.wifiAutoSyncEnabled
                                 ? api::user_interface::StatusWifiMode::Connected
                                 : api::user_interface::StatusWifiMode::Sleeping;
    m_statusBar.m_unreadCount = 5U;
    m_statusBar.m_outboxCount = 2U;
    const std::uint64_t totalMin = (nowMs / 60000ULL) + (18ULL * 60ULL + 3ULL);
    m_statusBar.m_hour = static_cast<std::uint8_t>((totalMin / 60ULL) % 24ULL);
    m_statusBar.m_minute = static_cast<std::uint8_t>(totalMin % 60ULL);
    m_statusBar.m_batteryPercent = m_batteryPercent;
    m_statusBar.m_charging = m_charging;
    m_statusBar.m_lowWarning = (!m_charging && m_batteryPercent <= 15U);
    static_cast<void>(m_statusBar.m_localeBadge.assign(IsRussian() ? "RU" : "EN"));
    static_cast<void>(m_statusBar.m_profileLabel.assign(IsRussian() ? pol.nameRu : pol.nameEn));
}

void DesktopShell::HandleInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    m_lastNowMs = nowMs;
    if (!ev.pressed || ev.key == ShellKey::None)
    {
        return;
    }
    if (ev.key == ShellKey::Power)
    {
        RequestSystemAction(SystemAction::PowerOff);
        return;
    }
    if (m_modalKind != MenuModalKind::None)
    {
        HandleModalInput(ev, nowMs);
    }
    else if (m_viewMode == ShellViewMode::HomeGrid)
    {
        HandleHomeInput(ev, nowMs);
    }
    else if (m_viewMode == ShellViewMode::MainMenu)
    {
        HandleMenuInput(ev, nowMs);
    }
    else if (m_viewMode == ShellViewMode::TaskSwitcher)
    {
        HandleTaskInput(ev, nowMs);
    }
    else if (m_viewMode == ShellViewMode::UniversalSearch)
    {
        HandleSearchInput(ev, nowMs);
    }
    else
    {
        views::IsCoreApp(m_activeApp) ? views::HandleCoreInput(*this, ev, nowMs)
                                      : views::HandlePocketInput(*this, ev, nowMs);
    }
    m_dirty = true;
    SyncStatusBar(nowMs);
}

void DesktopShell::Tick(std::uint64_t nowMs) noexcept
{
    m_lastNowMs = nowMs;
    m_animator.Tick(nowMs);
    static_cast<void>(m_profiles.Tick(nowMs));
    if (m_viewMode == ShellViewMode::ActiveApp)
    {
        views::IsCoreApp(m_activeApp) ? views::TickCoreView(*this, nowMs)
                                      : views::TickPocketView(*this, nowMs);
    }
    SyncStatusBar(nowMs);
}

void DesktopShell::Render(std::span<std::uint16_t> framebuffer320x240) noexcept
{
    if (framebuffer320x240.size() < kFramebufferPixels)
    {
        return;
    }
    g_uiTree.Reset();
    UiBuilder b{g_uiTree, m_e72Theme};
    const NodeId screen = b.BeginScreen();
    std::array<char, 16U> clkBuf{};
    FormatClock(m_statusBar.m_hour, m_statusBar.m_minute, IsRussian(), clkBuf);
    const std::string_view clk{clkBuf.data()};
    const bool flight = (m_profiles.ActiveProfile() == profiles::ProfileId::Airplane);
    const std::string_view rightDate =
        (m_viewMode == ShellViewMode::HomeGrid) ? Tr("Fri 27/11/2009", "Пт 27.11.2009") : "";

    b.AddStatusHeader(screen, ActiveTitle(), rightDate, "LoRa", flight, flight ? 0U : 4U,
                      m_batteryPercent);
    const NodeId body = b.AddNode(screen, UiNodeKind::VStack, 0, UiSizeMode::Fill);

    if (m_viewMode == ShellViewMode::HomeGrid)
    {
        BuildHomeNodes(b, body);
        b.AddSoftKeyBar(screen, Tr("Menu", "Меню"), clk, Tr("Camera", "Камера"), false, true);
    }
    else if (m_viewMode == ShellViewMode::MainMenu)
    {
        BuildMainMenuNodes(b, body);
        b.AddSoftKeyBar(screen, Tr("Options", "Функции"), clk, Tr("Exit", "Выйти"), false, true);
    }
    else if (m_viewMode == ShellViewMode::TaskSwitcher)
    {
        BuildMainMenuNodes(b, body);
        b.AddSoftKeyBar(screen, Tr("Select", "Выбрать"), "", Tr("Cancel", "Отмена"), true, false);
        BuildTaskSwitcherNodes(b, screen);
    }
    else if (m_viewMode == ShellViewMode::UniversalSearch)
    {
        BuildSearchNodes(b, body);
        b.AddSoftKeyBar(screen, Tr("Options", "Функции"), clk, Tr("Exit", "Выйти"), true, false);
    }
    else
    {
        views::IsCoreApp(m_activeApp) ? views::BuildCoreViewNodes(*this, b, body)
                                      : views::BuildPocketViewNodes(*this, b, body);
        const bool dark =
            (m_activeApp == ActiveAppId::MailClient || m_activeApp == ActiveAppId::PocketPim ||
             m_activeApp == ActiveAppId::BookReader || m_activeApp == ActiveAppId::RssReader);
        b.AddSoftKeyBar(screen, Tr("Options", "Функции"), clk, Tr("Back", "Назад"), dark, false);
    }

    if (m_modalKind != MenuModalKind::None)
    {
        BuildModalNodes(b, screen);
    }

    UiLayoutEngine::ComputeLayout(g_uiTree, {0, 0, kDisplayWidth, kDisplayHeight});
    Rgb565Canvas canvas{framebuffer320x240, kDisplayWidth, kDisplayHeight};
    UiRenderPipeline::Render(g_uiTree, canvas);
    m_dirty = false;
    m_lastRenderedMinute = m_lastNowMs / 60000ULL;
    m_lastRealtimeRenderMs = m_lastNowMs;
    ++m_frameCounter;
}

} // namespace gbx::apps::desktop_shell
