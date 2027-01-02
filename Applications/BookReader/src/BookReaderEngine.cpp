/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   BookReaderEngine.cpp
 *
 * Implements UTF-8 safe word-wrapping pagination, Markdown heading detection,
 * bookmark CRUD, and rollback-safe checkpoint persistence for BookReaderEngine.
 */

#include "gbx/Applications/BookReader/BookReaderEngine.hpp"

#include "gbx/Applications/BookReader/BookStreamSession.hpp"
#include <cstring>

#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/Crc32.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::apps::book_reader
{
namespace
{
constexpr std::size_t kHdrBytes = foundation::CheckpointHeader::kEncodedBytes;
using foundation::Status;
using foundation::StatusCode;

[[nodiscard]] std::size_t NextWrappedLineEnd(std::string_view text, std::size_t start,
                                             std::uint16_t charsPerLine) noexcept
{
    std::size_t pos = start;
    std::size_t lastSpace = std::string_view::npos;
    std::uint16_t cols = 0U;
    while (pos < text.size())
    {
        if (text[pos] == '\n')
        {
            return pos + 1U;
        }
        // Decode by codepoint so wrapping never splits a multibyte UTF-8 sequence.
        const auto dec = foundation::utf8::decode_one(text.substr(pos));
        const std::size_t step = (dec.byte_length == 0U) ? 1U : dec.byte_length;
        if (dec.codepoint == U' ' || dec.codepoint == U'\t')
        {
            lastSpace = pos + step;
        }
        if (cols >= charsPerLine)
        {
            return (lastSpace != std::string_view::npos && lastSpace > start) ? lastSpace : pos;
        }
        pos += step;
        ++cols;
    }
    return text.size();
}
} // namespace

Status BookReaderEngine::LoadDocument(std::string_view title, std::string_view contentUtf8,
                                      std::uint16_t charsPerLine,
                                      std::uint16_t linesPerPage) noexcept
{
    if (charsPerLine == 0U || linesPerPage == 0U)
    {
        return Status{StatusCode::InvalidArgument};
    }
    if (contentUtf8.size() > kMaxSourceBytes)
    {
        return Status{StatusCode::OutOfMemory};
    }
    m_stream = nullptr;
    m_sourceBytes = foundation::utf8::safe_prefix_length(contentUtf8, kMaxSourceBytes);
    if (m_sourceBytes > 0U)
    {
        std::memcpy(m_source.data(), contentUtf8.data(), m_sourceBytes);
    }
    (void)m_title.assign(title);
    m_charsPerLine = charsPerLine;
    m_linesPerPage = linesPerPage;
    m_documentCrc32 = foundation::Crc32::Compute(std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(m_source.data()), m_sourceBytes});
    m_currentPage = 0U;
    m_bookmarkCount = 0U;
    m_nextBookmarkId = 1U;
    Paginate();
    return Status::ok();
}

void BookReaderEngine::RecordChapterIfHeading(std::size_t lineStart, std::size_t lineEnd,
                                              std::size_t pageIndex) noexcept
{
    if (m_chapterCount >= kMaxChapters)
    {
        return;
    }
    const std::string_view line{m_source.data() + lineStart, lineEnd - lineStart};
    std::size_t hashes = 0U;
    while (hashes < line.size() && hashes < 3U && line[hashes] == '#')
    {
        ++hashes;
    }
    if (hashes == 0U || hashes >= line.size() || line[hashes] != ' ')
    {
        return;
    }
    const auto heading = foundation::AsciiText::TrimWhitespace(line.substr(hashes));
    if (heading.empty())
    {
        return;
    }
    ChapterEntry& ch = m_chapters[m_chapterCount++];
    (void)ch.title.assign(heading);
    ch.startByte = static_cast<std::uint32_t>(lineStart);
    ch.pageIndex = static_cast<std::uint32_t>(pageIndex);
}

