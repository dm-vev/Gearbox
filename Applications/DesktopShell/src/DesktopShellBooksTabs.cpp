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

void DrawSepiaBackdrop(const void*, Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                       std::int32_t w, std::int32_t h) noexcept
{
    E72Renderer::FillRect(canvas, x, y, w, h, E72Renderer::C565(0xF75AU));
    if (h >= 24)
    {
        E72Renderer::FillRoundGradV(canvas, x, y + h - 22, w, 22, 0, E72Renderer::C565(0xF75AU),
                                    E72Renderer::C565(0xDE75U));
        E72Renderer::FillRect(canvas, x, y + h - 22, w, 1, E72Renderer::C565(0xCD93U));
    }
    const std::int32_t rx = x + w - 26;
    E72Renderer::FillRect(canvas, rx, y, 13, 21, E72Renderer::C565(0xC227U));
    E72Renderer::FillRect(canvas, rx + 1, y, 1, 18, E72Renderer::C565(0xEAEEU));
    E72Renderer::FillRect(canvas, rx + 5, y + 18, 3, 3, E72Renderer::C565(0xF75AU));
}

PixelViewportCallback g_sepiaBackdrop{DrawSepiaBackdrop, nullptr};

void BuildReadingBody(UiBuilder& b, NodeId box, const std::array<std::string_view, 6U>& lines,
                      std::uint16_t page, std::uint16_t hdrCol, std::uint16_t inkCol,
                      bool accentBar) noexcept
{
    if (const NodeId h = b.AddNode(box, UiNodeKind::Label, 16, UiSizeMode::Fixed);
        h != kInvalidNode)
    {
        b.Tree().Node(h).font = E72FontFace::Bold14;
        b.Tree().Node(h).customColor = hdrCol;
        b.SetTexts(h, "Chapter 4 · Signal");
    }
    if (const NodeId d = b.AddNode(box, UiNodeKind::DottedDivider, 2, UiSizeMode::Fixed);
        d != kInvalidNode)
    {
        b.Tree().Node(d).wMode = UiSizeMode::Fill;
    }
    for (const auto line : lines)
    {
        if (const NodeId ln = b.AddNode(box, UiNodeKind::Label, 18, UiSizeMode::Fixed);
            ln != kInvalidNode)
        {
            b.Tree().Node(ln).font = E72FontFace::Title16;
            b.Tree().Node(ln).customColor = inkCol;
            b.SetTexts(ln, line);
        }
    }
    const NodeId foot = b.AddNode(box, UiNodeKind::HStack, 20, UiSizeMode::Fixed);
    if (foot == kInvalidNode)
    {
        return;
    }
    if (const NodeId bar = b.AddNode(foot, UiNodeKind::ProgressBar, 14, UiSizeMode::Fixed);
        bar != kInvalidNode)
    {
        auto& bn = b.Tree().Node(bar);
        bn.wMode = UiSizeMode::Fill;
        bn.i0 = static_cast<std::int32_t>(page);
        bn.i1 = static_cast<std::int32_t>(kTotalPages);
        bn.flags |= accentBar ? kFlagAccent : kFlagNone;
    }
    if (const NodeId pg = b.AddNode(foot, UiNodeKind::Label, 20, UiSizeMode::Fixed);
        pg != kInvalidNode)
    {
        auto& pn = b.Tree().Node(pg);
        pn.wMode = UiSizeMode::Fixed;
        pn.fixedW = 104;
        pn.font = E72FontFace::Small13;
        pn.align = E72TextAlign::End;
        pn.customColor = inkCol;
        const std::uint32_t pct = (static_cast<std::uint32_t>(page) * 100U + kTotalPages / 2U) /
                                  static_cast<std::uint32_t>(kTotalPages);
        std::array<char, 24U> pBuf{};
        foundation::BufferWriter pw{pBuf};
        pw.write_u64(page)
            .write(" / ")
            .write_u64(kTotalPages)
            .write(" · ")
            .write_u64(pct)
            .write("%");
        b.SetTexts(pg, pw.view());
    }
}

} // namespace

void BuildLibraryNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    AddTabStrip(b, body, {"Library", "Paper", "Sepia", "Chapters"}, kTabLibrary);
    if (const NodeId hdr = b.AddNode(body, UiNodeKind::Label, 16, UiSizeMode::Fixed);
        hdr != kInvalidNode)
    {
        auto& hn = b.Tree().Node(hdr);
        hn.font = E72FontFace::Small13;
        hn.align = E72TextAlign::End;
        hn.customColor = 0xDEDBU;
        b.SetTexts(hdr, "SD:/books/  ");
    }
    const auto* lib = (shell.LiveContext() != nullptr) ? shell.LiveContext()->books : nullptr;
    const bool liveLib = (lib != nullptr && lib->BookCount() > 0U);
    const std::size_t count = liveLib ? lib->BookCount() : kBooks.size();
    const std::size_t cur = std::min(shell.ActiveCursor(), count - 1U);
    const std::size_t vis = std::min<std::size_t>(count, 4U);
    const std::size_t first = (cur >= vis) ? (cur - vis + 1U) : 0U;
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
        rn.icon = E72IconId::Reader;
        rn.iconSize = E72IconSize::S24;
        rn.font = E72FontFace::Row17;
        rn.i0 = 1;
        rn.i1 = 1;
        rn.flags |= (i == cur) ? kFlagSelected : kFlagNone;
        if (liveLib)
        {
            const auto* entry = lib->BookAt(i);
            std::array<char, 20U> szBuf{};
            const std::string_view szText = (entry != nullptr)
                                                ? foundation::BufferWriter{szBuf}
                                                      .write_u64((entry->sizeBytes + 1023U) / 1024U)
                                                      .write(" KB")
                                                      .view()
                                                : "";
            (void)sc.labels[v].assign(szText);
            b.SetTexts(row, entry != nullptr ? entry->filename.view() : "", sc.labels[v].view(),
                       entry != nullptr ? entry->path.view() : "");
        }
        else
        {
            b.SetTexts(row, kBooks[i].title, kBooks[i].pct, kBooks[i].meta);
        }
    }
    auto& sb = b.Tree().Node(b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, 46, 6, 168));
    sb.i0 = static_cast<std::int32_t>(vis);
    sb.i1 = static_cast<std::int32_t>(liveLib ? count : 12U);
    sb.i2 = static_cast<std::int32_t>(first);
}

void BuildReadingTabNodes(const BooksViewState& st, UiBuilder& b, NodeId body) noexcept
{
    const bool sepia = (st.tab == kTabSepia);
    const bool night = sepia && st.nightMode;
    AddTabStrip(b, body, {"Library", "Paper", "Sepia", "Chapters"}, st.tab, !night);
    NodeId box = kInvalidNode;
    if (night)
    {
        box = b.AddNode(body, UiNodeKind::Panel, 0, UiSizeMode::Fill);
        if (box != kInvalidNode)
        {
            b.Tree().Node(box).flags |= kFlagDarkBg;
            b.Tree().Node(box).alpha = 255U;
        }
    }
    else if (sepia)
    {
        const NodeId ov = b.AddNode(body, UiNodeKind::Overlay, 0, UiSizeMode::Fill);
        if (const NodeId bg = b.AddNode(ov, UiNodeKind::PixelViewport, 0, UiSizeMode::Fill);
            bg != kInvalidNode)
        {
            b.Tree().Node(bg).flags |= kFlagAccent;
            b.Tree().Node(bg).userData = &g_sepiaBackdrop;
        }
        box = b.AddNode(ov, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    }
    else
    {
        box = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    }
    if (box == kInvalidNode)
    {
        return;
    }
    auto& bn = b.Tree().Node(box);
    bn.padX = 12;
    bn.padY = 4;
    bn.gap = 2;
    const std::uint16_t pg = sepia ? st.sepiaPage : st.paperPage;
    static constexpr std::array<std::string_view, 6U> kAltLines{
        "Morning mist clung to the breakwater.", "Far north, the beacon blinked twice.",
        "Mara logged the frequency in pencil.",  "144.800 MHz — APRS packet clear.",
        "She zipped her parka and stepped out",  "onto the wet timber of the jetty."};
    const auto& lines = (pg != kPaperPage && pg != kSepiaPage && (pg % 3U) == 0U)
                            ? kAltLines
                            : (sepia ? kSepiaLines : kPaperLines);
    BuildReadingBody(b, box, lines, pg, night ? 0xE5AFU : (sepia ? 0x7A85U : 0x51AEU),
                     night ? 0xE6F9U : (sepia ? 0x2923U : 0x20E4U), sepia);
}

void BuildChaptersTabNodes(const DesktopShell& shell, const BooksViewState& st, UiBuilder& b,
                           NodeId body) noexcept
{
    AddTabStrip(b, body, {"Chapters", "Bookmarks"}, st.tocSubTab);
    const bool marks = (st.tocSubTab != 0U);
    const std::size_t count = marks ? kBookmarks.size() : kChapters.size();
    const std::size_t cur = std::min(shell.ActiveCursor(), count - 1U);
    for (std::size_t i = 0U; i < count; ++i)
    {
        const auto& item = marks ? kBookmarks[i] : kChapters[i];
        const NodeId row = b.AddNode(body, UiNodeKind::ListRow, 34, UiSizeMode::Fixed);
        if (row == kInvalidNode)
        {
            continue;
        }
        auto& rn = b.Tree().Node(row);
        rn.font = E72FontFace::Row17;
        rn.i0 = 1;
        rn.i1 = 0;
        rn.flags |= (i == cur) ? kFlagSelected : kFlagNone;
        b.SetTexts(row, item.label, item.pageText);
    }
    auto& sb = b.Tree().Node(b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, 46, 6, 168));
    sb.i0 = static_cast<std::int32_t>(count);
    sb.i1 = marks ? static_cast<std::int32_t>(count) : 15;
    sb.i2 = 0;
}

} // namespace gbx::apps::desktop_shell::views::books_detail
