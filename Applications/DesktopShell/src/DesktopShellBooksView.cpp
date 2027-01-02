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
#include "gbx/Applications/NativeGames/ArcadeSavePersistence.hpp"
#include "gbx/Applications/Roguelike/DungeonSavePersistence.hpp"
#include "gbx/Applications/Terminal/Vt100TerminalCore.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

constexpr std::array<std::string_view, 8U> kSshTermLines{"ops@bridge:~$ systemctl status relay",
                                                         "* relay.service - Gearbox6 relay",
                                                         "Loaded: loaded (enabled)",
                                                         "Active: active (running) 2h 14min",
                                                         "Main PID: 418 (relay)",
                                                         "15:52:01 bridge relay[418]: started",
                                                         "18:06:01 bridge relay[418]: link up",
                                                         "ops@bridge:~$ _"};
constexpr std::array<std::string_view, 8U> kUartTermLines{
    "ESP-ROM:esp32s3-20210327", "[INF] Gearbox6 r0.4 boot", "[INF] PSRAM 8MB ok",
    "[INF] SD mounted 32GB",    "[INF] SX1262 EU868 ok",    "[INF] RX 868.1 MHz  SF7  BW125",
    "[WRN] RSSI -114 dBm",      "[INF] Packet 418 received"};

using namespace books_detail;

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
                (void)st.engine.GoToPage(bm->pageIndex);
            }
        }
        else
        {
            (void)st.engine.GoToChapter(idx);
        }
        const auto pg = static_cast<std::uint16_t>(st.engine.GetCurrentPageIndex() + 1U);
        st.paperPage = pg;
        st.sepiaPage = pg;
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
            std::array<std::uint8_t, 256U> bmk{};
            if (lib->OpenBookAt(idx, st.engine, st.rawBuf, st.parsedBuf, bmk).is_ok())
            {
                st.hasBookLoaded = true;
                const auto pg = static_cast<std::uint16_t>(st.engine.GetCurrentPageIndex() + 1U);
                st.paperPage = pg;
                st.sepiaPage = pg;
                st.tab = kTabPaper;
            }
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
            (void)st.engine.NextPage();
        }
        else if (ev.key == ShellKey::Left || ev.key == ShellKey::Up)
        {
            (void)st.engine.PrevPage();
        }
        else if (ev.key == ShellKey::Char && (ev.ascii == 'b' || ev.ascii == 'B'))
        {
            (void)st.engine.AddBookmark(st.engine.GetCurrentPageIndex(), "Bookmark");
            if (auto* ctx = shell.LiveContext(); ctx != nullptr && ctx->books != nullptr)
            {
                std::array<std::uint8_t, 256U> bmk{};
                (void)ctx->books->SaveBookmarks(st.engine, bmk);
            }
        }
        const auto pg = static_cast<std::uint16_t>(st.engine.GetCurrentPageIndex() + 1U);
        st.paperPage = pg;
        st.sepiaPage = pg;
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
    if (auto* ctx = shell.LiveContext(); ctx != nullptr && ctx->books != nullptr)
    {
        st->liveMode = true;
        st->hasBookLoaded = false;
        (void)ctx->books->RefreshLibrary();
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
    st->tab == kTabLibrary ? BuildLibraryNodes(shell, b, body)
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

void BuildTerminalNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* term = shell.ActiveStateAs<terminal::Vt100TerminalCore>();
    auto& sc = SharedScratch();
    const std::uint8_t tab =
        (term != nullptr) ? static_cast<std::uint8_t>(term->GetActiveTab()) % 3U : 0U;
    AddTabStrip(b, body, {"Local", "SSH", "UART"}, tab);
    const NodeId pane = b.AddNode(body, UiNodeKind::TerminalPane, 0, UiSizeMode::Fill);
    if (pane == api::user_interface::tree::kInvalidNode)
    {
        return;
    }
    auto& pn = b.Tree().Node(pane);
    pn.i1 = 1;
    const bool liveTerm =
        (shell.LiveContext() != nullptr && shell.LiveContext()->terminal != nullptr);
    if (!liveTerm && (tab == 1U || tab == 2U))
    {
        pn.userData = (tab == 1U) ? kSshTermLines.data() : kUartTermLines.data();
        pn.i0 = 8;
        return;
    }
    if (term == nullptr)
    {
        return;
    }
    const std::size_t off = term->GetScrollOffset();
    const std::size_t usable =
        std::min<std::size_t>(term->GetTotalLines(), terminal::Vt100TerminalCore::kRows);
    const std::size_t rows = (usable > off) ? std::min<std::size_t>(usable - off, 8U) : 0U;
    for (std::size_t r = 0U; r < rows; ++r)
    {
        std::array<char, 52U> buf{};
        std::size_t len = 0U;
        for (std::size_t c = 0U; c < terminal::Vt100TerminalCore::kColumns; ++c)
        {
            const auto cell = term->GetCell(off + (rows - 1U - r), c);
            const char32_t g = cell.has_value() ? cell.value().GetGlyph() : U' ';
            buf[c] = (g >= 32U && g <= 126U) ? static_cast<char>(g) : ' ';
            len = (buf[c] != ' ') ? (c + 1U) : len;
        }
        (void)sc.lines[r].assign({buf.data(), len});
        sc.lineViews[r] = sc.lines[r].view();
    }
    pn.userData = sc.lineViews.data();
    pn.i0 = static_cast<std::int32_t>(rows);
}

void SyncEmulatorBests(const DesktopShell& sh, bool isArcade, std::uint32_t sc, std::uint32_t au,
                       std::uint16_t fl, std::uint16_t lv, native_games::ArcadeHighScores& arc,
                       roguelike::DungeonBestRun& dg) noexcept
{
    auto* c = sh.LiveContext();
    if (isArcade && sc > arc.breakoutBest)
    {
        arc.breakoutBest = sc;
        (c && c->arcadePort)
            ? (void)native_games::ArcadeSavePersistence::SaveScores(arc, *c->arcadePort)
            : void();
    }
    else if (!isArcade && (fl > dg.maxDepth || lv > dg.maxLevel || au > dg.maxGold))
    {
        dg = {std::max(dg.maxDepth, fl), std::max(dg.maxLevel, lv), std::max(dg.maxGold, au)};
        (c && c->dungeonPort)
            ? (void)roguelike::DungeonSavePersistence::SaveBestRun(dg, *c->dungeonPort)
            : void();
    }
}

} // namespace gbx::apps::desktop_shell::views
