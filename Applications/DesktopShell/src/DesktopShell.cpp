#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

#include <algorithm>
#include <array>

#include "gbx/Api/Graphics/GlyphAtlas.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell
{
namespace
{

using api::graphics::GlyphAlign;
using api::graphics::GlyphAtlas;
using api::graphics::Rectangle;
using api::graphics::Rgb565Canvas;
using api::user_interface::StatusBarRenderer;
using api::user_interface::ThemePalette;
using api::user_interface::UiThemeMode;

} // namespace

DesktopShell::DesktopShell() noexcept
    : m_theme(ThemePalette::ObsidianNight())
{
    (void)m_launcher.SetUnreadCount("gbx.mesh", 2U);
    (void)m_launcher.SetUnreadCount("gbx.telegram", 5U);
    (void)m_launcher.SetUnreadCount("gbx.mail", 1U);
    SyncStatusBar(0ULL);
}

DesktopShell::~DesktopShell() noexcept
{
    DestroyActiveState();
}

void DesktopShell::OpenApp(ActiveAppId appId, std::uint64_t nowMs) noexcept
{
    if (appId == ActiveAppId::None)
    {
        return;
    }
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
    m_viewMode = ShellViewMode::HomeGrid;
    m_activeDetailOpen = false;
    SyncStatusBar(m_lastNowMs);
}

void DesktopShell::SyncStatusBar(std::uint64_t nowMs) noexcept
{
    const auto& pol = m_profiles.ActivePolicy();
    m_statusBar.m_radioMode = pol.loraRxEnabled ? api::user_interface::StatusRadioMode::MeshCore
                                                : api::user_interface::StatusRadioMode::Off;
    m_statusBar.m_rssiBars = pol.loraRxEnabled ? 3U : 0U;
    m_statusBar.m_wifiMode = pol.wifiAutoSyncEnabled
                                 ? api::user_interface::StatusWifiMode::Connected
                                 : api::user_interface::StatusWifiMode::Sleeping;
    m_statusBar.m_unreadCount =
        static_cast<std::uint16_t>(std::min<std::uint32_t>(m_launcher.TotalUnreadCount(), 999U));
    const std::uint64_t totalMin = (nowMs / 60000ULL) + (12ULL * 60ULL);
    m_statusBar.m_hour = static_cast<std::uint8_t>((totalMin / 60ULL) % 24ULL);
    m_statusBar.m_minute = static_cast<std::uint8_t>(totalMin % 60ULL);
    m_statusBar.m_batteryPercent = m_batteryPercent;
    m_statusBar.m_charging = m_charging;
    m_statusBar.m_lowWarning = (!m_charging && m_batteryPercent <= 15U);
    (void)m_statusBar.m_localeBadge.assign(IsRussian() ? "RU" : "EN");
    (void)m_statusBar.m_profileLabel.assign(IsRussian() ? pol.nameRu : pol.nameEn);
}

std::string_view DesktopShell::ActiveTitle() const noexcept
{
    if (m_viewMode != ShellViewMode::ActiveApp)
    {
        return (m_viewMode == ShellViewMode::HomeGrid) ? Tr("Gearbox6 Home", "Gearbox6 Дом")
                                                       : Tr("Search Apps", "Поиск");
    }
    for (const auto& entry : views::kApps)
    {
        if (entry.app == m_activeApp)
        {
            return Tr(entry.en, entry.ru);
        }
    }
    return "Gearbox6";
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
    if (m_viewMode == ShellViewMode::HomeGrid)
    {
        HandleHomeInput(ev, nowMs);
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

void DesktopShell::HandleHomeInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    if (ev.key == ShellKey::Left || ev.key == ShellKey::Right)
    {
        m_launcher.MoveCursor(ev.key == ShellKey::Left ? -1 : 1, 0);
    }
    else if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        m_launcher.MoveCursor(0, ev.key == ShellKey::Up ? -1 : 1);
    }
    else if (ev.key == ShellKey::Enter)
    {
        const auto* e = m_launcher.EntryAt(m_launcher.SelectedIndex());
        OpenCatalogApp(e != nullptr ? e->id : std::string_view{}, nowMs);
    }
    else if (ev.key == ShellKey::Tab || ev.key == ShellKey::Menu)
    {
        (ev.key == ShellKey::Tab) ? ToggleLocale() : ToggleTheme();
    }
    else if (ev.key == ShellKey::Char && ev.ascii >= 32 && ev.ascii <= 126)
    {
        m_searchQuery.clear();
        (void)m_searchQuery.append_char(ev.ascii);
        m_searchCursor = 0U;
        m_viewMode = ShellViewMode::UniversalSearch;
    }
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
        (void)m_searchQuery.append_char(ev.ascii);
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
    (void)m_profiles.Tick(nowMs);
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
    RenderChrome(canvas);
    if (m_viewMode == ShellViewMode::HomeGrid)
    {
        RenderHomeGrid(canvas);
        views::DrawSoftKeys(canvas, Tr("Type:Find", "Поиск"), Tr("Enter:Open", "Открыть"),
                            Tr("Tab:RU Menu:Thm", "Tab:EN Menu:Т"), m_theme);
    }
    else if (m_viewMode == ShellViewMode::UniversalSearch)
    {
        RenderUniversalSearch(canvas);
        views::DrawSoftKeys(canvas, Tr("Back:Home", "Назад"), Tr("Enter:Open", "Открыть"), "BS:Del",
                            m_theme);
    }
    else
    {
        views::IsCoreApp(m_activeApp) ? views::RenderCoreView(*this, canvas)
                                      : views::RenderPocketView(*this, canvas);
        if (m_activeApp == ActiveAppId::Emulators)
        {
            RenderChrome(canvas);
        }
    }
    ++m_frameCounter;
}

void DesktopShell::RenderChrome(Rgb565Canvas& canvas) const noexcept
{
    StatusBarRenderer::Render(canvas, m_statusBar, m_theme);
    const Rectangle hdr = views::MakeRect(0, ThemePalette::kStatusBarHeight, kDisplayWidth,
                                          ThemePalette::kTitleHeaderHeight);
    canvas.FillRect(hdr, m_theme.m_tabSurface);
    canvas.DrawHLine(0, hdr.y + hdr.height - 1, kDisplayWidth, m_theme.m_divider);
    views::DrawClippedText(canvas, views::MakeRect(8, hdr.y + 8, 224, 12), ActiveTitle(),
                           m_theme.m_textPrimary);
    std::array<char, 20U> badge{};
    foundation::BufferWriter w{badge};
    if (m_viewMode == ShellViewMode::HomeGrid)
    {
        w.write_u64(m_launcher.SelectedIndex() + 1U).write("/").write_u64(m_launcher.EntryCount());
    }
    else
    {
        w.write(m_viewMode == ShellViewMode::UniversalSearch
                    ? "FIND"
                    : (m_theme.m_mode == UiThemeMode::ObsidianNight ? "DARK" : "DAY"));
    }
    (void)GlyphAtlas::DrawTextAligned(canvas, views::MakeRect(236, hdr.y + 8, 76, 12), w.view(),
                                      m_theme.m_accentLink, 1U, GlyphAlign::Right);
}

void DesktopShell::RenderHomeGrid(Rgb565Canvas& canvas) const noexcept
{
    constexpr std::size_t kCols = launcher::LauncherModel::kGridColumns;
    const std::size_t maxRows = (m_launcher.EntryCount() + kCols - 1U) / kCols;
    const std::size_t selRow = m_launcher.SelectedRow();
    const std::size_t topRow = (selRow >= 3U) ? std::min(selRow - 2U, maxRows - 3U) : 0U;
    for (std::size_t vr = 0U; vr < 3U; ++vr)
    {
        for (std::size_t col = 0U; col < kCols; ++col)
        {
            const std::size_t idx = (topRow + vr) * kCols + col;
            const auto* entry = m_launcher.EntryAt(idx);
            if (entry != nullptr)
            {
                views::DrawHomeTile(
                    canvas,
                    views::MakeRect(4 + static_cast<std::int32_t>(col) * 78,
                                    48 + static_cast<std::int32_t>(vr) * 57, 76, 54),
                    *entry, m_launcher.TitleFor(idx), idx == m_launcher.SelectedIndex(), m_theme);
            }
        }
    }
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
        views::DrawClippedText(canvas, {12, 82, 280U, 14U},
                               Tr("No matching apps", "Нет совпадений"), m_theme.m_textMuted);
    }
}

} // namespace gbx::apps::desktop_shell
