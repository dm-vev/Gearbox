/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   BookReaderEngine.hpp
 *
 * Declares the zero-heap UTF-8 Markdown/plain-text paginator with chapter
 * heading extraction, reading progress calculation, bookmark management, and
 * CRC-verified checkpoint persistence bound to the loaded document checksum.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::book_reader
{

/// Byte range within m_source representing one rendered page.
struct PageSlice
{
    std::uint32_t startByte{0U}; ///< Inclusive start offset in m_source.
    std::uint32_t endByte{0U};   ///< Exclusive end offset in m_source.
};

/// Markdown heading captured during pagination for quick chapter jumps.
struct ChapterEntry
{
    foundation::StaticString<31U> title{}; ///< Trimmed heading label.
    std::uint32_t startByte{0U};           ///< Byte offset of the heading line.
    std::uint16_t pageIndex{0U};           ///< Page containing this heading.
};

/// User-defined page bookmark persisted in the reader checkpoint.
struct BookmarkEntry
{
    std::uint32_t id{0U};                  ///< Monotonic bookmark identifier (>= 1).
    std::uint16_t pageIndex{0U};           ///< Target page index.
    foundation::StaticString<23U> label{}; ///< Short display label.
};

/// Zero-heap UTF-8 aware Markdown/plain-text paginator for compact displays with chapter
/// extraction, reading progress percentage, bookmarks, and CRC-verified checkpoint persistence.
class BookReaderEngine
{
public:
    static constexpr std::uint32_t kCheckpointMagic = 0x424F4F4BU;
    static constexpr std::uint32_t kSchemaVersion = 1U;
    static constexpr std::size_t kMaxSourceBytes = 8192U;
    static constexpr std::size_t kMaxPages = 128U;
    static constexpr std::size_t kMaxChapters = 16U;
    static constexpr std::size_t kMaxBookmarks = 16U;
    static constexpr std::uint16_t kDefaultCharsPerLine = 42U;
    static constexpr std::uint16_t kDefaultLinesPerPage = 12U;

    BookReaderEngine() noexcept = default;

    /// Copies UTF-8 text into the inline buffer, computes its CRC-32, resets bookmarks, and
    /// paginates.
    [[nodiscard]] foundation::Status
    LoadDocument(std::string_view title, std::string_view contentUtf8,
                 std::uint16_t charsPerLine = kDefaultCharsPerLine,
                 std::uint16_t linesPerPage = kDefaultLinesPerPage) noexcept;

    /// Advances to the next page; returns false when already on the last page.
    [[nodiscard]] bool NextPage() noexcept
    {
        return (m_currentPage + 1U < m_pageCount) ? (++m_currentPage, true) : false;
    }
    /// Moves to the previous page; returns false when already on page 0.
    [[nodiscard]] bool PrevPage() noexcept
    {
        return (m_currentPage > 0U) ? (--m_currentPage, true) : false;
    }
    /// Jumps directly to @p pageIndex if within [0, GetPageCount()).
    [[nodiscard]] foundation::Status GoToPage(std::size_t pageIndex) noexcept
    {
        if (pageIndex >= m_pageCount)
        {
            return foundation::Status{foundation::StatusCode::OutOfRange};
        }
        m_currentPage = pageIndex;
        return foundation::Status::ok();
    }
    /// Jumps to the page recorded for chapter @p idx.
    [[nodiscard]] foundation::Status GoToChapter(std::size_t idx) noexcept
    {
        return (idx < m_chapterCount) ? GoToPage(m_chapters[idx].pageIndex)
                                      : foundation::Status{foundation::StatusCode::OutOfRange};
    }

    /// Returns the loaded document title.
    [[nodiscard]] std::string_view GetTitle() const noexcept { return m_title.view(); }
    /// Returns the active zero-based page index.
    [[nodiscard]] std::size_t GetCurrentPageIndex() const noexcept { return m_currentPage; }
    /// Returns the total number of paginated pages (at least 1 after LoadDocument).
    [[nodiscard]] std::size_t GetPageCount() const noexcept { return m_pageCount; }
    /// Returns integer reading progress in [0, 100] (100 for single-page documents).
    [[nodiscard]] std::uint8_t GetProgressPercent() const noexcept
    {
        return (m_pageCount <= 1U)
                   ? 100U
                   : static_cast<std::uint8_t>(((m_currentPage + 1U) * 100U) / m_pageCount);
    }
    /// Returns the CRC-32 checksum of the loaded source bytes.
    [[nodiscard]] std::uint32_t GetDocumentCrc32() const noexcept { return m_documentCrc32; }
    /// Returns the UTF-8 slice for @p pageIndex, or an empty view if out of range.
    [[nodiscard]] std::string_view GetPageText(std::size_t pageIndex) const noexcept
    {
        if (pageIndex >= m_pageCount)
        {
            return {};
        }
        const PageSlice s = m_pages[pageIndex];
        return std::string_view{m_source.data() + s.startByte, s.endByte - s.startByte};
    }

    /// Returns the number of extracted Markdown headings.
    [[nodiscard]] std::size_t GetChapterCount() const noexcept { return m_chapterCount; }
    /// Retrieves chapter metadata at @p i.
    [[nodiscard]] foundation::Expected<ChapterEntry> GetChapterAt(std::size_t i) const noexcept
    {
        return i < m_chapterCount
                   ? foundation::Expected<ChapterEntry>{m_chapters[i]}
                   : foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }

    /// Adds a bookmark at @p pageIndex and returns its assigned identifier.
    [[nodiscard]] foundation::Expected<std::uint32_t> AddBookmark(std::size_t pageIndex,
                                                                  std::string_view label) noexcept;
    /// Removes the bookmark matching @p bookmarkId, preserving array order.
    [[nodiscard]] foundation::Status RemoveBookmark(std::uint32_t bookmarkId) noexcept;
    /// Returns the number of stored bookmarks.
    [[nodiscard]] std::size_t GetBookmarkCount() const noexcept { return m_bookmarkCount; }
    /// Retrieves bookmark metadata at @p i.
    [[nodiscard]] foundation::Expected<BookmarkEntry> GetBookmarkAt(std::size_t i) const noexcept
    {
        return i < m_bookmarkCount
                   ? foundation::Expected<BookmarkEntry>{m_bookmarks[i]}
                   : foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }

    /// Serializes pagination dimensions, current page, and bookmarks into a CRC-sealed envelope.
    [[nodiscard]] foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept;
    /// Restores reading position and bookmarks after verifying document CRC-32 and repaginating.
    [[nodiscard]] foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelope) noexcept;

private:
    void Paginate() noexcept;
    void RecordChapterIfHeading(std::size_t lineStart, std::size_t lineEnd,
                                std::size_t pageIndex) noexcept;

    foundation::StaticString<39U> m_title{};
    std::array<char, kMaxSourceBytes> m_source{};
    std::size_t m_sourceBytes{0U};
    std::uint32_t m_documentCrc32{0U};
    std::uint16_t m_charsPerLine{kDefaultCharsPerLine};
    std::uint16_t m_linesPerPage{kDefaultLinesPerPage};
    std::array<PageSlice, kMaxPages> m_pages{};
    std::size_t m_pageCount{0U};
    std::size_t m_currentPage{0U};
    std::array<ChapterEntry, kMaxChapters> m_chapters{};
    std::size_t m_chapterCount{0U};
    std::array<BookmarkEntry, kMaxBookmarks> m_bookmarks{};
    std::size_t m_bookmarkCount{0U};
    std::uint32_t m_nextBookmarkId{1U};
};

} // namespace gbx::apps::book_reader
