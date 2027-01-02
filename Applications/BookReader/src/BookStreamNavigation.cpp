// Gearbox6 OS | BookReader | Shared navigation and checkpoint model for both document modes.
#include "gbx/Applications/BookReader/BookStreamSession.hpp"

namespace gbx::apps::book_reader
{
using foundation::Status;
using foundation::StatusCode;

void BookReaderEngine::BindStream(BookStreamSession& stream, std::string_view title,
                                  std::size_t pages, std::uint32_t crc) noexcept
{
    m_stream = &stream;
    (void)m_title.assign(title);
    m_charsPerLine = 38;
    m_linesPerPage = 6;
    m_currentPage = m_bookmarkCount = 0;
    m_nextBookmarkId = 1;
    m_pageCount = pages;
    m_chapterCount = stream.Chapters().size();
    m_documentCrc32 = crc;
}

Status BookReaderEngine::GoToPage(std::size_t page) noexcept
{
    if (page >= m_pageCount)
        return StatusCode::OutOfRange;
    if (m_stream)
    {
        if (const auto st = m_stream->Seek(page); !st.is_ok())
            return st;
    }
    m_currentPage = page;
    return Status::ok();
}

std::string_view BookReaderEngine::GetPageText(std::size_t index) const noexcept
{
    if (index >= m_pageCount)
        return {};
    if (m_stream)
        return m_stream->Text(index);
    const auto page = m_pages[index];
    return {m_source.data() + page.startByte, page.endByte - page.startByte};
}

foundation::Expected<ChapterEntry> BookReaderEngine::GetChapterAt(std::size_t index) const noexcept
{
    if (index >= m_chapterCount)
        return foundation::unexpected(Status{StatusCode::OutOfRange});
    return m_stream ? m_stream->Chapters()[index] : m_chapters[index];
}

Status BookLibrarySession::OpenBookAt(std::size_t index, BookReaderEngine& engine,
                                      BookStreamSession& stream,
                                      std::span<std::uint8_t> scratch) noexcept
{
    if (index >= m_bookCount)
        return StatusCode::OutOfRange;
    const auto st = stream.Open(m_storage, m_books[index], engine);
    if (!st.is_ok())
        return st;
    m_activeBookIndex = index;
    foundation::StaticString<96> path{};
    if (!FormatBookmarkPath(engine.GetDocumentCrc32(), path))
        return StatusCode::PathTooLong;
    const auto n = m_storage.ReadFile(path.view(), scratch);
    if (!n)
    {
        if (n.error().code() == StatusCode::NotFound)
            return Status::ok();
        return n.error();
    }
    if (*n > scratch.size())
        return StatusCode::BufferTooSmall;
    return engine.RestoreCheckpoint(scratch.first(*n));
}
} // namespace gbx::apps::book_reader