void BookReaderEngine::Paginate() noexcept
{
    m_pageCount = 0U;
    m_chapterCount = 0U;
    if (m_sourceBytes == 0U)
    {
        m_pages[m_pageCount++] = PageSlice{0U, 0U};
        return;
    }
    const std::string_view full{m_source.data(), m_sourceBytes};
    std::size_t pos = 0U, pageStart = 0U;
    std::uint16_t lines = 0U;
    bool atLineStart = true;
    while (pos < full.size() && m_pageCount < kMaxPages)
    {
        const std::size_t nextPos = NextWrappedLineEnd(full, pos, m_charsPerLine);
        if (nextPos <= pos)
        {
            break;
        }
        if (atLineStart)
        {
            RecordChapterIfHeading(pos, nextPos, m_pageCount);
        }
        atLineStart = (full[nextPos - 1U] == '\n');
        pos = nextPos;
        if (++lines >= m_linesPerPage || pos >= full.size())
        {
            m_pages[m_pageCount++] =
                PageSlice{static_cast<std::uint32_t>(pageStart), static_cast<std::uint32_t>(pos)};
            pageStart = pos;
            lines = 0U;
        }
    }
    if (m_pageCount == 0U)
    {
        m_pages[m_pageCount++] = PageSlice{0U, static_cast<std::uint32_t>(full.size())};
    }
}

foundation::Expected<std::uint32_t> BookReaderEngine::AddBookmark(std::size_t pageIndex,
                                                                  std::string_view label) noexcept
{
    if (pageIndex >= m_pageCount)
    {
        return foundation::unexpected(Status{StatusCode::OutOfRange});
    }
    if (m_bookmarkCount >= kMaxBookmarks)
    {
        return foundation::unexpected(Status{StatusCode::OutOfMemory});
    }
    BookmarkEntry& bm = m_bookmarks[m_bookmarkCount++];
    bm.id = m_nextBookmarkId++;
    bm.pageIndex = static_cast<std::uint32_t>(pageIndex);
    (void)bm.label.assign(label);
    return bm.id;
}

Status BookReaderEngine::RemoveBookmark(std::uint32_t id) noexcept
{
    for (std::size_t i = 0U; i < m_bookmarkCount; ++i)
    {
        if (m_bookmarks[i].id == id)
        {
            for (std::size_t j = i + 1U; j < m_bookmarkCount; ++j)
            {
                m_bookmarks[j - 1U] = m_bookmarks[j];
            }
            m_bookmarks[--m_bookmarkCount] = BookmarkEntry{};
            return Status::ok();
        }
    }
    return Status{StatusCode::NotFound};
}

foundation::Expected<std::size_t>
BookReaderEngine::SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept
{
    if (destination.size() < kHdrBytes)
    {
        return foundation::unexpected(Status{StatusCode::BufferTooSmall});
    }
    foundation::BinaryWriter w{destination.subspan(kHdrBytes)};
    bool ok = w.WriteU32(m_documentCrc32).is_ok() && w.WriteU16(m_charsPerLine).is_ok() &&
              w.WriteU16(m_linesPerPage).is_ok() &&
              (m_stream ? w.WriteU32(static_cast<std::uint32_t>(m_currentPage))
                        : w.WriteU16(static_cast<std::uint16_t>(m_currentPage)))
                  .is_ok() &&
              w.WriteU32(m_nextBookmarkId).is_ok() &&
              w.WriteU8(static_cast<std::uint8_t>(m_bookmarkCount)).is_ok();
    for (std::size_t i = 0U; ok && i < m_bookmarkCount; ++i)
    {
        ok = w.WriteU32(m_bookmarks[i].id).is_ok() &&
             (m_stream ? w.WriteU32(m_bookmarks[i].pageIndex)
                       : w.WriteU16(static_cast<std::uint16_t>(m_bookmarks[i].pageIndex)))
                 .is_ok() &&
             w.WriteLengthPrefixedString(m_bookmarks[i].label.view()).is_ok();
    }
    const auto crc =
        ok ? foundation::Crc32::Compute(destination.subspan(kHdrBytes, w.BytesWritten())) : 0U;
    foundation::BinaryWriter h{destination.subspan(0U, kHdrBytes)};
    if (!ok || !h.WriteU32(kCheckpointMagic).is_ok() ||
        !h.WriteU32(m_stream ? 2U : kSchemaVersion).is_ok() ||
        !h.WriteU32(static_cast<std::uint32_t>(w.BytesWritten())).is_ok() ||
        !h.WriteU32(crc).is_ok())
    {
        return foundation::unexpected(ok ? h.GetStatus() : w.GetStatus());
    }
    return kHdrBytes + w.BytesWritten();
}

