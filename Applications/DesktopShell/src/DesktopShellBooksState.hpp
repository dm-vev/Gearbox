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

#include "gbx/Applications/BookReader/BookStreamSession.hpp"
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
    book_reader::BookStreamSession stream{};
    std::array<std::uint8_t, 640U> checkpoint{};
    std::string_view notice{};
    bool dirty{};
    std::uint8_t tab{kTabLibrary};
    std::uint8_t tocSubTab{0U};
    std::uint16_t paperPage{kPaperPage};
    std::uint16_t sepiaPage{kSepiaPage};
    bool nightMode{false};
    bool popupOpen{false};
    bool liveMode{false};
    bool hasBookLoaded{false};
};

inline void PageLines(std::string_view text, std::array<std::string_view, 6>& out) noexcept
{
    for (auto& line : out)
    {
        auto end = text.find('\n');
        line = text.substr(0, end);
        if (end == std::string_view::npos)
            break;
        text.remove_prefix(end + 1);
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

void BuildLibraryNodes(const DesktopShell& shell, const BooksViewState& st, UiBuilder& b,
                       NodeId body) noexcept;
void BuildReadingTabNodes(const BooksViewState& st, UiBuilder& b, NodeId body) noexcept;
void BuildChaptersTabNodes(const DesktopShell& shell, const BooksViewState& st, UiBuilder& b,
                           NodeId body) noexcept;

} // namespace gbx::apps::desktop_shell::views::books_detail
