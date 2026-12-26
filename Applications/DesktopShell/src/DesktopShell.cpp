#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

#include <algorithm>
#include <array>

#include "gbx/Api/Graphics/DeckUiFont.hpp"
#include "gbx/Applications/DesktopShell/DeckUiArt.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

namespace gbx::apps::desktop_shell
{
namespace
{

using api::graphics::DeckFontFace;
using api::graphics::DeckUiFont;
using api::graphics::Rgb565Canvas;
using api::user_interface::ThemePalette;
using api::user_interface::UiThemeMode;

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
    const std::uint64_t totalMin = (nowMs / 60000ULL) + (18ULL * 60ULL + 42ULL);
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
    canvas.Clear(m_theme.m_background);
    if (m_viewMode == ShellViewMode::HomeGrid)
    {
        RenderHomeGrid(canvas);
    }
    else if (m_viewMode == ShellViewMode::TaskSwitcher)
    {
        RenderChrome(canvas);
        RenderTaskSwitcher(canvas);
    }
    else if (m_viewMode == ShellViewMode::UniversalSearch)
    {
        RenderChrome(canvas);
        RenderUniversalSearch(canvas);
        art::DrawDeckCommandBar(canvas, Tr("Back", "Назад"), Tr("Open", "Открыть"), "BS:Del");
    }
    else
    {
        RenderChrome(canvas);
        views::IsCoreApp(m_activeApp) ? views::RenderCoreView(*this, canvas)
                                      : views::RenderPocketView(*this, canvas);
        if (m_activeApp == ActiveAppId::Emulators)
        {
            RenderChrome(canvas);
        }
    }
    const bool flight = (m_profiles.ActiveProfile() == profiles::ProfileId::Airplane);
    art::DrawDeckStatusBar(canvas, m_statusBar, m_viewMode == ShellViewMode::HomeGrid, IsRussian(),
                           m_statusBar.m_profileLabel.view(), flight);
    if (m_modalKind != MenuModalKind::None)
    {
        RenderModalOverlay(canvas);
    }
    ++m_frameCounter;
}

void DesktopShell::RenderChrome(Rgb565Canvas& canvas) const noexcept
{
    const std::string_view right =
        (m_viewMode == ShellViewMode::TaskSwitcher)
            ? "PSRAM  5.2 / 8 MB"
            : ((m_viewMode == ShellViewMode::UniversalSearch)
                   ? "FIND"
                   : ((m_theme.m_mode == UiThemeMode::ObsidianNight) ? "NIGHT" : "DAY"));
    art::DrawDeckTitleBar(canvas, ActiveTitle(), right, m_theme);
}

void DesktopShell::RenderUniversalSearch(Rgb565Canvas& canvas) const noexcept
{
    views::DrawInputLine(canvas, {6, 48, 308U, 20U}, "FIND> ", m_searchQuery.view(), m_theme);
    std::array<launcher::SearchResult, launcher::LauncherModel::kCatalogSize> hits{};
    const std::size_t n = m_launcher.Search(m_searchQuery.view(), hits);
    for (std::size_t i = 0U; i < std::min<std::size_t>(n, 6U); ++i)
    {
        const std::size_t idx = hits[i].catalogIndex;
        const auto* e = m_launcher.EntryAt(idx);
        const char meta[2] = {(e != nullptr) ? e->shortcut : '?', '\0'};
        views::DrawFocusRow(canvas,
                            views::MakeRect(6, 74 + static_cast<std::int32_t>(i) * 23, 308, 21),
                            m_launcher.TitleFor(idx), {meta, 1U}, i == m_searchCursor, m_theme);
    }
    if (n == 0U)
    {
        static_cast<void>(DeckUiFont::DrawText(canvas, 12, 82,
                                               Tr("No matching apps", "Нет совпадений"),
                                               m_theme.m_textMuted, DeckFontFace::Regular12, 280));
    }
}

} // namespace gbx::apps::desktop_shell
