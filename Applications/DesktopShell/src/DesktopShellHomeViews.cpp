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
using api::user_interface::UiThemeMode;
using art::DeckIconId;

struct HomeTileSpec
{
    ActiveAppId app;
    DeckIconId icon;
    char key;
    std::string_view en;
    std::string_view ru;
    std::uint8_t badge;
};

constexpr std::array<HomeTileSpec, 10U> kHomeTiles{{
    {ActiveAppId::MeshCommunicator, DeckIconId::Mesh, 'M', "Mesh", "Mesh", 0U},
    {ActiveAppId::TelegramCommunicator, DeckIconId::Telegram, 'T', "Telegram", "Telegram", 3U},
    {ActiveAppId::MailClient, DeckIconId::Mail, 'E', "Mail", "Почта", 2U},
    {ActiveAppId::OfflineMaps, DeckIconId::Maps, 'G', "Maps", "Карты", 0U},
    {ActiveAppId::Shell, DeckIconId::Terminal, 'S', "Shell", "Shell", 0U},
    {ActiveAppId::FileManager, DeckIconId::Files, 'F', "Files", "Файлы", 0U},
    {ActiveAppId::PocketPim, DeckIconId::Notes, 'N', "Notes", "Заметки", 0U},
    {ActiveAppId::BookReader, DeckIconId::Reader, 'B', "Reader", "Читалка", 0U},
    {ActiveAppId::AiAssistant, DeckIconId::AiChat, 'A', "AI chat", "ИИ-чат", 0U},
    {ActiveAppId::Emulators, DeckIconId::Games, 'L', "Games", "Игры", 0U},
}};

[[nodiscard]] DeckIconId IconForApp(ActiveAppId app) noexcept
{
    for (const auto& t : kHomeTiles)
    {
        if (t.app == app)
        {
            return t.icon;
        }
    }
    if (app == ActiveAppId::Terminal)
    {
        return DeckIconId::Terminal;
    }
    return (app == ActiveAppId::SecurityVault) ? DeckIconId::Security : DeckIconId::Games;
}

[[nodiscard]] ActiveAppId AppForHotkey(char ch) noexcept
{
    const char up = (ch >= 'a' && ch <= 'z') ? static_cast<char>(ch - 32) : ch;
    for (const auto& t : kHomeTiles)
    {
        if (t.key == up)
        {
            return t.app;
        }
    }
    return (up == 'K') ? ActiveAppId::SecurityVault : ActiveAppId::None;
}

[[nodiscard]] std::string_view ShortNameForApp(ActiveAppId app, bool ru) noexcept
{
    for (const auto& t : kHomeTiles)
    {
        if (t.app == app)
        {
            return ru ? t.ru : t.en;
        }
    }
    for (const auto& entry : views::kApps)
    {
        if (entry.app == app)
        {
            return ru ? entry.ru : entry.en;
        }
    }
    return "App";
}

void FormatClock(std::uint8_t hh, std::uint8_t mm, std::array<char, 8U>& buf) noexcept
{
    buf[0] = static_cast<char>('0' + ((hh / 10U) % 10U));
    buf[1] = static_cast<char>('0' + (hh % 10U));
    buf[2] = ':';
    buf[3] = static_cast<char>('0' + ((mm / 10U) % 10U));
    buf[4] = static_cast<char>('0' + (mm % 10U));
    buf[5] = '\0';
}

} // namespace

std::string_view DesktopShell::ActiveTitle() const noexcept
{
    if (m_viewMode == ShellViewMode::HomeGrid)
    {
        return Tr("Home", "Главная");
    }
    if (m_viewMode == ShellViewMode::TaskSwitcher)
    {
        return Tr("Tasks", "Задачи");
    }
    return (m_viewMode == ShellViewMode::UniversalSearch)
               ? Tr("Search", "Поиск")
               : ShortNameForApp(m_activeApp, IsRussian());
}

void DesktopShell::HandleHomeInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    switch (ev.key)
    {
    case ShellKey::Left:
        m_homeCursor = (m_homeCursor == 0U) ? 9U : (m_homeCursor - 1U);
        return;
    case ShellKey::Right:
        m_homeCursor = (m_homeCursor + 1U) % 10U;
        return;
    case ShellKey::Up:
    case ShellKey::Down:
        m_homeCursor = (m_homeCursor + 5U) % 10U;
        return;
    case ShellKey::Enter:
        OpenApp(kHomeTiles[m_homeCursor].app, nowMs);
        return;
    case ShellKey::Tab:
        ToggleLocale();
        return;
    case ShellKey::Menu:
        m_modalKind = MenuModalKind::MainMenu;
        m_modalCursor = 0U;
        return;
    case ShellKey::Back:
        m_taskCursor = 0U;
        m_viewMode = ShellViewMode::TaskSwitcher;
        return;
    case ShellKey::Char:
        break;
    default:
        return;
    }
    if (ev.ascii == ' ')
    {
        m_modalKind = MenuModalKind::MainMenu;
        m_modalCursor = 0U;
        return;
    }
    if (ev.ascii == 'h' || ev.ascii == 'H')
    {
        m_taskCursor = 0U;
        m_viewMode = ShellViewMode::TaskSwitcher;
        return;
    }
    if (const ActiveAppId target = AppForHotkey(ev.ascii); target != ActiveAppId::None)
    {
        OpenApp(target, nowMs);
        return;
    }
    if (ev.ascii >= 33 && ev.ascii <= 126)
    {
        m_searchQuery.clear();
        static_cast<void>(m_searchQuery.append_char(ev.ascii));
        m_searchCursor = 0U;
        m_viewMode = ShellViewMode::UniversalSearch;
    }
}

