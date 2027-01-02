/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellBooksTabs.cpp
 * BookReader library, Paper/Sepia/Night reading tabs, and TOC/bookmarks views.
 */
#include "DesktopShellBooksState.hpp"

#include <algorithm>
#include <array>

#include "gbx/Api/Graphics/E72Renderer.hpp"
#include "gbx/Applications/BookReader/BookLibraryVfs.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views::books_detail
{
namespace
{

using api::graphics::Rgb565Canvas;

void DrawReaderBackdrop(const void* ctx, Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                        std::int32_t w, std::int32_t h) noexcept
{
    const auto mode = reinterpret_cast<std::uintptr_t>(ctx);
    const std::int32_t pageH = std::max<std::int32_t>(h - 21, 16);
    if (mode == 2U)
    {
        return E72Renderer::FillRect(canvas, x, y, w, h, E72Renderer::C565(0x0841U)),
               E72Renderer::FillRect(canvas, x, y + pageH, w, 21, E72Renderer::C565(0x2104U));
    }
    const bool sepia = (mode == 1U);
    E72Renderer::FillRect(canvas, x, y, w, h, E72Renderer::C565(sepia ? 0xBD31U : 0x8410U)),
        E72Renderer::FillRect(canvas, x + 10, y, w - 10, pageH - 1,
                              E72Renderer::C565(sepia ? 0xF75AU : 0xFFFFU)),
        E72Renderer::FillRect(canvas, x + 10, y + pageH - 1, w - 10, 1, E72Renderer::C565(0xAD55U));
    if (sepia)
    {
        const std::int32_t rx = x + w - 26;
        E72Renderer::FillRect(canvas, rx, y, 13, 21, E72Renderer::C565(0xC227U)),
            E72Renderer::FillRect(canvas, rx + 1, y, 1, 18, E72Renderer::C565(0xEAEEU)),
            E72Renderer::FillRect(canvas, rx + 5, y + 18, 3, 3, E72Renderer::C565(0xF75AU));
    }
}
std::array<PixelViewportCallback, 3U> g_readerBgs{
    {{DrawReaderBackdrop, reinterpret_cast<const void*>(0U)},
     {DrawReaderBackdrop, reinterpret_cast<const void*>(1U)},
     {DrawReaderBackdrop, reinterpret_cast<const void*>(2U)}}};
void AddBookLabel(UiBuilder& b, NodeId p, std::int16_t h, E72FontFace f, std::uint16_t col,
                  std::string_view t, std::int16_t fw = 0,
                  E72TextAlign al = E72TextAlign::Start) noexcept
{
    const NodeId n = b.AddNode(p, UiNodeKind::Label, h, UiSizeMode::Fixed);
    auto& nd = b.Tree().Node(n);
    nd.font = f, nd.customColor = col, nd.align = al,
    nd.wMode = (fw > 0) ? UiSizeMode::Fixed : UiSizeMode::Fill, nd.fixedW = fw, b.SetTexts(n, t);
}
void BuildE72ReadingPage(UiBuilder& b, NodeId box, std::string_view heading,
                         const std::array<std::string_view, 6U>& lines, std::size_t page,
                         std::size_t totalPages, std::uint16_t hdrCol,
                         std::uint16_t inkCol) noexcept
{
    const NodeId pb = b.AddNode(box, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    auto& pn = b.Tree().Node(pb);
    pn.padX = 18, pn.padY = 8, pn.gap = 3;
    AddBookLabel(b, pb, 22, E72FontFace::Row17, hdrCol, heading);
    for (const auto line : lines)
    {
        AddBookLabel(b, pb, 17, E72FontFace::Small13, inkCol, line);
    }
    const NodeId foot = b.AddNode(box, UiNodeKind::HStack, 21, UiSizeMode::Fixed);
    if (foot == kInvalidNode || totalPages == 0U)
    {
        return;
    }
    b.Tree().Node(foot).padX = 4;
    std::array<char, 24U> pgBuf{}, pctBuf{};
    const auto pct = (static_cast<std::uint64_t>(page) * 100U + totalPages / 2U) /
                     static_cast<std::uint32_t>(totalPages);
    AddBookLabel(
        b, foot, 21, E72FontFace::Row17, 0xFFFFU,
        foundation::BufferWriter{pgBuf}.write_u64(page).write("/").write_u64(totalPages).view(),
        104);
    AddBookLabel(b, foot, 21, E72FontFace::Row17, 0xFFFFU,
                 foundation::BufferWriter{pctBuf}.write_u64(pct).write("%").view(), 104,
                 E72TextAlign::Center);
}
void AddEmptyRow(UiBuilder& b, NodeId body, std::string_view t0, std::string_view t2 = {}) noexcept
{
    const NodeId row = b.AddNode(body, UiNodeKind::ListRow, 40, UiSizeMode::Fixed);
    b.Tree().Node(row).font = E72FontFace::Row17, b.SetTexts(row, t0, "", t2);
}

} // namespace

void BuildLibraryNodes(const DesktopShell& shell, const BooksViewState& st, UiBuilder& b,
                       NodeId body) noexcept
{
    AddTabStrip(b, body, {"Library", "Paper", "Sepia", "Chapters"}, kTabLibrary);
    AddBookLabel(b, body, 16, E72FontFace::Small13, 0xDEDBU,
                 st.notice.empty() ? "SD:/books/  " : st.notice, 0, E72TextAlign::End);
    const auto* lib = shell.LiveContext() ? shell.LiveContext()->books : nullptr;
    const std::size_t count = lib ? lib->BookCount() : (st.liveMode ? 0U : kBooks.size());
    if (count == 0U)
    {
        return AddEmptyRow(b, body, st.notice.empty() ? "No books in /sd/books" : st.notice,
                           "Place .txt/.epub in /sd/books");
    }
    const std::size_t cur = std::min(shell.ActiveCursor(), count - 1U),
                      vis = std::min<std::size_t>(count, 4U),
                      first = (cur >= vis) ? (cur - vis + 1U) : 0U;
    auto& sc = SharedScratch();
    for (std::size_t v = 0U; v < vis && (first + v) < count; ++v)
    {
        const std::size_t i = first + v;
        const NodeId row = b.AddNode(body, UiNodeKind::ListRow, 38, UiSizeMode::Fixed);
        if (row == kInvalidNode)
        {
            continue;
        }
        auto& rn = b.Tree().Node(row);
        rn.icon = E72IconId::Reader, rn.iconSize = E72IconSize::S24, rn.font = E72FontFace::Row17,
        rn.i0 = 1, rn.i1 = 1, rn.flags |= (i == cur) ? kFlagSelected : kFlagNone;
        if (!lib)
        {
            b.SetTexts(row, kBooks[i].title, kBooks[i].pct, kBooks[i].meta);
            continue;
        }
        const auto* e = lib->BookAt(i);
        std::array<char, 20U> sb{};
        (void)sc.labels[v].assign(e ? foundation::BufferWriter{sb}
                                          .write_u64((e->sizeBytes + 1023U) / 1024U)
                                          .write(" KB")
                                          .view()
                                    : "");
        b.SetTexts(row, e ? e->filename.view() : "", sc.labels[v].view(), e ? e->path.view() : "");
    }
    AddAppScrollbar(b, body, 46, 168, vis, lib ? count : 12U, first);
}

void BuildReadingTabNodes(const BooksViewState& st, UiBuilder& b, NodeId body) noexcept
{
    const bool sepia = (st.tab == kTabSepia), night = sepia && st.nightMode;
    const NodeId ov = b.AddNode(body, UiNodeKind::Overlay, 0, UiSizeMode::Fill);
    const NodeId bg = b.AddNode(ov, UiNodeKind::PixelViewport, 0, UiSizeMode::Fill);
    b.Tree().Node(bg).flags |= kFlagAccent,
        b.Tree().Node(bg).userData = &g_readerBgs[night ? 2U : (sepia ? 1U : 0U)];
    const NodeId box = b.AddNode(ov, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    if (box == kInvalidNode)
    {
        return;
    }
    const std::uint16_t hc = night ? 0xE5AFU : (sepia ? 0x7A85U : 0x38AEU),
                        ic = night ? 0xE6F9U : (sepia ? 0x2923U : 0x2104U);
    if (!st.liveMode)
    {
        return BuildE72ReadingPage(b, box, "Chapter 4 · Signal", sepia ? kSepiaLines : kPaperLines,
                                   sepia ? st.sepiaPage : st.paperPage, kTotalPages, hc, ic);
    }
    if (!st.hasBookLoaded || st.engine.GetPageCount() == 0U)
    {
        const std::array<std::string_view, 6U> e{
            "No book open — place .txt/.epub", "in /sd/books", "", "", "", ""};
        return BuildE72ReadingPage(b, box, "Book Reader", e, 0U, 0U, hc, ic);
    }
    auto& sc = SharedScratch();
    const std::size_t pgIdx = st.engine.GetCurrentPageIndex();
    std::array<std::string_view, 6U> liveLines{};
    PageLines(st.engine.GetPageText(pgIdx), liveLines);
    CopyActiveChapterHeading(st.engine, pgIdx, sc.labels[7U]);
    BuildE72ReadingPage(b, box, st.notice.empty() ? sc.labels[7U].view() : st.notice, liveLines,
                        pgIdx + 1U, st.engine.GetPageCount(), hc, ic);
}

void BuildChaptersTabNodes(const DesktopShell& shell, const BooksViewState& st, UiBuilder& b,
                           NodeId body) noexcept
{
    AddTabStrip(b, body, {"Chapters", "Bookmarks"}, st.tocSubTab);
    const bool marks = (st.tocSubTab != 0U);
    const std::size_t count =
        st.liveMode ? (marks ? st.engine.GetBookmarkCount() : st.engine.GetChapterCount())
                    : (marks ? kBookmarks.size() : kChapters.size());
    if (st.liveMode && count == 0U)
    {
        return AddEmptyRow(b, body, marks ? "No bookmarks saved" : "No chapters found");
    }
    const std::size_t cur = std::min(shell.ActiveCursor(), count - 1U),
                      vis = std::min<std::size_t>(count, 5U),
                      first = (cur >= vis) ? (cur - vis + 1U) : 0U;
    auto& sc = SharedScratch();
    for (std::size_t v = 0U; v < vis && (first + v) < count; ++v)
    {
        const std::size_t i = first + v;
        const NodeId row = b.AddNode(body, UiNodeKind::ListRow, 34, UiSizeMode::Fixed);
        auto& rn = b.Tree().Node(row);
        rn.font = E72FontFace::Row17, rn.i0 = 1, rn.i1 = 0,
        rn.flags |= (i == cur) ? kFlagSelected : kFlagNone;
        if (!st.liveMode)
        {
            const auto& item = marks ? kBookmarks[i] : kChapters[i];
            b.SetTexts(row, item.label, item.pageText);
            continue;
        }
        std::array<char, 12U> pb{};
        const auto bm = marks ? st.engine.GetBookmarkAt(i)
                              : decltype(st.engine.GetBookmarkAt(i)){
                                    foundation::unexpected(foundation::Status{})};
        const auto ch =
            !marks
                ? st.engine.GetChapterAt(i)
                : decltype(st.engine.GetChapterAt(i)){foundation::unexpected(foundation::Status{})};
        const auto pg = bm ? bm->pageIndex : (ch ? ch->pageIndex : 0U);
        (void)sc.labels[v].assign(foundation::BufferWriter{pb}.write_u64(pg + 1U).view());
        b.SetTexts(row, bm ? bm->label.view() : (ch ? ch->title.view() : std::string_view{}),
                   sc.labels[v].view());
    }
    AddAppScrollbar(b, body, 46, 168, vis, st.liveMode ? count : (marks ? count : 15U), first);
}

} // namespace gbx::apps::desktop_shell::views::books_detail