Status BookReaderEngine::RestoreCheckpoint(std::span<const std::uint8_t> env) noexcept
{
    const auto pl = foundation::CheckpointEnvelope::Verify(kCheckpointMagic,
                                                           m_stream ? 2U : kSchemaVersion, env);
    if (!pl.has_value())
    {
        return pl.error();
    }
    foundation::BinaryReader r{pl.value()};
    const auto docCrc = r.ReadU32();
    const auto cpl = r.ReadU16();
    const auto lpp = r.ReadU16();
    auto readPage = [&]() noexcept -> foundation::Expected<std::uint32_t>
    {
        if (m_stream)
            return r.ReadU32();
        auto n = r.ReadU16();
        if (!n)
            return foundation::unexpected(n.error());
        return static_cast<std::uint32_t>(*n);
    };
    const auto curPage = readPage();
    const auto nextBmId = r.ReadU32();
    const auto bmCount = r.ReadU8();
    if (!docCrc || !cpl || !lpp || !curPage || !nextBmId || !bmCount || *cpl == 0U || *lpp == 0U ||
        *bmCount > kMaxBookmarks)
    {
        return Status{StatusCode::CheckpointCorrupt};
    }
    if (*docCrc != m_documentCrc32)
    {
        return Status{StatusCode::ChecksumMismatch};
    }
    std::array<BookmarkEntry, kMaxBookmarks> tmp{};
    for (std::size_t i = 0U; i < *bmCount; ++i)
    {
        const auto id = r.ReadU32();
        const auto pg = readPage();
        const auto lbl = r.ReadLengthPrefixedString();
        if (!id || !pg || !lbl)
        {
            return Status{StatusCode::CheckpointCorrupt};
        }
        tmp[i].id = *id;
        tmp[i].pageIndex = *pg;
        (void)tmp[i].label.assign(*lbl);
    }
    if (!r.IsAtEnd())
    {
        return Status{StatusCode::CheckpointCorrupt};
    }
    const std::uint16_t prevCpl = m_charsPerLine, prevLpp = m_linesPerPage;
    if (m_stream && (*cpl != prevCpl || *lpp != prevLpp))
        return StatusCode::CheckpointCorrupt;
    m_charsPerLine = *cpl;
    m_linesPerPage = *lpp;
    if (!m_stream)
        Paginate();
    bool valid = (*curPage < m_pageCount);
    for (std::size_t i = 0U; valid && i < *bmCount; ++i)
    {
        valid = (tmp[i].pageIndex < m_pageCount);
    }
    // Roll back layout dimensions if any saved page or bookmark falls outside the repaginated doc.
    if (!valid)
    {
        m_charsPerLine = prevCpl;
        m_linesPerPage = prevLpp;
        if (!m_stream)
            Paginate();
        return Status{StatusCode::CheckpointCorrupt};
    }
    if (auto st = GoToPage(*curPage); !st.is_ok())
        return st;
    m_nextBookmarkId = *nextBmId;
    m_bookmarks = tmp;
    m_bookmarkCount = *bmCount;
    return Status::ok();
}
} // namespace gbx::apps::book_reader
