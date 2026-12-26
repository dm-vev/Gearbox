/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellBooksView.cpp
 * BookReader lifecycle, page navigation, Back dismissal, and Night mode popup.
 */
#include "DesktopShellBooksState.hpp"

#include <algorithm>
#include <array>

namespace gbx::apps::desktop_shell::views
{
namespace
{

using namespace books_detail;

void HandleChaptersInput(DesktopShell& shell, BooksViewState& st,
                         const ShellInputEvent& ev) noexcept
{
    if (ev.key == ShellKey::Left || ev.key == ShellKey::Right)
    {
        st.tocSubTab = (ev.key == ShellKey::Right) ? 1U : 0U;
        shell.SetActiveCursor((st.tocSubTab == 0U) ? 3U : 2U);
        return;
    }
    const std::size_t count = (st.tocSubTab != 0U) ? kBookmarks.size() : kChapters.size();
    if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        StepCursor(shell, ev.key, count);
        return;
    }
    if (ev.key != ShellKey::Enter)
    {
        return;
    }
    const std::size_t idx = std::min(shell.ActiveCursor(), count - 1U);
    const std::uint16_t pg = (st.tocSubTab != 0U) ? kBookmarks[idx].page : kChapters[idx].page;
    if (pg == kSepiaPage)
    {
        st.sepiaPage = pg;
        st.tab = kTabSepia;
    }
    else
    {
        st.paperPage = pg;
        st.tab = kTabPaper;
    }
}

} // namespace

void InitBooksView(DesktopShell& shell, std::uint64_t) noexcept
{
    auto* st = shell.EmplaceActiveState<BooksViewState>();
    (void)st->engine.LoadDocument("The Quiet Channel", kBookSource, 38U, 6U);
    (void)st->engine.AddBookmark(0U, "The girl at the oars");
    shell.SetActiveCursor(0U);
}

void HandleBooksInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t) noexcept
{
    auto* st = shell.ActiveStateAs<BooksViewState>();
    if (st == nullptr)
    {
        return;
    }
    if (ev.key == ShellKey::Menu ||
        (ev.key == ShellKey::Char && (ev.ascii == 'o' || ev.ascii == 'O')))
    {
        st->popupOpen = !st->popupOpen;
        return;
    }
    if (st->popupOpen)
    {
        if (ev.key == ShellKey::Enter)
        {
            st->nightMode = !st->nightMode;
            st->tab = kTabSepia;
            st->popupOpen = false;
        }
        else if (ev.key == ShellKey::Back || ev.key == ShellKey::Backspace)
        {
            st->popupOpen = false;
        }
        return;
    }
    if (ev.key == ShellKey::Back)
    {
        shell.ReturnHome();
        return;
    }
    if (ev.key == ShellKey::Tab)
    {
        st->tab = static_cast<std::uint8_t>((st->tab + 1U) % kTabCount);
        shell.SetActiveCursor((st->tab == kTabChapters) ? ((st->tocSubTab == 0U) ? 3U : 2U) : 0U);
        return;
    }
    if (st->tab == kTabLibrary)
    {
        if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
        {
            StepCursor(shell, ev.key, kBooks.size());
        }
        else if (ev.key == ShellKey::Enter)
        {
            st->paperPage = kBooks[std::min(shell.ActiveCursor(), kBooks.size() - 1U)].page;
            st->tab = kTabPaper;
        }
    }
    else if (st->tab == kTabPaper || st->tab == kTabSepia)
    {
        std::uint16_t& pg = (st->tab == kTabSepia) ? st->sepiaPage : st->paperPage;
        if (ev.key == ShellKey::Right || ev.key == ShellKey::Down)
        {
            pg = static_cast<std::uint16_t>(std::min<std::uint16_t>(pg + 1U, kTotalPages));
        }
        else if (ev.key == ShellKey::Left || ev.key == ShellKey::Up)
        {
            pg = static_cast<std::uint16_t>(std::max<std::uint16_t>(pg > 1U ? pg - 1U : 1U, 1U));
        }
        else if (ev.key == ShellKey::Char && (ev.ascii == 't' || ev.ascii == 'T'))
        {
            st->nightMode = !st->nightMode;
        }
    }
    else
    {
        HandleChaptersInput(shell, *st, ev);
    }
}

void BuildBooksNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* st = shell.ActiveStateAs<BooksViewState>();
    if (st == nullptr)
    {
        return;
    }
    if (st->tab == kTabLibrary)
    {
        BuildLibraryNodes(shell, b, body);
    }
    else if (st->tab == kTabPaper || st->tab == kTabSepia)
    {
        BuildReadingTabNodes(*st, b, body);
    }
    else
    {
        BuildChaptersTabNodes(shell, *st, b, body);
    }
    if (st->popupOpen)
    {
        const std::array<std::string_view, 1U> items{st->nightMode ? "[x] Night mode"
                                                                   : "[ ] Night mode"};
        AddPopupOverlay(b, body, items, 0U, 4, 156);
    }
}

} // namespace gbx::apps::desktop_shell::views