void DesktopShell::HandleModalInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    constexpr std::size_t kCount = 5U;
    if (ev.key == ShellKey::Back)
    {
        m_modalKind = MenuModalKind::None;
        return;
    }
    if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        const std::size_t step = (ev.key == ShellKey::Up) ? (kCount - 1U) : 1U;
        m_modalCursor = (m_modalCursor + step) % kCount;
        return;
    }
    if (ev.key != ShellKey::Enter)
    {
        return;
    }
    const std::size_t pick = m_modalCursor;
    const bool main = (m_modalKind == MenuModalKind::MainMenu);
    m_modalKind = MenuModalKind::None;
    if (!main)
    {
        constexpr std::array<ActiveAppId, 5U> kMore{
            {ActiveAppId::RssReader, ActiveAppId::Terminal, ActiveAppId::MediaPlayer,
             ActiveAppId::Roguelike, ActiveAppId::NativeGames}};
        OpenApp(kMore[std::min(pick, kMore.size() - 1U)], nowMs);
        return;
    }
    if (pick == 2U)
    {
        m_modalKind = MenuModalKind::MoreApps;
        m_modalCursor = 0U;
    }
    else if (pick < 2U)
    {
        OpenApp((pick == 0U) ? ActiveAppId::Profiles : ActiveAppId::SecurityVault, nowMs);
    }
    else
    {
        (pick == 3U) ? ToggleTheme() : ToggleLocale();
    }
}

void DesktopShell::HandleTaskInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    switch (ev.key)
    {
    case ShellKey::Back:
        m_viewMode = ShellViewMode::HomeGrid;
        break;
    case ShellKey::Left:
    case ShellKey::Right:
        m_taskCursor = (m_taskCursor + ((ev.key == ShellKey::Left) ? 3U : 1U)) % 4U;
        break;
    case ShellKey::Enter:
        OpenApp(m_recentApps[m_taskCursor], nowMs);
        break;
    default:
        break;
    }
}

void DesktopShell::RenderHomeGrid(Rgb565Canvas& canvas) const noexcept
{
    const bool night = (m_theme.m_mode == UiThemeMode::ObsidianNight);
    art::DrawAlpinePanorama(canvas, !night);
    std::array<char, 8U> clkBuf{};
    FormatClock(m_statusBar.m_hour, m_statusBar.m_minute, clkBuf);
    const std::string_view dateText = Tr("Fri, 14 August", "Пт, 14 августа");
    const std::string_view infoText = Tr("5 unread · SD", "5 новых · SD");
    const std::int32_t dateW = DeckUiFont::MeasureWidth(dateText, DeckFontFace::Bold12) + 12;
    const std::int32_t infoW = DeckUiFont::MeasureWidth(infoText, DeckFontFace::Bold12) + 14;
    art::DrawBevelBoxAlpha(canvas, 11, 58, dateW, 18, art::Hex(0x111329U), 138U);
    for (const std::int32_t d : {1, 0})
    {
        const auto col = (d != 0) ? art::Hex(0x090B18U) : art::Hex(0xFFFFFFU);
        static_cast<void>(DeckUiFont::DrawText(canvas, 12 + d, 24 + d, clkBuf.data(), col,
                                               DeckFontFace::Bold32, 140));
        static_cast<void>(DeckUiFont::DrawText(canvas, 17 + d, 59 + d, dateText, col,
                                               DeckFontFace::Bold12, dateW - 6));
    }
    art::DrawBevelBoxAlpha(canvas, 11, 79, infoW, 18, art::Hex(0x101228U), 217U);
    DeckUiFont::DrawTextCentered(canvas, 11 + infoW / 2, 80, infoText, art::Hex(0xFFFFFFU),
                                 DeckFontFace::Bold12, infoW - 4);
    art::FillGradV(canvas, 0, 114, 320, 104, art::Hex(0x191A35U), art::Hex(0x080C1AU));
    art::FillRect(canvas, 0, 114, 320, 1, art::Hex(0x81759EU));
    for (std::size_t i = 0U; i < kHomeTiles.size(); ++i)
    {
        const auto& spec = kHomeTiles[i];
        const std::int32_t x = static_cast<std::int32_t>(i % 5U) * 64;
        const std::int32_t y = 115 + static_cast<std::int32_t>(i / 5U) * 51;
        const bool sel = (i == m_homeCursor);
        if (sel)
        {
            art::DrawFocusBevel(canvas, x, y, 64, 51, night);
        }
        art::DrawDeckIcon(canvas, spec.icon, x + 32, y + 4);
        const char ks[2] = {spec.key, '\0'};
        static_cast<void>(DeckUiFont::DrawText(canvas, x + 4, y + 2, {ks, 1U},
                                               sel ? art::Hex(0xFFFFFFU) : art::Hex(0xB9BADDU),
                                               DeckFontFace::Mono11, 12));
        if (spec.badge > 0U)
        {
            const char bch = (spec.badge < 10U) ? static_cast<char>('0' + spec.badge) : '+';
            art::DrawBevelBox(canvas, x + 43, y + 2, 15, 14, art::Hex(0xE32848U));
            DeckUiFont::DrawTextCentered(canvas, x + 51, y + 1, {&bch, 1U}, art::Hex(0xFFFFFFU),
                                         DeckFontFace::Bold12, 14);
        }
        DeckUiFont::DrawTextCentered(canvas, x + 32, y + 33, Tr(spec.en, spec.ru),
                                     art::Hex(0xFFFFFFU), DeckFontFace::Regular12, 62);
    }
    art::DrawDeckCommandBar(canvas, Tr("Menu", "Меню"), Tr("Open", "Открыть"),
                            Tr("Tasks", "Задачи"));
}

