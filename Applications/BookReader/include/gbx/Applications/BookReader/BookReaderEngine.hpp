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

struct PageSlice
{
    std::uint32_t startByte{0U};
    std::uint32_t endByte{0U};
};

struct ChapterEntry
{
    foundation::StaticString<31U> title{};
    std::uint32_t startByte{0U};
    std::uint16_t pageIndex{0U};
};

struct BookmarkEntry
{
    std::uint32_t id{0U};
    std::uint16_t pageIndex{0U};
    foundation::StaticString<23U> label{};
};

// Zero-heap UTF-8 aware Markdown/plain-text paginator for 320x240 display with chapter
// extraction, reading progress percentage, bookmarks, and CRC-verified checkpoint persistence.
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

    [[nodiscard]] foundation::Status
    LoadDocument(std::string_view title, std::string_view contentUtf8,
                 std::uint16_t charsPerLine = kDefaultCharsPerLine,
                 std::uint16_t linesPerPage = kDefaultLinesPerPage) noexcept;

    [[nodiscard]] bool NextPage() noexcept
    {
        return (m_currentPage + 1U < m_pageCount) ? (++m_currentPage, true) : false;
    }
    [[nodiscard]] bool PrevPage() noexcept
    {
        return (m_currentPage > 0U) ? (--m_currentPage, true) : false;
    }
    [[nodiscard]] foundation::Status GoToPage(std::size_t pageIndex) noexcept
    {
        if (pageIndex >= m_pageCount)
        {
            return foundation::Status{foundation::StatusCode::OutOfRange};
        }
        m_currentPage = pageIndex;
        return foundation::Status::ok();
    }
    [[nodiscard]] foundation::Status GoToChapter(std::size_t idx) noexcept
    {
        return (idx < m_chapterCount) ? GoToPage(m_chapters[idx].pageIndex)
                                      : foundation::Status{foundation::StatusCode::OutOfRange};
    }

    [[nodiscard]] std::string_view GetTitle() const noexcept { return m_title.view(); }
    [[nodiscard]] std::size_t GetCurrentPageIndex() const noexcept { return m_currentPage; }
    [[nodiscard]] std::size_t GetPageCount() const noexcept { return m_pageCount; }
    [[nodiscard]] std::uint8_t GetProgressPercent() const noexcept
    {
        return (m_pageCount <= 1U)
                   ? 100U
                   : static_cast<std::uint8_t>(((m_currentPage + 1U) * 100U) / m_pageCount);
    }
    [[nodiscard]] std::uint32_t GetDocumentCrc32() const noexcept { return m_documentCrc32; }
    [[nodiscard]] std::string_view GetPageText(std::size_t pageIndex) const noexcept
    {
        if (pageIndex >= m_pageCount)
        {
            return {};
        }
        const PageSlice s = m_pages[pageIndex];
        return std::string_view{m_source.data() + s.startByte, s.endByte - s.startByte};
    }

    [[nodiscard]] std::size_t GetChapterCount() const noexcept { return m_chapterCount; }
    [[nodiscard]] foundation::Expected<ChapterEntry> GetChapterAt(std::size_t i) const noexcept
    {
        return i < m_chapterCount
                   ? foundation::Expected<ChapterEntry>{m_chapters[i]}
                   : foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }

    [[nodiscard]] foundation::Expected<std::uint32_t> AddBookmark(std::size_t pageIndex,
                                                                  std::string_view label) noexcept;
    [[nodiscard]] foundation::Status RemoveBookmark(std::uint32_t bookmarkId) noexcept;
    [[nodiscard]] std::size_t GetBookmarkCount() const noexcept { return m_bookmarkCount; }
    [[nodiscard]] foundation::Expected<BookmarkEntry> GetBookmarkAt(std::size_t i) const noexcept
    {
        return i < m_bookmarkCount
                   ? foundation::Expected<BookmarkEntry>{m_bookmarks[i]}
                   : foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }

    [[nodiscard]] foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept;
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
