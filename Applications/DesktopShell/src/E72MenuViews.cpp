#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

#include <algorithm>
#include <array>

#include "gbx/Applications/DesktopShell/E72Chrome.hpp"

namespace gbx::apps::desktop_shell
{
namespace
{

using api::graphics::Rgb565Canvas;
using e72_ui::E72FolderId;
using e72_ui::E72FontFace;
using e72_ui::E72IconId;
using e72_ui::E72IconSize;
using e72_ui::E72MenuStyle;
using e72_ui::E72Renderer;
using e72_ui::E72ThemePalette;

struct MenuSlot
{
    E72IconId icon;
    std::string_view en;
    std::string_view ru;
    ActiveAppId app;
    E72FolderId folder;
    bool running;
    std::int8_t dx;
    std::int8_t dy;
};

constexpr std::array<MenuSlot, 12U> kRootMenu{{
    {E72IconId::Calendar, "Calendar", "Календарь", ActiveAppId::PocketPim, E72FolderId::Root, false,
     0, -1},
    {E72IconId::Contacts, "Contacts", "Контакты", ActiveAppId::PocketPim, E72FolderId::Root, false,
     0, -1},
    {E72IconId::Mesh, "Mesh", "Сеть", ActiveAppId::MeshCommunicator, E72FolderId::Root, false, -1,
     -1},
    {E72IconId::Telegram, "Telegram", "Телеграм", ActiveAppId::TelegramCommunicator,
     E72FolderId::Root, true, -3, 1},
    {E72IconId::Messaging, "Messaging", "Сообщения", ActiveAppId::MailClient, E72FolderId::Root,
     false, 0, 0},
    {E72IconId::Media, "Media", "Медиа", ActiveAppId::None, E72FolderId::Media, false, 1, 0},
    {E72IconId::Aichat, "AI Assist", "Ассистент", ActiveAppId::AiAssistant, E72FolderId::Root,
     false, -2, 0},
    {E72IconId::Office, "Office", "Офис", ActiveAppId::None, E72FolderId::Office, false, -4, 2},
    {E72IconId::Email, "Email", "Почта", ActiveAppId::MailClient, E72FolderId::Root, false, 0, 2},
    {E72IconId::ControlPanel, "Ctrl. panel", "Пан. упр.", ActiveAppId::None,
     E72FolderId::ControlPanel, false, -1, 2},
    {E72IconId::Terminal, "Terminal", "Терминал", ActiveAppId::Shell, E72FolderId::Root, false, -2,
     2},
    {E72IconId::Games, "Applications", "Приложения", ActiveAppId::None, E72FolderId::Games, true,
     -2, 3},
}};

constexpr std::array<MenuSlot, 6U> kOfficeFolder{{
    {E72IconId::Files, "Files", "Файлы", ActiveAppId::FileManager, E72FolderId::Root, false, 0, 0},
    {E72IconId::Notes, "Notes", "Заметки", ActiveAppId::PocketPim, E72FolderId::Root, false, 0, 0},
    {E72IconId::Reader, "Reader", "Читалка", ActiveAppId::BookReader, E72FolderId::Root, false, 0,
     0},
    {E72IconId::Rss, "RSS Reader", "RSS-ридер", ActiveAppId::RssReader, E72FolderId::Root, false, 0,
     0},
    {E72IconId::Calc, "Calculator", "Калькул.", ActiveAppId::PocketPim, E72FolderId::Root, false, 0,
     0},
    {E72IconId::Folder, "Converter", "Конвертер", ActiveAppId::PocketPim, E72FolderId::Root, false,
     0, 0},
}};

constexpr std::array<MenuSlot, 4U> kMediaFolder{{
    {E72IconId::Music, "Music", "Музыка", ActiveAppId::MediaPlayer, E72FolderId::Root, false, 0, 0},
    {E72IconId::Maps, "Maps", "Карты", ActiveAppId::OfflineMaps, E72FolderId::Root, false, 0, 0},
    {E72IconId::Clock, "Clock", "Часы", ActiveAppId::PocketPim, E72FolderId::Root, false, 0, 0},
    {E72IconId::SearchGlass, "Search", "Поиск", ActiveAppId::None, E72FolderId::Root, false, 0, 0},
}};

constexpr std::array<MenuSlot, 3U> kGamesFolder{{
    {E72IconId::Games, "Emulators", "Эмуляторы", ActiveAppId::Emulators, E72FolderId::Root, false,
     0, 0},
    {E72IconId::Games, "Arcade", "Аркады", ActiveAppId::NativeGames, E72FolderId::Root, false, 0,
     0},
    {E72IconId::Games, "Roguelike", "Рогалик", ActiveAppId::Roguelike, E72FolderId::Root, false, 0,
     0},
}};

constexpr std::array<MenuSlot, 6U> kControlFolder{{
    {E72IconId::Profiles, "Profiles", "Профили", ActiveAppId::Profiles, E72FolderId::Root, false, 0,
     0},
    {E72IconId::ControlPanel, "Theme", "Тема", ActiveAppId::None, E72FolderId::ControlPanel, false,
     0, 0},
    {E72IconId::ControlPanel, "Effects", "Эффекты", ActiveAppId::None, E72FolderId::ControlPanel,
     false, 0, 0},
    {E72IconId::ControlPanel, "Language", "Язык", ActiveAppId::None, E72FolderId::ControlPanel,
     false, 0, 0},
    {E72IconId::Security, "Security 2FA", "Защита 2FA", ActiveAppId::SecurityVault,
     E72FolderId::Root, false, 0, 0},
    {E72IconId::Terminal, "Shell", "Консоль", ActiveAppId::Shell, E72FolderId::Root, false, 0, 0},
}};

[[nodiscard]] std::span<const MenuSlot> SlotsForFolder(E72FolderId folder) noexcept
{
    switch (folder)
    {
    case E72FolderId::Office:
        return kOfficeFolder;
    case E72FolderId::Media:
        return kMediaFolder;
    case E72FolderId::Games:
        return kGamesFolder;
    case E72FolderId::ControlPanel:
        return kControlFolder;
    default:
        return kRootMenu;
    }
}

[[nodiscard]] e72_ui::AnimRect GridCardRect(std::size_t idx) noexcept
{
    const std::int32_t c = static_cast<std::int32_t>(idx % 4U);
    const std::int32_t r = static_cast<std::int32_t>(idx / 4U);
    constexpr std::array<std::int32_t, 3U> kRowPad{0, 0, 3};
    const std::int32_t rp = (r < 3) ? kRowPad[static_cast<std::size_t>(r)] : 0;
    return {static_cast<std::int16_t>(c * 80 + 1), static_cast<std::int16_t>(24 + r * 62 + 1 + rp),
            78, 64};
}

} // namespace

void DesktopShell::OpenMainMenu(std::uint64_t nowMs) noexcept
{
    m_modalKind = MenuModalKind::None;
    m_activeFolder = E72FolderId::Root;
    m_viewMode = ShellViewMode::MainMenu;
    m_animator.StartMenuOpen(nowMs);
}

void DesktopShell::ActivateMenuSlot(std::size_t index, std::uint64_t nowMs) noexcept
{
    const auto slots = SlotsForFolder(m_activeFolder);
    if (index >= slots.size())
    {
        return;
    }
    const MenuSlot& slot = slots[index];
    if (m_activeFolder == E72FolderId::ControlPanel)
    {
        if (index == 1U)
        {
            CycleE72Theme();
            return;
        }
        if (index == 2U)
        {
            SetThemeEffectsEnabled(!ThemeEffectsEnabled());
            return;
        }
        if (index == 3U)
        {
            ToggleLocale();
            return;
        }
    }
    if (m_activeFolder == E72FolderId::Media && index == 3U)
    {
        m_searchQuery.clear();
        m_searchCursor = 0U;
        m_viewMode = ShellViewMode::UniversalSearch;
        return;
    }
    if (slot.app != ActiveAppId::None)
    {
        OpenApp(slot.app, nowMs);
        return;
    }
    if (slot.folder != E72FolderId::Root)
    {
        const auto cr = GridCardRect(index);
        m_animator.StartFolderZoom(static_cast<std::int16_t>(cr.x + cr.w / 2),
                                   static_cast<std::int16_t>(cr.y + cr.h / 2), true, nowMs);
        m_activeFolder = slot.folder;
        m_homeCursor = 0U;
    }
}

void DesktopShell::HandleMenuInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    const auto slots = SlotsForFolder(m_activeFolder);
    const std::size_t n = slots.size();
    const auto prev = GridCardRect(m_homeCursor);
    const bool isList = (m_menuStyle == E72MenuStyle::List);
    switch (ev.key)
    {
    case ShellKey::Left:
        m_homeCursor = (m_homeCursor == 0U) ? (n - 1U) : (m_homeCursor - 1U);
        m_animator.StartFocusGlide(prev, GridCardRect(m_homeCursor), nowMs);
        return;
    case ShellKey::Right:
        m_homeCursor = (m_homeCursor + 1U) % n;
        m_animator.StartFocusGlide(prev, GridCardRect(m_homeCursor), nowMs);
        return;
    case ShellKey::Up:
        m_homeCursor = isList ? ((m_homeCursor == 0U) ? (n - 1U) : (m_homeCursor - 1U))
                              : ((m_homeCursor >= 4U) ? (m_homeCursor - 4U)
                                                      : ((n - 1U) / 4U * 4U + (m_homeCursor % 4U)));
        if (m_homeCursor >= n)
        {
            m_homeCursor = n - 1U;
        }
        m_animator.StartFocusGlide(prev, GridCardRect(m_homeCursor), nowMs);
        return;
    case ShellKey::Down:
        m_homeCursor =
            isList ? ((m_homeCursor + 1U) % n)
                   : (((m_homeCursor + 4U) < n) ? (m_homeCursor + 4U) : (m_homeCursor % 4U));
        m_animator.StartFocusGlide(prev, GridCardRect(m_homeCursor), nowMs);
        return;
    case ShellKey::Enter:
        ActivateMenuSlot(m_homeCursor, nowMs);
        return;
    case ShellKey::Tab:
        ToggleMenuStyle();
        return;
    case ShellKey::Menu:
        m_modalKind = MenuModalKind::MainMenu;
        m_modalCursor = 0U;
        m_animator.StartPopup(true, nowMs);
        return;
    case ShellKey::Back:
        if (m_activeFolder != E72FolderId::Root)
        {
            m_activeFolder = E72FolderId::Root;
            m_homeCursor = 0U;
            m_animator.StartFolderZoom(160, 117, false, nowMs);
        }
        else
        {
            m_viewMode = ShellViewMode::HomeGrid;
        }
        return;
    case ShellKey::Char:
        if (ev.ascii == ' ')
        {
            m_modalKind = MenuModalKind::MainMenu;
            m_modalCursor = 0U;
            m_animator.StartPopup(true, nowMs);
        }
        else if (ev.ascii == 'h' || ev.ascii == 'H')
        {
            m_taskCursor = 0U;
            m_viewMode = ShellViewMode::TaskSwitcher;
        }
        return;
    default:
        return;
    }
}