void DesktopShell::RenderTaskSwitcher(Rgb565Canvas& canvas) const noexcept
{
    const bool night = (m_theme.m_mode == UiThemeMode::ObsidianNight);
    for (std::size_t i = 0U; i < 4U; ++i)
    {
        const std::int32_t x = static_cast<std::int32_t>(i) * 80;
        const bool sel = (i == m_taskCursor);
        if (sel)
        {
            art::DrawFocusBevel(canvas, x, 45, 80, 55, night);
        }
        art::DrawDeckIcon(canvas, IconForApp(m_recentApps[i]), x + 40, 50);
        DeckUiFont::DrawTextCentered(
            canvas, x + 40, 79, ShortNameForApp(m_recentApps[i], IsRussian()),
            sel ? art::Hex(0xFFFFFFU) : m_theme.m_textPrimary, DeckFontFace::Regular12, 76);
    }
    art::DrawDeckSectionStrip(canvas, 101, Tr("Services", "Службы"),
                              Tr("4 processes", "4 процесса"), m_theme);
    const bool flight = (m_profiles.ActiveProfile() == profiles::ProfileId::Airplane);
    const std::array<std::pair<std::string_view, std::string_view>, 4U> daemons{{
        {"meshd", flight ? "OFF" : "MeshCore · RX"},
        {"syncd", flight ? "OFF" : Tr("Wi-Fi asleep · 02", "Wi-Fi спит · 02")},
        {"audiod", ">  Northern Sky.mp3"},
        {"gpsd", "GPX · 09 SAT"},
    }};
    for (std::size_t i = 0U; i < daemons.size(); ++i)
    {
        const std::int32_t y = 125 + static_cast<std::int32_t>(i) * 23;
        const bool warn = (i == 1U) || (i == 0U && flight);
        art::DrawDisk(canvas, 12, y + 7, 3, warn ? m_theme.m_pendingAmber : m_theme.m_readyOk);
        static_cast<void>(DeckUiFont::DrawText(canvas, 23, y, daemons[i].first,
                                               m_theme.m_textPrimary, DeckFontFace::Mono11, 80));
        DeckUiFont::DrawTextRight(canvas, 311, y, daemons[i].second, m_theme.m_textMuted,
                                  DeckFontFace::Regular12, 200);
    }
    art::DrawDeckCommandBar(canvas, Tr("Home", "Домой"), Tr("Switch", "Перейти"),
                            Tr("Back", "Назад"));
}

void DesktopShell::RenderModalOverlay(Rgb565Canvas& canvas) const noexcept
{
    const bool main = (m_modalKind == MenuModalKind::MainMenu);
    const std::array<std::string_view, 5U> items =
        main ? std::array<std::string_view, 5U>{{Tr("Profile", "Профиль"),
                                                 Tr("Security / 2FA", "Безопасность / 2FA"),
                                                 Tr("More Apps...", "Ещё приложения..."),
                                                 Tr("Theme: Day / Night", "Тема: День / Ночь"),
                                                 Tr("Language: RU / EN", "Язык: RU / EN")}}
             : std::array<std::string_view, 5U>{
                   {Tr("RSS Reader", "RSS-ридер"), Tr("VT100 / SSH", "Терминал / SSH"),
                    Tr("Music Deck", "Музыка"), Tr("Roguelike", "Рогалик"),
                    Tr("Arcade Games", "Аркады")}};
    art::DrawDeckModalOverlay(canvas, main ? Tr("Menu", "Меню") : Tr("More Apps", "Ещё приложения"),
                              items, m_modalCursor, m_theme);
}

} // namespace gbx::apps::desktop_shell
