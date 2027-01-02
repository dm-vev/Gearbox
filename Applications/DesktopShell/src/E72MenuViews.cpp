// Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

#include "DesktopShellMenuDefs.hpp"
#include <algorithm>
#include <array>

namespace gbx::apps::desktop_shell
{
namespace
{

using api::graphics::e72::E72FontFace;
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

using menu_defs::kControlFolder;
using menu_defs::kGamesFolder;
using menu_defs::kMediaFolder;
using menu_defs::kOfficeFolder;
using menu_defs::kRootMenu;
using menu_defs::MenuSlot;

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
    return {static_cast<std::int16_t>(c * 80 + 1),
            static_cast<std::int16_t>(25 + r * 62 + (r == 2 ? 3 : 0)), 78, 64};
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
        if (index == 6U)
        {
            StartWifiPicker(nowMs);
            return;
        }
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
        if (slot.app == ActiveAppId::Emulators)
            return;
        const bool office = m_activeFolder == E72FolderId::Office;
        m_activeSubTab = (m_activeFolder == E72FolderId::Root && index == 0U)
                             ? 3U
                             : (office && index == 5U   ? 2U
                                : office && index == 1U ? 1U
                                                        : 0U);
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
    const bool isList =
        m_menuStyle == E72MenuStyle::List || m_activeFolder == E72FolderId::ControlPanel;
    switch (ev.key)
    {
    case ShellKey::Left:
        m_homeCursor = (m_homeCursor == 0U) ? (n - 1U) : (m_homeCursor - 1U);
        break;
    case ShellKey::Right:
        m_homeCursor = (m_homeCursor + 1U) % n;
        break;
    case ShellKey::Up:
        m_homeCursor = isList ? ((m_homeCursor == 0U) ? (n - 1U) : (m_homeCursor - 1U))
                              : ((m_homeCursor >= 4U) ? (m_homeCursor - 4U)
                                                      : ((n - 1U) / 4U * 4U + (m_homeCursor % 4U)));
        if (m_homeCursor >= n)
        {
            m_homeCursor -= 4U;
        }
        break;
    case ShellKey::Down:
        m_homeCursor =
            isList ? ((m_homeCursor + 1U) % n)
                   : (((m_homeCursor + 4U) < n) ? (m_homeCursor + 4U) : (m_homeCursor % 4U));
        break;
    case ShellKey::Enter:
        ActivateMenuSlot(m_homeCursor, nowMs);
        return;
    case ShellKey::Tab:
        if (m_activeFolder != E72FolderId::ControlPanel)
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
            m_homeCursor = static_cast<std::size_t>(
                std::find_if(kRootMenu.begin(), kRootMenu.end(),
                             [&](const auto& s) { return s.folder == m_activeFolder; }) -
                kRootMenu.begin());
            m_activeFolder = E72FolderId::Root;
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
    if (!isList)
    {
        m_animator.StartFocusGlide(prev, GridCardRect(m_homeCursor), nowMs);
    }
}

namespace
{

void AppendMenuListNodes(UiBuilder& b, NodeId body, std::span<const MenuSlot> slots,
                         const auto& running, std::size_t cursor, std::uint16_t swirlDeg,
                         bool ru) noexcept
{
    const std::size_t n = slots.size();
    constexpr std::size_t kVisible = 5U;
    const std::size_t first = (cursor >= kVisible) ? (cursor - kVisible + 1U) : 0U;
    for (std::size_t row = 0U; row < std::min(kVisible, n); ++row)
    {
        const std::size_t idx = first + row;
        const NodeId r = b.AddAbsolute(
            body, UiNodeKind::ListRow, 2,
            static_cast<std::int16_t>(27 + static_cast<std::int32_t>(row) * 36), 307, 36);
        auto& rn = b.Tree().Node(r);
        rn.icon = slots[idx].icon;
        rn.iconSize = E72IconSize::S32;
        rn.font = E72FontFace::Row17;
        rn.i1 = 3; // E72 menu layout, distinct from app rows and avatars.
        rn.angleDeg = swirlDeg;
        rn.flags |= (idx == cursor ? kFlagSelected : kFlagNone) |
                    (running(slots[idx]) ? kFlagActive : kFlagNone);
        b.SetTexts(r, ru ? slots[idx].ru : slots[idx].en);
    }
    const NodeId sb = b.AddAbsolute(body, UiNodeKind::Scrollbar, 311, 27, 6, 183);
    b.Tree().Node(sb).i0 = static_cast<std::int32_t>(kVisible);
    b.Tree().Node(sb).i1 = static_cast<std::int32_t>(n);
    b.Tree().Node(sb).i2 = static_cast<std::int32_t>(first);
}

void AppendSettings(const DesktopShell& sh, UiBuilder& b, NodeId body) noexcept
{
    const auto& profile = sh.Profiles().ActivePolicy();
    const std::array<std::string_view, kControlFolder.size()> values{
        sh.IsRussian() ? profile.nameRu : profile.nameEn,
        menu_defs::kThemeNames[static_cast<std::size_t>(sh.E72Theme())],
        sh.ThemeEffectsEnabled() ? sh.Tr("On", "Вкл.") : sh.Tr("Off", "Выкл."),
        sh.Tr("English", "Русский"),
        sh.Tr("Open", "Открыть"),
        sh.Tr("Open", "Открыть"),
        sh.Security().m_oobe.m_wifiSsid.empty() ? sh.Tr("Open", "Открыть")
                                                : sh.Security().m_oobe.m_wifiSsid.view()};
    const auto cursor = sh.HomeSelection();
    const auto first = cursor > 2 ? cursor - 2 : 0;
    for (int i = 0; i < 3; ++i)
    {
        const auto idx = first + i;
        const auto& slot = kControlFolder[idx];
        const auto id = b.AddAbsolute(body, UiNodeKind::SettingRow, 2,
                                      static_cast<std::int16_t>(27 + 61 * i), 307, 60);
        auto& node = b.Tree().Node(id);
        node.flags |= kFlagAccent;
        if (idx == cursor)
        {
            node.flags |= kFlagSelected;
        }
        b.SetTexts(id, sh.Tr(slot.en, slot.ru), values[idx]);
    }
    auto& bar = b.Tree().Node(b.AddAbsolute(body, UiNodeKind::Scrollbar, 311, 27, 6, 183));
    bar.i0 = 3;
    bar.i1 = static_cast<int>(kControlFolder.size());
    bar.i2 = static_cast<int>(first);
}
} // namespace

void DesktopShell::BuildMainMenuNodes(UiBuilder& b, NodeId body) const noexcept
{
    menu_defs::ConfigureHeader(b.Tree());
    if (m_activeFolder == E72FolderId::ControlPanel)
    {
        return AppendSettings(*this, b, body);
    }
    const auto slots = SlotsForFolder(m_activeFolder);
    const auto running = [&](const MenuSlot& slot)
    {
        if (!m_liveCtx)
        {
            return slot.running;
        }
        const auto active = [&](const MenuSlot& entry)
        {
            return entry.app != ActiveAppId::None &&
                   std::find(m_recentApps.begin(), m_recentApps.end(), entry.app) !=
                       m_recentApps.end();
        };
        if (slot.app != ActiveAppId::None || slot.folder == E72FolderId::Root)
        {
            return active(slot);
        }
        const auto children = SlotsForFolder(slot.folder);
        return std::any_of(children.begin(), children.end(), active);
    };
    const auto n = slots.size();
    if (m_menuStyle == E72MenuStyle::List)
    {
        AppendMenuListNodes(b, body, slots, running, m_homeCursor, m_animator.SwirlAngleDeg(),
                            IsRussian());
        return;
    }

    const int q = m_animator.MenuProgressQ8();
    const auto scaleQ8 = static_cast<std::uint16_t>(82 + ((174 * q + 128) >> 8));
    const auto alpha = static_cast<std::uint8_t>((255 * q + 128) >> 8);
    const int spread = 46 + ((210 * q + 128) >> 8);
    const auto scale = [=](int v) { return (v * scaleQ8 + 128) >> 8; };
    // Paint the focus behind all icons, including the departing selection during glides.
    for (std::size_t j = 0; j <= n; ++j)
    {
        const auto i = j == 0 ? m_homeCursor : j - 1;
        const int row = static_cast<int>(i / 4);
        const int cx = 160 + (((static_cast<int>(i % 4) * 80 - 120) * spread + 128) >> 8);
        const int cy = 117 + (((row * 62 - 62) * spread + 128) >> 8);
        if (j == 0)
        {
            const auto card = m_animator.CurrentFocusRect(GridCardRect(i));
            const auto id =
                q == 256
                    ? b.AddAbsolute(body, UiNodeKind::SelectionCard, card.x, card.y, card.w, card.h)
                    : b.AddAbsolute(body, UiNodeKind::SelectionCard, cx - scale(39),
                                    cy - scale(row == 2 ? 27 : 30), scale(78), scale(64));
            b.Tree().Node(id).alpha = alpha;
            continue;
        }
        const auto item = b.AddAbsolute(body, UiNodeKind::MenuGridItem, cx - 40, cy - 31, 80, 62);
        auto& mn = b.Tree().Node(item);
        mn.i2 = row;
        mn.icon = slots[i].icon;
        mn.scaleQ8 = scaleQ8;
        mn.alpha = alpha;
        mn.angleDeg = m_animator.SwirlAngleDeg();
        mn.i0 = slots[i].dx;
        mn.i1 = slots[i].dy;
        mn.flags |= static_cast<std::uint8_t>(
            ((i == m_homeCursor) ? (kFlagSelected | kFlagAccent) : kFlagNone) |
            (running(slots[i]) ? kFlagActive : kFlagNone));
        b.SetTexts(item, Tr(slots[i].en, slots[i].ru));
    }
}

} // namespace gbx::apps::desktop_shell