void DesktopShell::RenderMainMenu(Rgb565Canvas& canvas) const noexcept
{
    const E72ThemePalette& th = e72_ui::ThemeForId(m_e72Theme);
    const auto slots = SlotsForFolder(m_activeFolder);
    const std::size_t n = slots.size();
    const auto ink = E72Renderer::C565(th.ink);

    if (m_menuStyle == E72MenuStyle::List)
    {
        constexpr std::size_t kVisible = 5U;
        const std::size_t first = (m_homeCursor >= kVisible) ? (m_homeCursor - kVisible + 1U) : 0U;
        for (std::size_t row = 0U; row < std::min(kVisible, n); ++row)
        {
            const std::size_t idx = first + row;
            const std::int32_t ry = 27 + static_cast<std::int32_t>(row) * 36;
            const bool sel = (idx == m_homeCursor);
            if (sel)
            {
                e72_ui::DrawE72SelectionCard(canvas, 2, ry, 307, 36, th);
            }
            E72Renderer::DrawIcon(canvas, slots[idx].icon, E72IconSize::S29, 38, ry + 3);
            if (slots[idx].running)
            {
                E72Renderer::DrawIconRotated(canvas, E72IconId::SwirlBadge, E72IconSize::S16, 80,
                                             ry + 8, m_animator.SwirlAngleDeg());
            }
            static_cast<void>(E72Renderer::DrawText(
                canvas, 103, ry + 24, Tr(slots[idx].en, slots[idx].ru),
                sel ? E72Renderer::C565(0x0000U) : ink, E72FontFace::Title14, 200));
        }
        e72_ui::DrawE72Scrollbar(canvas, th, 311, 27, 183, kVisible, n, first);
        return;
    }

    // Authentic Nokia E72 4x3 Main Menu Grid + Kastor 180ms burst/zoom!
    const std::uint16_t progQ8 = m_animator.MenuIsOpenAnim() ? m_animator.MenuProgressQ8() : 256U;
    const std::uint16_t scaleQ8 =
        static_cast<std::uint16_t>(82U + ((174U * static_cast<std::uint32_t>(progQ8)) >> 8));
    const std::uint8_t alpha = static_cast<std::uint8_t>(std::min<std::uint32_t>(progQ8, 255U));
    const std::uint16_t spreadQ8 =
        static_cast<std::uint16_t>(46U + ((210U * static_cast<std::uint32_t>(progQ8)) >> 8));
    constexpr std::array<std::int32_t, 3U> kLabelOff{59, 61, 64};

    for (std::size_t i = 0U; i < n; ++i)
    {
        const std::int32_t c = static_cast<std::int32_t>(i % 4U);
        const std::int32_t r = static_cast<std::int32_t>(i / 4U);
        const std::int32_t baseX = c * 80;
        const std::int32_t baseY = 24 + r * 62;
        const std::int32_t cx = 160 + (((baseX + 40 - 160) * spreadQ8) >> 8);
        const std::int32_t cy = 117 + (((baseY + 31 - 117) * spreadQ8) >> 8);
        const bool sel = (i == m_homeCursor);
        const bool cardShown = sel && (progQ8 >= 200U);
        if (cardShown)
        {
            const auto target = GridCardRect(i);
            const auto anim = m_animator.CurrentFocusRect(target);
            e72_ui::DrawE72SelectionCard(canvas, anim.x, anim.y, anim.w, anim.h, th, alpha);
        }
        const std::int32_t iconCx = cx + slots[i].dx;
        const std::int32_t iconCy = cy - 8 + 2 * r + slots[i].dy;
        E72Renderer::DrawIconScaled(canvas, slots[i].icon, E72IconSize::S44, iconCx, iconCy,
                                    scaleQ8, alpha);
        if (slots[i].running && progQ8 >= 180U)
        {
            E72Renderer::DrawIconRotated(canvas, E72IconId::SwirlBadge, E72IconSize::S16,
                                         baseX + 65, baseY + 7 + 3 * r, m_animator.SwirlAngleDeg(),
                                         alpha);
        }
        const std::int32_t lblY =
            baseY + kLabelOff[static_cast<std::size_t>(std::min<std::int32_t>(r, 2))];
        E72Renderer::DrawTextCentered(canvas, cx, lblY, Tr(slots[i].en, slots[i].ru),
                                      cardShown ? E72Renderer::C565(0x0000U) : ink,
                                      cardShown ? E72FontFace::Bold13 : E72FontFace::Grid12, 76,
                                      alpha);
    }
}

} // namespace gbx::apps::desktop_shell
