/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   E72PopupViews.cpp
 *
 * Modal popup, option menu, and toast overlay builders for DesktopShell.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include "DesktopShellSerialMonitor.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include "gbx/Foundation/Utf8.hpp"
#include <algorithm>
#include <array>

namespace gbx::apps::desktop_shell
{
namespace
{

using api::user_interface::tree::NodeId;
using api::user_interface::tree::UiBuilder;
using api::user_interface::tree::UiNodeKind;
using api::user_interface::tree::UiSizeMode;
using e72_ui::E72HomeMode;
using e72_ui::E72MenuStyle;

std::array<std::string_view, 6U> g_popupItems{};

} // namespace

void DesktopShell::HandleModalInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    constexpr std::size_t kCount = 6U;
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
    m_modalKind = MenuModalKind::None;
    switch (pick)
    {
    case 0U:
        (m_viewMode == ShellViewMode::MainMenu) ? ActivateMenuSlot(m_homeCursor, nowMs)
                                                : ActivateStandby(m_homeMode, nowMs);
        break;
    case 1U:
        if (m_activeFolder == e72_ui::E72FolderId::ControlPanel)
        {
            m_activeFolder = e72_ui::E72FolderId::Root;
            m_homeCursor = 9U;
        }
        ToggleMenuStyle();
        m_viewMode = ShellViewMode::MainMenu;
        break;
    case 2U:
        SetHomeMode((m_homeMode == E72HomeMode::Business) ? E72HomeMode::Personal
                                                          : E72HomeMode::Business,
                    nowMs);
        m_viewMode = ShellViewMode::HomeGrid;
        break;
    case 3U:
        CycleE72Theme();
        NotifySettingsChanged();
        break;
    case 4U:
        SetThemeEffectsEnabled(!ThemeEffectsEnabled());
        break;
    default:
        ToggleLocale();
        NotifySettingsChanged();
        break;
    }
}

void DesktopShell::BuildModalNodes(UiBuilder& b, NodeId screen) const noexcept
{
    g_popupItems = {{
        Tr("Open", "Открыть"),
        (m_menuStyle == E72MenuStyle::Grid) ? Tr("List view", "Список") : Tr("Grid view", "Сетка"),
        (m_homeMode == E72HomeMode::Business) ? Tr("Personal mode", "Личный режим")
                                              : Tr("Business mode", "Рабочий режим"),
        (m_e72Theme == E72ThemeId::ZodiumGraphite)
            ? Tr("Theme: Graphite", "Тема: Графит")
            : ((m_e72Theme == E72ThemeId::TopazBrown) ? Tr("Theme: Topaz", "Тема: Топаз")
                                                      : Tr("Theme: Silver", "Тема: Серебро")),
        ThemeEffectsEnabled() ? Tr("Effects: On", "Эффекты: Вкл")
                              : Tr("Effects: Off", "Эффекты: Выкл"),
        IsRussian() ? std::string_view{"Language: RU"} : std::string_view{"Language: EN"},
    }};
    const std::int32_t py = 55 + m_animator.PopupOffsetY();
    const NodeId pop =
        b.AddAbsolute(screen, UiNodeKind::PopupMenu, 76, static_cast<std::int16_t>(py), 197, 155);
    auto& pn = b.Tree().Node(pop);
    pn.alpha = m_animator.PopupAlpha();
    pn.i0 = static_cast<std::int32_t>(g_popupItems.size());
    pn.i1 = static_cast<std::int32_t>(m_modalCursor);
    pn.userData = g_popupItems.data();
    // The shell already owns the Select/Cancel bar. Clear its clock for this modal.
    for (auto id = b.Tree().Node(screen).firstChild; id != api::user_interface::tree::kInvalidNode;
         id = b.Tree().Node(id).nextSibling)
    {
        auto& item = b.Tree().Node(id);
        if (item.kind == UiNodeKind::SoftKeyBar)
        {
            item.text1 = {};
        }
    }
}

