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

#include "gbx/Applications/BookReader/BookLibraryVfs.hpp"
namespace gbx::apps::desktop_shell::views
{
namespace
{

using namespace books_detail;

bool Persist(DesktopShell& shell, BooksViewState& st) noexcept
{
    if (!st.dirty)
        return true;
    auto* ctx = shell.LiveContext();
    if (!ctx || !ctx->books || !ctx->books->SaveBookmarks(st.engine, st.checkpoint).is_ok())
    {
        st.notice = "Save failed - retry";
        return false;
    }
    st.dirty = false;
    st.notice = {};
    return true;
}

void Navigate(DesktopShell& shell, BooksViewState& st, std::size_t page) noexcept
{
    if (page >= st.engine.GetPageCount())
        return;
    if (!st.engine.GoToPage(page).is_ok())
    {
        st.notice = "Cannot read page";
        return;
    }
    st.dirty = true;
    (void)Persist(shell, st);
}

void HandleChaptersInput(DesktopShell& shell, BooksViewState& st,
                         const ShellInputEvent& ev) noexcept
{
    if (ev.key == ShellKey::Left || ev.key == ShellKey::Right)
    {
        st.tocSubTab = (ev.key == ShellKey::Right) ? 1U : 0U;
        shell.SetActiveCursor(st.liveMode ? 0U : ((st.tocSubTab == 0U) ? 3U : 2U));
        return;
    }
    const std::size_t count =
        st.liveMode
            ? ((st.tocSubTab != 0U) ? st.engine.GetBookmarkCount() : st.engine.GetChapterCount())
            : ((st.tocSubTab != 0U) ? kBookmarks.size() : kChapters.size());
    if (count == 0U)
    {
        return;
    }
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
    if (st.liveMode)
    {
        if (st.tocSubTab != 0U)
        {
            if (const auto bm = st.engine.GetBookmarkAt(idx); bm.has_value())
            {
                Navigate(shell, st, bm->pageIndex);
            }
        }
        else
        {
            if (auto ch = st.engine.GetChapterAt(idx))
                Navigate(shell, st, ch->pageIndex);
        }
        st.tab = kTabPaper;
        return;
    }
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

void HandleLibraryInput(DesktopShell& shell, BooksViewState& st, const ShellInputEvent& ev) noexcept
{
    auto* lib = (shell.LiveContext() != nullptr) ? shell.LiveContext()->books : nullptr;
    const std::size_t count =
        st.liveMode ? (lib != nullptr ? lib->BookCount() : 0U) : kBooks.size();
    if (count == 0U)
    {
        return;
    }
    if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        StepCursor(shell, ev.key, count);
        if (st.liveMode && lib != nullptr)
        {
            lib->MoveCursor(ev.key == ShellKey::Down ? 1 : -1);
        }
    }
    else if (ev.key == ShellKey::Enter)
    {
        const std::size_t idx = std::min(shell.ActiveCursor(), count - 1U);
        if (st.liveMode && lib != nullptr)
        {
            if (!Persist(shell, st))
                return;
            st.hasBookLoaded = false;
            st.notice = {};
            const auto status = lib->OpenBookAt(idx, st.engine, st.stream, st.checkpoint);
            if (status.is_ok() || status.code() == foundation::StatusCode::CheckpointCorrupt)
            {
                if (!status.is_ok())
                    st.notice = "Invalid reading state";
                st.hasBookLoaded = true;
                st.tab = kTabPaper;
            }
            else
                st.notice = "Cannot open book";
            return;
        }
        st.paperPage = kBooks[idx].page;
        st.tab = kTabPaper;
    }
}

void HandleReadingInput(DesktopShell& shell, BooksViewState& st, const ShellInputEvent& ev) noexcept
{
    if (ev.key == ShellKey::Char && (ev.ascii == 't' || ev.ascii == 'T'))
    {
        st.nightMode = !st.nightMode;
        return;
    }
    if (st.liveMode)
    {
        if (!st.hasBookLoaded || st.engine.GetPageCount() == 0U)
        {
            return;
        }
        if (ev.key == ShellKey::Right || ev.key == ShellKey::Down)
        {
            Navigate(shell, st, st.engine.GetCurrentPageIndex() + 1);
        }
        else if ((ev.key == ShellKey::Left || ev.key == ShellKey::Up) &&
                 st.engine.GetCurrentPageIndex())
            Navigate(shell, st, st.engine.GetCurrentPageIndex() - 1);
        else if (ev.key == ShellKey::Char && (ev.ascii == 'b' || ev.ascii == 'B'))
        {
            const auto page = st.engine.GetCurrentPageIndex();
            for (std::size_t i = 0; i < st.engine.GetBookmarkCount(); ++i)
            {
                auto mark = st.engine.GetBookmarkAt(i);
                if (mark && mark->pageIndex == page)
                {
                    (void)st.engine.RemoveBookmark(mark->id);
                    st.dirty = true;
                    if (Persist(shell, st))
                        st.notice = "Bookmark removed";
                    return;
                }
            }
            if (!st.engine.AddBookmark(page, "Bookmark"))
                st.notice = "Bookmarks full";
            else
            {
                st.dirty = true;
                if (Persist(shell, st))
                    st.notice = "Bookmark saved";
            }
        }
        return;
    }
    std::uint16_t& pg = (st.tab == kTabSepia) ? st.sepiaPage : st.paperPage;
    if (ev.key == ShellKey::Right || ev.key == ShellKey::Down)
    {
        pg = static_cast<std::uint16_t>(std::min<std::uint16_t>(pg + 1U, kTotalPages));
    }
    else if (ev.key == ShellKey::Left || ev.key == ShellKey::Up)
    {
        pg = static_cast<std::uint16_t>(std::max<std::uint16_t>(pg > 1U ? pg - 1U : 1U, 1U));
    }
    else if (ev.key == ShellKey::Char && (ev.ascii == 'b' || ev.ascii == 'B'))
    {
        (void)st.engine.AddBookmark(pg, "Bookmark");
    }
}

} // namespace

void InitBooksView(DesktopShell& shell, std::uint64_t) noexcept
{
    auto* st = shell.EmplaceActiveState<BooksViewState>();
    if (auto* ctx = shell.LiveContext(); ctx != nullptr)
    {
        st->liveMode = true;
        st->hasBookLoaded = false;
        if (!ctx->books)
            st->notice = "Library unavailable";
        else if (const auto status = ctx->books->RefreshLibrary();
                 !status.is_ok() && status.code() != foundation::StatusCode::NotFound)
            st->notice = "Cannot read /sd/books";
        shell.SetActiveCursor(0U);
        return;
    }
    (void)st->engine.LoadDocument("The Quiet Channel", kBookSource, 38U, 6U);
    (void)st->engine.AddBookmark(0U, "The girl at the oars");
    st->hasBookLoaded = true;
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
        if (!Persist(shell, *st))
            return;
        shell.ReturnHome();
        return;
    }
    if (ev.key == ShellKey::Tab)
    {
        st->tab = static_cast<std::uint8_t>((st->tab + 1U) % kTabCount);
        shell.SetActiveCursor(
            (!st->liveMode && st->tab == kTabChapters) ? ((st->tocSubTab == 0U) ? 3U : 2U) : 0U);
        return;
    }
    if (st->tab == kTabLibrary)
    {
        HandleLibraryInput(shell, *st, ev);
    }
    else if (st->tab == kTabPaper || st->tab == kTabSepia)
    {
        HandleReadingInput(shell, *st, ev);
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
    st->tab == kTabLibrary ? BuildLibraryNodes(shell, *st, b, body)
                           : ((st->tab == kTabPaper || st->tab == kTabSepia)
                                  ? BuildReadingTabNodes(*st, b, body)
                                  : BuildChaptersTabNodes(shell, *st, b, body));
    if (st->popupOpen)
    {
        const std::array<std::string_view, 1U> items{st->nightMode ? "[x] Night mode"
                                                                   : "[ ] Night mode"};
        AddPopupOverlay(b, body, items, 0U, 4, 156);
    }
}

} // namespace gbx::apps::desktop_shell::views
