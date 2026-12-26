#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

#include <algorithm>
#include <array>

namespace gbx::apps::desktop_shell
{
namespace
{

using api::graphics::e72::E72FontFace;
using api::graphics::e72::E72IconId;
using api::graphics::e72::E72IconSize;
using api::user_interface::tree::kFlagAccent;
using api::user_interface::tree::kFlagActive;
using api::user_interface::tree::kFlagNone;
using api::user_interface::tree::kFlagSelected;
using api::user_interface::tree::NodeId;
using api::user_interface::tree::UiBuilder;
using api::user_interface::tree::UiNodeKind;
using e72_ui::E72FolderId;
using e72_ui::E72MenuStyle;

struct MenuSlot
{
    E72IconId icon;
    std::string_view en;
    std::string_view ru;
    ActiveAppId app;
    E72FolderId folder;
    bool running;
    std::int16_t dx;
    std::int16_t dy;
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
    {E72IconId::Calc, "Calculator", "Калькул.", ActiveAppId::Calculator, E72FolderId::Root, false,
     0, 0},
    {E72IconId::Folder, "Converter", "Конвертер", ActiveAppId::Calculator, E72FolderId::Root, false,
     0, 0},
}};

constexpr std::array<MenuSlot, 4U> kMediaFolder{{
    {E72IconId::Music, "Music", "Музыка", ActiveAppId::MediaPlayer, E72FolderId::Root, false, 0, 0},
    {E72IconId::Maps, "Maps", "Карты", ActiveAppId::OfflineMaps, E72FolderId::Root, false, 0, 0},
    {E72IconId::Clock, "Clock", "Часы", ActiveAppId::Clock, E72FolderId::Root, false, 0, 0},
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
    return {static_cast<std::int16_t>(c * 80 + 1), static_cast<std::int16_t>(26 + r * 62), 78, 61};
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
        const bool officeSub =
            (m_activeFolder == E72FolderId::Office && (index == 1U || index == 5U));
        m_activeSubTab =
            (m_activeFolder == E72FolderId::Root && index == 0U) ? 3U : (officeSub ? 1U : 0U);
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

namespace
{

void AppendMenuListNodes(UiBuilder& b, NodeId body, std::span<const MenuSlot> slots,
                         std::size_t cursor, std::uint16_t swirlDeg, bool ru) noexcept
{
    const std::size_t n = slots.size();
    constexpr std::size_t kVisible = 5U;
    const std::size_t first = (cursor >= kVisible) ? (cursor - kVisible + 1U) : 0U;
    for (std::size_t row = 0U; row < std::min(kVisible, n); ++row)
    {
        const std::size_t idx = first + row;
        const NodeId r = b.AddAbsolute(
            body, UiNodeKind::ListRow, 2,
            static_cast<std::int16_t>(28 + static_cast<std::int32_t>(row) * 36), 307, 36);
        auto& rn = b.Tree().Node(r);
        rn.icon = slots[idx].icon;
        rn.iconSize = E72IconSize::S32;
        rn.font = E72FontFace::Row17;
        rn.i1 = 1;
        rn.angleDeg = swirlDeg;
        rn.flags |= (idx == cursor ? kFlagSelected : kFlagNone) |
                    (slots[idx].running ? kFlagActive : kFlagNone);
        b.SetTexts(r, ru ? slots[idx].ru : slots[idx].en);
    }
    const NodeId sb = b.AddAbsolute(body, UiNodeKind::Scrollbar, 311, 28, 6, 182);
    b.Tree().Node(sb).i0 = static_cast<std::int32_t>(kVisible);
    b.Tree().Node(sb).i1 = static_cast<std::int32_t>(n);
    b.Tree().Node(sb).i2 = static_cast<std::int32_t>(first);
}

} // namespace

void DesktopShell::BuildMainMenuNodes(UiBuilder& b, NodeId body) const noexcept
{
    const auto slots = SlotsForFolder(m_activeFolder);
    const std::size_t n = slots.size();
    if (m_menuStyle == E72MenuStyle::List)
    {
        AppendMenuListNodes(b, body, slots, m_homeCursor, m_animator.SwirlAngleDeg(), IsRussian());
        return;
    }

    const std::uint16_t rawQ8 = m_animator.MenuIsOpenAnim() ? m_animator.MenuProgressQ8() : 256U;
    const std::uint16_t progQ8 = std::max<std::uint16_t>(rawQ8, 200U);
    const std::uint16_t scaleQ8 =
        static_cast<std::uint16_t>(180U + ((76U * static_cast<std::uint32_t>(progQ8)) >> 8));
    const std::uint8_t alpha = static_cast<std::uint8_t>(std::min<std::uint32_t>(progQ8, 255U));
    const std::uint16_t spreadQ8 =
        static_cast<std::uint16_t>(180U + ((76U * static_cast<std::uint32_t>(progQ8)) >> 8));

    if (progQ8 >= 200U)
    {
        const auto cardRect = m_animator.CurrentFocusRect(GridCardRect(m_homeCursor));
        const NodeId card = b.AddAbsolute(body, UiNodeKind::SelectionCard, cardRect.x, cardRect.y,
                                          cardRect.w, cardRect.h);
        if (card != api::user_interface::tree::kInvalidNode)
        {
            b.Tree().Node(card).alpha = alpha;
        }
    }

    for (std::size_t i = 0U; i < n; ++i)
    {
        const auto target = GridCardRect(i);
        const std::int32_t tx = target.x + target.w / 2;
        const std::int32_t ty = target.y + target.h / 2;
        const std::int32_t cx = 160 + (((tx - 160) * spreadQ8) >> 8);
        const std::int32_t cy = 117 + (((ty - 117) * spreadQ8) >> 8);
        const auto rect =
            e72_ui::AnimRect{static_cast<std::int16_t>(cx - target.w / 2),
                             static_cast<std::int16_t>(cy - target.h / 2), target.w, target.h};
        const NodeId item =
            b.AddAbsolute(body, UiNodeKind::MenuGridItem, rect.x, rect.y, rect.w, rect.h);
        auto& mn = b.Tree().Node(item);
        mn.icon = slots[i].icon;
        mn.scaleQ8 = scaleQ8;
        mn.alpha = alpha;
        mn.angleDeg = m_animator.SwirlAngleDeg();
        mn.i0 = slots[i].dx;
        mn.i1 = slots[i].dy;
        mn.flags |= static_cast<std::uint8_t>(
            ((i == m_homeCursor && progQ8 >= 200U) ? (kFlagSelected | kFlagAccent) : kFlagNone) |
            (slots[i].running ? kFlagActive : kFlagNone));
        b.SetTexts(item, Tr(slots[i].en, slots[i].ru));
    }
}

} // namespace gbx::apps::desktop_shell
