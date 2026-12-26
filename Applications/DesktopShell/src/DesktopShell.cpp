#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

#include <algorithm>
#include <array>

#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Applications/DesktopShell/E72Chrome.hpp"

namespace gbx::apps::desktop_shell
{
namespace
{

using api::graphics::Rgb565Canvas;
using api::user_interface::ThemePalette;
using e72_ui::E72FontFace;
using e72_ui::E72Renderer;
using e72_ui::E72ThemePalette;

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
    for (const auto& entry : views::kApps)
    {
        if (entry.app == m_activeApp)
        {
            return IsRussian() ? entry.ru : entry.en;
        }
    }
    return Tr("App", "Прилож.");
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
    m_viewMode = ShellViewMode::ActiveApp;
    views::IsCoreApp(appId) ? views::InitCoreView(*this, appId, nowMs)
                            : views::InitPocketView(*this, appId, nowMs);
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
    SyncStatusBar(m_lastNowMs);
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
    SyncStatusBar(nowMs);
}

void DesktopShell::HandleSearchInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    std::array<launcher::SearchResult, launcher::LauncherModel::kCatalogSize> hits{};
    const std::size_t n = m_launcher.Search(m_searchQuery.view(), hits);
    if (ev.key == ShellKey::Back)
    {
        m_viewMode = ShellViewMode::HomeGrid;
    }
    else if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        m_searchCursor = (ev.key == ShellKey::Up)
                             ? (m_searchCursor > 0U ? m_searchCursor - 1U : 0U)
                             : (m_searchCursor + 1U < n ? m_searchCursor + 1U : m_searchCursor);
    }
    else if (ev.key == ShellKey::Backspace)
    {
        const auto v = m_searchQuery.view();
        v.empty() ? (m_viewMode = ShellViewMode::HomeGrid, false)
                  : m_searchQuery.assign(v.substr(0U, v.size() - 1U));
        m_searchCursor = 0U;
    }
    else if (ev.key == ShellKey::Char && ev.ascii >= 32 && ev.ascii <= 126)
    {
        static_cast<void>(m_searchQuery.append_char(ev.ascii));
        m_searchCursor = 0U;
    }
    else if (ev.key == ShellKey::Enter && n > 0U)
    {
        const auto* e = m_launcher.EntryAt(hits[std::min(m_searchCursor, n - 1U)].catalogIndex);
        OpenCatalogApp(e != nullptr ? e->id : std::string_view{}, nowMs);
    }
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
    Rgb565Canvas canvas{framebuffer320x240, kDisplayWidth, kDisplayHeight};
    const E72ThemePalette& th = e72_ui::ThemeForId(m_e72Theme);
    e72_ui::DrawE72Wallpaper(canvas, m_e72Theme);

    std::array<char, 16U> clkBuf{};
    e72_ui::FormatE72Clock12Or24(m_statusBar.m_hour, m_statusBar.m_minute, IsRussian(), clkBuf);
    const std::string_view clk{clkBuf.data()};
    const bool flight = (m_profiles.ActiveProfile() == profiles::ProfileId::Airplane);
    const std::uint8_t batBars = static_cast<std::uint8_t>(
        std::min<std::uint16_t>((m_batteryPercent * 7U + 50U) / 100U, 7U));

    if (m_viewMode == ShellViewMode::HomeGrid)
    {
        RenderHomeGrid(canvas);
        e72_ui::DrawE72SoftkeyBar(canvas, th, Tr("Menu", "Меню"), clk, Tr("Camera", "Камера"),
                                  false);
    }
    else if (m_viewMode == ShellViewMode::MainMenu)
    {
        RenderMainMenu(canvas);
        e72_ui::DrawE72SoftkeyBar(canvas, th, Tr("Options", "Функции"), clk, Tr("Exit", "Выйти"),
                                  false);
    }
    else if (m_viewMode == ShellViewMode::TaskSwitcher)
    {
        RenderTaskSwitcher(canvas);
    }
    else if (m_viewMode == ShellViewMode::UniversalSearch)
    {
        RenderUniversalSearch(canvas);
        e72_ui::DrawE72SoftkeyBar(canvas, th, Tr("Options", "Функции"), clk, Tr("Exit", "Выйти"),
                                  false, true);
    }
    else
    {
        views::IsCoreApp(m_activeApp) ? views::RenderCoreView(*this, canvas)
                                      : views::RenderPocketView(*this, canvas);
    }

    const std::string_view rightDate =
        (m_viewMode == ShellViewMode::HomeGrid) ? Tr("Fri 27/11/2009", "Пт 27.11.2009") : "";
    e72_ui::DrawE72StatusPane(canvas, th, ActiveTitle(), rightDate, "LoRa", flight,
                              flight ? 0U : 6U, batBars);
    if (m_modalKind != MenuModalKind::None)
    {
        RenderModalOverlay(canvas);
    }
    ++m_frameCounter;
}

void DesktopShell::RenderChrome(Rgb565Canvas& canvas) const noexcept
{
    const E72ThemePalette& th = e72_ui::ThemeForId(m_e72Theme);
    const bool flight = (m_profiles.ActiveProfile() == profiles::ProfileId::Airplane);
    e72_ui::DrawE72StatusPane(canvas, th, ActiveTitle(), "", "LoRa", flight, flight ? 0U : 6U, 7U);
}

void DesktopShell::RenderUniversalSearch(Rgb565Canvas& canvas) const noexcept
{
    const E72ThemePalette& th = e72_ui::ThemeForId(m_e72Theme);
    E72Renderer::FillRect(canvas, 0, 21, 320, 167, E72Renderer::C565(0xFFFFU));
    std::array<launcher::SearchResult, launcher::LauncherModel::kCatalogSize> hits{};
    const std::size_t n = m_launcher.Search(m_searchQuery.view(), hits);
    for (std::size_t i = 0U; i < std::min<std::size_t>(n, 6U); ++i)
    {
        const std::size_t idx = hits[i].catalogIndex;
        const std::int32_t ry = 28 + static_cast<std::int32_t>(i) * 25;
        const bool sel = (i == m_searchCursor);
        if (sel)
        {
            e72_ui::DrawE72SelectionCard(canvas, 4, ry, 305, 24, th);
        }
        static_cast<void>(E72Renderer::DrawText(canvas, 12, ry + 17, m_launcher.TitleFor(idx),
                                                E72Renderer::C565(0x0000U), E72FontFace::Title14,
                                                270));
    }
    if (n == 0U)
    {
        static_cast<void>(
            E72Renderer::DrawText(canvas, 12, 48, Tr("No matching apps", "Нет совпадений"),
                                  E72Renderer::C565(0x4208U), E72FontFace::Title14, 280));
    }
    E72Renderer::FillRect(canvas, 0, 189, 320, 30, E72Renderer::C565(0xFFFFU));
    E72Renderer::DrawIcon(canvas, e72_ui::E72IconId::SearchGlass, e72_ui::E72IconSize::S16, 6, 196);
    E72Renderer::StrokeRoundRect(canvas, 26, 191, 240, 26, 2, E72Renderer::C565(th.rim));
    static_cast<void>(E72Renderer::DrawText(canvas, 33, 209, m_searchQuery.view(),
                                            E72Renderer::C565(0x0000U), E72FontFace::Title14, 224));
    static_cast<void>(E72Renderer::DrawText(canvas, 286, 209, "Abc", E72Renderer::C565(0x0000U),
                                            E72FontFace::Small11, 30));
}

} // namespace gbx::apps::desktop_shell
