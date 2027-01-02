/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: BookReader
 * File:   BookLibraryVfs.hpp
 *
 * Live `/sd/books/` library enumeration, streaming load dispatch via
 * `BookXmlStreamer`, and persistent bookmark / reading-position checkpoints
 * under `/sd/books/.bookmarks/<crc32>.bmk`.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Zero large static `.bss`/`.data`; callers supply raw/parsed text buffers.
 *
 * Concurrency:
 *   - Single-threaded app-loop ownership per instance.
 */

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Applications/BookReader/BookReaderEngine.hpp"
#include "gbx/Applications/BookReader/BookXmlStreamer.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::book_reader
{

/// @brief Catalog metadata for a book discovered under `/sd/books/`.
struct BookCatalogEntry
{
    foundation::StaticString<64U> path{};
    foundation::StaticString<40U> filename{};
    BookFormat format{BookFormat::PlainText};
    std::uint32_t sizeBytes{0U};
};

/// @brief Portable storage port for `/sd/books/` and `/sd/books/.bookmarks/`.
class IBookStoragePort
{
public:
    virtual ~IBookStoragePort() noexcept = default;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    ListBooks(std::string_view dirPath, std::span<BookCatalogEntry> outBooks) noexcept = 0;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    ReadFile(std::string_view path, std::span<std::uint8_t> outBytes) noexcept = 0;

    // Older memory-backed catalogs implement whole-file reads only.
    [[nodiscard]] virtual foundation::Expected<std::size_t>
    ReadAt(std::string_view path, std::uint64_t offset, std::span<std::uint8_t> bytes) noexcept
    {
        if (offset)
            return foundation::unexpected(foundation::Status{foundation::StatusCode::NotSupported});
        return ReadFile(path, bytes);
    }

    [[nodiscard]] virtual foundation::Status
    WriteFile(std::string_view path, std::span<const std::uint8_t> data) noexcept = 0;
};

/// @brief Manages `/sd/books/` library catalog, streaming loads, and persistent bookmarks.
class BookLibrarySession
{
public:
    static constexpr std::size_t kMaxBooks = 24U;
    static constexpr std::string_view kDefaultBooksDir = "/sd/books";
    static constexpr std::string_view kBookmarksDir = "/sd/books/.bookmarks";

    explicit BookLibrarySession(IBookStoragePort& storage) noexcept
        : m_storage(storage)
    {
    }

    /// @brief Refreshes the book catalog from `/sd/books/` (filtering unsupported extensions).
    [[nodiscard]] foundation::Status
    RefreshLibrary(std::string_view dir = kDefaultBooksDir) noexcept
    {
        std::array<BookCatalogEntry, kMaxBooks> raw{};
        m_bookCount = 0;
        const auto n = m_storage.ListBooks(dir, raw);
        if (!n.has_value())
        {
            return n.error();
        }
        const std::size_t rawCount = std::min(n.value(), raw.size());
        for (std::size_t i = 0U; i < rawCount && m_bookCount < kMaxBooks; ++i)
        {
            const BookFormat fmt = BookXmlStreamer::DetectFormat(raw[i].filename.view());
            if (fmt != BookFormat::Unsupported)
            {
                raw[i].format = fmt;
                m_books[m_bookCount++] = raw[i];
            }
        }
        m_cursor = (m_bookCount == 0U) ? 0U : std::min(m_cursor, m_bookCount - 1U);
        return foundation::Status::ok();
    }

    void MoveCursor(std::int32_t delta) noexcept
    {
        m_cursor = (m_bookCount == 0U) ? 0U
                                       : static_cast<std::size_t>(std::clamp<std::int64_t>(
                                             static_cast<std::int64_t>(m_cursor) + delta, 0,
                                             static_cast<std::int64_t>(m_bookCount - 1U)));
    }

    [[nodiscard]] foundation::Status OpenBookAt(std::size_t index, BookReaderEngine& engine,
                                                BookStreamSession& stream,
                                                std::span<std::uint8_t> bookmarkScratch) noexcept;

    /// @brief Opens the selected book into `engine` using caller-supplied arena scratch spans.
    [[nodiscard]] foundation::Status OpenBookAt(std::size_t index, BookReaderEngine& engine,
                                                std::span<std::uint8_t> rawScratch,
                                                std::span<char> parsedScratch,
                                                std::span<std::uint8_t> bookmarkScratch) noexcept
    {
        if (index >= m_bookCount)
        {
            return foundation::Status{foundation::StatusCode::OutOfRange};
        }
        const BookCatalogEntry& entry = m_books[index];
        const auto readLen = m_storage.ReadFile(entry.path.view(), rawScratch);
        if (!readLen.has_value())
        {
            return readLen.error();
        }
        if (entry.sizeBytes > readLen.value() || readLen.value() > rawScratch.size())
            return foundation::StatusCode::BufferTooSmall;
        const auto rawBytes = readLen.value();
        const std::string_view rawView{reinterpret_cast<const char*>(rawScratch.data()), rawBytes};
        const auto textLen = BookXmlStreamer::ExtractToUtf8(entry.format, rawView, parsedScratch);
        if (!textLen.has_value())
        {
            return textLen.error();
        }
        const auto loadCap = textLen.value();
        if (const auto st =
                engine.LoadDocument(entry.filename.view(), {parsedScratch.data(), loadCap});
            !st.is_ok())
        {
            return st;
        }
        m_activeBookIndex = index;
        foundation::StaticString<96U> bmkPath{};
        if (FormatBookmarkPath(engine.GetDocumentCrc32(), bmkPath))
        {
            const auto bmkLen = m_storage.ReadFile(bmkPath.view(), bookmarkScratch);
            if (bmkLen.has_value() && bmkLen.value() > 0U)
            {
                const std::size_t clampedBmk = std::min(bmkLen.value(), bookmarkScratch.size());
                (void)engine.RestoreCheckpoint(bookmarkScratch.subspan(0U, clampedBmk));
            }
        }
        return foundation::Status::ok();
    }

    /// @brief Persists reading position and bookmarks to `/sd/books/.bookmarks/<crc>.bmk`.
    [[nodiscard]] foundation::Status SaveBookmarks(const BookReaderEngine& engine,
                                                   std::span<std::uint8_t> envScratch) noexcept
    {
        const auto written = engine.SaveCheckpoint(envScratch);
        if (!written.has_value())
        {
            return written.error();
        }
        foundation::StaticString<96U> bmkPath{};
        if (!FormatBookmarkPath(engine.GetDocumentCrc32(), bmkPath))
        {
            return foundation::Status{foundation::StatusCode::PathTooLong};
        }
        const std::size_t clampedWritten = std::min(written.value(), envScratch.size());
        return m_storage.WriteFile(bmkPath.view(), envScratch.subspan(0U, clampedWritten));
    }

    /// @brief Builds `/sd/books/.bookmarks/<8-hex-crc32>.bmk`.
    [[nodiscard]] static bool FormatBookmarkPath(std::uint32_t docCrc32,
                                                 foundation::StaticString<96U>& out) noexcept
    {
        constexpr char kHex[] = "0123456789ABCDEF";
        if (!out.assign(kBookmarksDir) || !out.append_char('/'))
        {
            return false;
        }
        for (int shift = 28; shift >= 0; shift -= 4)
        {
            if (!out.append_char(kHex[(docCrc32 >> static_cast<unsigned>(shift)) & 0x0FU]))
            {
                return false;
            }
        }
        return out.append(".bmk");
    }

    [[nodiscard]] std::size_t BookCount() const noexcept { return m_bookCount; }
    [[nodiscard]] std::size_t CursorIndex() const noexcept { return m_cursor; }
    [[nodiscard]] std::size_t ActiveBookIndex() const noexcept { return m_activeBookIndex; }
    [[nodiscard]] const BookCatalogEntry* BookAt(std::size_t i) const noexcept
    {
        return (i < m_bookCount) ? &m_books[i] : nullptr;
    }

private:
    IBookStoragePort& m_storage;
    std::array<BookCatalogEntry, kMaxBooks> m_books{};
    std::size_t m_bookCount{0U};
    std::size_t m_cursor{0U};
    std::size_t m_activeBookIndex{0U};
};

} // namespace gbx::apps::book_reader
