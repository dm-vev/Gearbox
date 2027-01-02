/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellBooksState.hpp
 *
 * Internal state holder for the desktop shell Book Reader view.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <array>
#include <cstdint>
#include <string_view>

#include "gbx/Applications/BookReader/BookReaderEngine.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views::books_detail
{

using namespace api::graphics::e72;
using namespace api::user_interface::tree;
using book_reader::BookReaderEngine;

inline constexpr std::uint8_t kTabLibrary = 0U;
inline constexpr std::uint8_t kTabPaper = 1U;
inline constexpr std::uint8_t kTabSepia = 2U;
inline constexpr std::uint8_t kTabChapters = 3U;
inline constexpr std::uint8_t kTabCount = 4U;
inline constexpr std::uint16_t kTotalPages = 218U;
inline constexpr std::uint16_t kPaperPage = 42U;
inline constexpr std::uint16_t kSepiaPage = 43U;

struct LibraryBook
{
    std::string_view title;
    std::string_view meta;
    std::string_view pct;
    std::uint16_t page;
};

inline constexpr std::array<LibraryBook, 4U> kBooks{{
    {"The Quiet Channel", "Ada Vale · EPUB", "19%", 42U},
    {"The Lost World", "Arthur Conan Doyle · TXT", "64%", 140U},
    {"Coastal Atlas", "E. Marsh · PDF", "38%", 83U},
    {"The Time Machine", "H. G. Wells · EPUB", "87%", 190U},
}};

struct TocEntry
{
    std::string_view label;
    std::string_view pageText;
    std::uint16_t page;
};

inline constexpr std::array<TocEntry, 5U> kChapters{{
    {"Chapter 1 · Landfall", "1", 1U},
    {"Chapter 2 · The Keeper", "14", 14U},
    {"Chapter 3 · Low Water", "28", 28U},
    {"Chapter 4 · Signal", "42", 42U},
    {"Chapter 5 · The Crossing", "55", 55U},
}};

inline constexpr std::array<TocEntry, 3U> kBookmarks{{
    {"The harbour bell", "9", 9U},
    {"An old chart", "31", 31U},
    {"The girl at the oars", "43", 43U},
}};

inline constexpr std::array<std::string_view, 6U> kPaperLines{
    "At dusk the radio woke. Three short",  "notes, a pause, then three more.",
    "Mara set her mug on the chart.",       "No ship had called the island in six",
    "years. She turned the dial until the", "voice came through the static."};

inline constexpr std::array<std::string_view, 6U> kSepiaLines{
    "\"Leave the light off,\" said the girl.", "\"I still know the way home.\"",
    "Mara pressed her face to the glass.",     "A boat slipped past the reef, just",
    "where the old channel used to be.",       "She knew the sound of those oars."};

inline constexpr std::string_view kBookSource =
    "# Landfall\nAt dusk the radio woke.\n# Signal\nMara pressed her face to the glass.\n";

struct BooksViewState
{
    BookReaderEngine engine{};
    std::array<std::uint8_t, 8192U> rawBuf{};
    std::array<char, 8192U> parsedBuf{};
    std::uint8_t tab{kTabLibrary};
    std::uint8_t tocSubTab{0U};
    std::uint16_t paperPage{kPaperPage};
    std::uint16_t sepiaPage{kSepiaPage};
    bool nightMode{false};
    bool popupOpen{false};
    bool liveMode{false};
    bool hasBookLoaded{false};
};

inline void WrapPageLines(std::string_view text, ViewScratch& sc,
                          std::array<std::string_view, 6U>& out) noexcept
{
    out.fill({});
    std::size_t row = 0U, pos = 0U;
    while (pos < text.size() && row < 6U)
    {
        const std::size_t nl = text.find('\n', pos);
        const std::size_t segEnd = (nl == std::string_view::npos) ? text.size() : nl;
        const std::size_t take = std::min<std::size_t>(segEnd - pos, 38U);
        (void)sc.lines[row].assign(text.substr(pos, take));
        out[row] = sc.lines[row].view();
        ++row;
        pos += take;
        if (nl != std::string_view::npos && pos == nl)
        {
            ++pos;
        }
    }
}

inline void CopyActiveChapterHeading(const BookReaderEngine& eng, std::size_t pageIdx,
                                     foundation::StaticString<40U>& out) noexcept
{
    (void)out.assign(eng.GetTitle());
    for (std::size_t i = 0U; i < eng.GetChapterCount(); ++i)
    {
        if (const auto ch = eng.GetChapterAt(i); ch.has_value() && ch->pageIndex <= pageIdx)
        {
            (void)out.assign(ch->title.view());
        }
    }
}

inline void BuildReadingBody(UiBuilder& b, NodeId box, std::string_view heading,
                             const std::array<std::string_view, 6U>& lines, std::uint16_t page,
                             std::uint16_t totalPages, std::uint16_t hdrCol, std::uint16_t inkCol,
                             bool accentBar) noexcept
{
    if (const NodeId h = b.AddNode(box, UiNodeKind::Label, 16, UiSizeMode::Fixed);
        h != kInvalidNode)
    {
        b.Tree().Node(h).font = E72FontFace::Bold14, b.Tree().Node(h).customColor = hdrCol;
        b.SetTexts(h, heading);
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
            b.Tree().Node(ln).font = E72FontFace::Title16, b.Tree().Node(ln).customColor = inkCol;
            b.SetTexts(ln, line);
        }
    }
    const NodeId foot = b.AddNode(box, UiNodeKind::HStack, 20, UiSizeMode::Fixed);
    if (foot == kInvalidNode || totalPages == 0U)
    {
        return;
    }
    if (const NodeId bar = b.AddNode(foot, UiNodeKind::ProgressBar, 14, UiSizeMode::Fixed);
        bar != kInvalidNode)
    {
        auto& bn = b.Tree().Node(bar);
        bn.wMode = UiSizeMode::Fill, bn.i0 = static_cast<std::int32_t>(page);
        bn.i1 = static_cast<std::int32_t>(totalPages);
        bn.flags |= accentBar ? kFlagAccent : kFlagNone;
    }
    if (const NodeId pg = b.AddNode(foot, UiNodeKind::Label, 20, UiSizeMode::Fixed);
        pg != kInvalidNode)
    {
        auto& pn = b.Tree().Node(pg);
        pn.wMode = UiSizeMode::Fixed, pn.fixedW = 104, pn.font = E72FontFace::Small13;
        pn.align = E72TextAlign::End, pn.customColor = inkCol;
        const std::uint32_t pct = (static_cast<std::uint32_t>(page) * 100U + totalPages / 2U) /
                                  static_cast<std::uint32_t>(totalPages);
        std::array<char, 24U> pBuf{};
        b.SetTexts(pg, foundation::BufferWriter{pBuf}
                           .write_u64(page)
                           .write(" / ")
                           .write_u64(totalPages)
                           .write(" · ")
                           .write_u64(pct)
                           .write("%")
                           .view());
    }
}

void BuildLibraryNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept;
void BuildReadingTabNodes(const BooksViewState& st, UiBuilder& b, NodeId body) noexcept;
void BuildChaptersTabNodes(const DesktopShell& shell, const BooksViewState& st, UiBuilder& b,
                           NodeId body) noexcept;

} // namespace gbx::apps::desktop_shell::views::books_detail
