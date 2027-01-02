/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: BookReader
 * File:   BookXmlStreamer.hpp
 *
 * Zero-heap streaming text extractor normalizing TXT, Markdown, FB2, and
 * EPUB/XHTML-XML documents into Markdown-ready UTF-8 text inside caller spans.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Zero static mutable `.bss`/`.data`.
 *   - Converts heading tags (`title`, `h1..h6`) into `# ` lines for TOC parsing.
 *
 * Concurrency:
 *   - Stateless pure functions; safe to call from any thread.
 */

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Applications/BookReader/EpubZipExtractor.hpp"
#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::book_reader
{

/// @brief Recognized e-book container formats on `/sd/books/`.
enum class BookFormat : std::uint8_t
{
    PlainText = 0U,
    Markdown = 1U,
    Fb2Xml = 2U,
    EpubXhtml = 3U,
    Unsupported = 4U,
};

/// @brief Zero-heap streaming text extractor normalizing TXT/MD/FB2/EPUB-XML to UTF-8 text.
class BookXmlStreamer
{
public:
    /// @brief Detects book format from filename extension (case-insensitive).
    [[nodiscard]] static BookFormat DetectFormat(std::string_view filename) noexcept
    {
        if (HasExt(filename, ".md") || HasExt(filename, ".markdown"))
        {
            return BookFormat::Markdown;
        }
        if (HasExt(filename, ".fb2"))
        {
            return BookFormat::Fb2Xml;
        }
        if (HasExt(filename, ".epub") || HasExt(filename, ".xhtml") || HasExt(filename, ".xml") ||
            HasExt(filename, ".html"))
        {
            return BookFormat::EpubXhtml;
        }
        return HasExt(filename, ".txt") ? BookFormat::PlainText : BookFormat::Unsupported;
    }

    /// @brief Streams raw document bytes into normalized UTF-8 Markdown-ready text.
    [[nodiscard]] static foundation::Expected<std::size_t>
    ExtractToUtf8(BookFormat format, std::string_view raw, std::span<char> outText) noexcept
    {
        if (format == BookFormat::PlainText || format == BookFormat::Markdown)
        {
            if (raw.size() > outText.size())
                return foundation::unexpected(
                    foundation::Status{foundation::StatusCode::BufferTooSmall});
            const auto copyLen = raw.size();
            std::copy_n(raw.data(), copyLen, outText.data());
            return copyLen;
        }
        if (format == BookFormat::EpubXhtml)
        {
            const std::span<const std::uint8_t> rawBytes{
                reinterpret_cast<const std::uint8_t*>(raw.data()), raw.size()};
            if (EpubZipExtractor::IsZipArchive(rawBytes))
            {
                return ExtractEpubArchive(rawBytes, outText);
            }
            return StripMarkupToMarkdown(raw, outText);
        }
        if (format == BookFormat::Fb2Xml)
        {
            return StripMarkupToMarkdown(raw, outText);
        }
        return foundation::unexpected(foundation::Status{foundation::StatusCode::NotSupported});
    }

private:
    friend class BookStreamSession;
    [[nodiscard]] static bool HasExt(std::string_view name, std::string_view ext) noexcept
    {
        return name.size() >= ext.size() &&
               foundation::AsciiText::EqualsIgnoreCase(name.substr(name.size() - ext.size()), ext);
    }

    static void EmitChar(char ch, std::span<char> out, std::size_t& pos) noexcept
    {
        if (pos < out.size())
        {
            out[pos++] = ch;
        }
    }

    static void EmitNewline(std::span<char> out, std::size_t& pos) noexcept
    {
        if (pos > 0U && out[pos - 1U] != '\n')
        {
            EmitChar('\n', out, pos);
        }
    }

    [[nodiscard]] static std::size_t DecodeEntity(std::string_view raw, std::size_t ampPos,
                                                  char& outChar) noexcept
    {
        const std::string_view rem =
            raw.substr(ampPos, std::min<std::size_t>(8U, raw.size() - ampPos));
        if (rem.starts_with("&amp;"))
        {
            return (outChar = '&', 5U);
        }
        if (rem.starts_with("&lt;"))
        {
            return (outChar = '<', 4U);
        }
        if (rem.starts_with("&gt;"))
        {
            return (outChar = '>', 4U);
        }
        if (rem.starts_with("&quot;"))
        {
            return (outChar = '"', 6U);
        }
        if (rem.starts_with("&apos;"))
        {
            return (outChar = '\'', 6U);
        }
        outChar = '&';
        return 1U;
    }

    [[nodiscard]] static bool IsHeadingTag(std::string_view tag) noexcept
    {
        return tag == "title" || tag == "h1" || tag == "h2" || tag == "h3" || tag == "h4" ||
               tag == "h5" || tag == "h6";
    }

    [[nodiscard]] static bool IsBlockTag(std::string_view tag) noexcept
    {
        return tag == "p" || tag == "br" || tag == "div" || tag == "section" || tag == "v" ||
               tag == "empty-line" || tag == "li";
    }

    [[nodiscard]] static std::size_t ExtractTagName(std::string_view body,
                                                    std::span<char> nameBuf) noexcept
    {
        std::size_t start = (!body.empty() && body[0] == '/') ? 1U : 0U;
        std::size_t len = 0U;
        while ((start + len) < body.size() && len < nameBuf.size())
        {
            const char ch = body[start + len];
            if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '/')
            {
                break;
            }
            nameBuf[len++] = foundation::AsciiText::ToLower(ch);
        }
        return len;
    }

    [[nodiscard]] static foundation::Expected<std::size_t>
    StripMarkupToMarkdown(std::string_view raw, std::span<char> out) noexcept
    {
        std::size_t pos = 0U;
        std::size_t i = 0U;
        bool skipContent = false;
        while (i < raw.size() && pos < out.size())
        {
            if (raw[i] == '<')
            {
                const std::size_t close = raw.find('>', i + 1U);
                if (close == std::string_view::npos)
                {
                    break;
                }
                const std::string_view inside = raw.substr(i + 1U, close - i - 1U);
                const bool isClosing = !inside.empty() && inside[0] == '/';
                std::array<char, 16U> tagBuf{};
                const std::string_view tag{tagBuf.data(), ExtractTagName(inside, tagBuf)};
                if (tag == "script" || tag == "style" || tag == "binary")
                {
                    skipContent = !isClosing;
                }
                else if (IsHeadingTag(tag))
                {
                    EmitNewline(out, pos);
                    if (!isClosing)
                    {
                        EmitChar('#', out, pos);
                        EmitChar(' ', out, pos);
                    }
                }
                else if (IsBlockTag(tag))
                {
                    EmitNewline(out, pos);
                }
                i = close + 1U;
                continue;
            }
            if (skipContent || raw[i] == '\r')
            {
                ++i;
                continue;
            }
            if (raw[i] == '&')
            {
                char decoded = '&';
                i += DecodeEntity(raw, i, decoded);
                EmitChar(decoded, out, pos);
                continue;
            }
            EmitChar(raw[i++], out, pos);
        }
        if (i < raw.size())
            return foundation::unexpected(
                foundation::Status{foundation::StatusCode::BufferTooSmall});
        return pos;
    }

    [[nodiscard]] static foundation::Expected<std::size_t>
    ExtractEpubArchive(std::span<const std::uint8_t> epubBytes, std::span<char> outText) noexcept
    {
        static constexpr std::size_t kMaxChapterBytes = 4096U;
        std::array<std::uint8_t, kMaxChapterBytes> chapterBuf{};
        std::size_t totalPos = 0U;
        for (std::size_t ch = 0U;; ++ch)
        {
            const auto chLen = EpubZipExtractor::ExtractChapterXhtml(epubBytes, chapterBuf, ch);
            if (!chLen.has_value())
            {
                if (ch > 0U && chLen.error().code() == foundation::StatusCode::NotFound)
                {
                    break;
                }
                return foundation::unexpected(chLen.error());
            }
            if (ch > 0U)
            {
                EmitNewline(outText, totalPos);
            }
            const std::string_view chView{reinterpret_cast<const char*>(chapterBuf.data()),
                                          chLen.value()};
            const auto stripped = StripMarkupToMarkdown(chView, outText.subspan(totalPos));
            if (!stripped.has_value())
            {
                return stripped;
            }
            totalPos += stripped.value();
        }
        return totalPos;
    }
};

} // namespace gbx::apps::book_reader