void DesktopShell::OpenCatalogApp(std::string_view appId, std::uint64_t nowMs) noexcept
{
    if (!appId.empty() && m_liveCtx != nullptr && m_liveCtx->launchGbxPackage != nullptr)
    {
        if (m_liveCtx->launchGbxPackage(m_liveCtx->hostCtx, appId))
            return;
    }
    if (appId == "gbx.telegram" || appId == "gbx.mesh")
        return OpenApp(appId == "gbx.mesh" ? ActiveAppId::MeshCommunicator
                                           : ActiveAppId::TelegramCommunicator,
                       nowMs);
    if (appId == "gbx.ssh")
    {
        OpenApp(ActiveAppId::Terminal, nowMs);
        if (auto* view = ActiveStateAs<views::TerminalView>())
            view->Screen().SetActiveTab(terminal::TerminalTab::SshSession);
        return;
    }
    if (appId == "gbx.books")
        appId = "gbx.reader";
    if (appId == "gbx.totp")
        appId = "gbx.vault";
    for (const auto& entry : views::kApps)
    {
        if (!entry.id.empty() && entry.id == appId)
        {
            OpenApp(entry.app, nowMs);
            if (entry.app != ActiveAppId::Emulators)
                m_activeSubTab = entry.subTab;
            return;
        }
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
    else if (ev.edit.apply && !(ev.key == ShellKey::Backspace && m_searchQuery.empty()))
    {
        std::array<char, kMaxSearchQueryBytes + 1U> text{};
        const auto query = m_searchQuery.view();
        auto length = query.size();
        std::copy_n(query.data(), length, text.data());
        if (ev.edit.apply(ev.edit.context, text.data(), text.size(), length, query.data(), nullptr))
        {
            (void)m_searchQuery.assign({text.data(), length});
            m_searchCursor = 0U;
        }
    }
    else if (ev.key == ShellKey::Backspace)
    {
        const auto v = m_searchQuery.view();
        v.empty() ? (m_viewMode = ShellViewMode::HomeGrid, false)
                  : m_searchQuery.assign(
                        v.substr(0U, foundation::utf8::safe_prefix_length(v, v.size() - 1U)));
        m_searchCursor = 0U;
    }
    else if (ev.key == ShellKey::Char && ev.ascii >= 32 && ev.ascii <= 126)
    {
        static_cast<void>(m_searchQuery.append_char(ev.ascii));
        m_searchCursor = 0U;
    }
    else if ((ev.key == ShellKey::Enter || ev.key == ShellKey::Menu) && n > 0U)
    {
        const auto* e = m_launcher.EntryAt(hits[std::min(m_searchCursor, n - 1U)].catalogIndex);
        OpenCatalogApp(e != nullptr ? e->id : std::string_view{}, nowMs);
    }
}

void DesktopShell::BuildSearchNodes(UiBuilder& b, NodeId body) const noexcept
{
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    auto& pn = b.Tree().Node(paper);
    pn.padX = 4;
    pn.padY = 4;
    pn.gap = 2;
    std::array<launcher::SearchResult, launcher::LauncherModel::kCatalogSize> hits{};
    const std::size_t n = m_launcher.Search(m_searchQuery.view(), hits);
    const auto first = m_searchCursor > 5U ? m_searchCursor - 5U : 0U;
    for (std::size_t i = first; i < std::min(n, first + 6U); ++i)
    {
        const NodeId r = b.AddNode(paper, UiNodeKind::ListRow, 24, UiSizeMode::Fixed);
        auto& rn = b.Tree().Node(r);
        rn.font = api::graphics::e72::E72FontFace::Title16;
        rn.flags |= (i == m_searchCursor) ? api::user_interface::tree::kFlagSelected
                                          : api::user_interface::tree::kFlagDarkBg;
        rn.i0 = 1;
        b.SetTexts(r, m_launcher.TitleFor(hits[i].catalogIndex));
    }
    if (n == 0U)
    {
        const NodeId emp = b.AddNode(paper, UiNodeKind::Label, 24, UiSizeMode::Fixed);
        b.SetTexts(emp, Tr("No matching apps", "Нет совпадений"));
        b.Tree().Node(emp).customColor = 0x4208U;
    }
    b.SetTexts(b.AddNode(body, UiNodeKind::SearchBar, 30, UiSizeMode::Fixed), m_searchQuery.view());
}

} // namespace gbx::apps::desktop_shell
