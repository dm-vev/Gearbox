/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   RssFeedStore.cpp
 *
 * Zero-heap HTML tag/entity stripping, feed subscription management, ring-buffer
 * article insertion, unread tracking, and article filtering for `RssFeedStore`.
 */

#include "gbx/Applications/RssReader/RssFeedStore.hpp"
#include "gbx/Foundation/Utf8.hpp"

#include <utility>

#include "gbx/Foundation/AsciiText.hpp"

namespace gbx::apps::rss_reader
{
namespace
{
using namespace gbx::foundation;

constexpr std::array<std::pair<std::string_view, char>, 7U> kEntities{{
    {"&amp;", '&'},
    {"&lt;", '<'},
    {"&gt;", '>'},
    {"&quot;", '"'},
    {"&apos;", '\''},
    {"&#39;", '\''},
    {"&nbsp;", ' '},
}};

[[nodiscard]] bool IsSpace(char c) noexcept
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
}

[[nodiscard]] bool StartsWithTag(std::string_view text, std::string_view prefix) noexcept
{
    if (text.size() < prefix.size() ||
        !AsciiText::EqualsIgnoreCase(text.substr(0U, prefix.size()), prefix))
    {
        return false;
    }
    if (text.size() == prefix.size())
    {
        return true;
    }
    const char next = text[prefix.size()];
    return next == ' ' || next == '\t' || next == '\r' || next == '\n' || next == '>' ||
           next == '/';
}

[[nodiscard]] bool IsTagBoundary(char c) noexcept
{
    return IsSpace(c) || c == '/' || c == '>';
}

[[nodiscard]] bool MatchesElementName(std::string_view text, std::string_view tag) noexcept
{
    if (!StartsWithTag(text, tag))
    {
        return false;
    }
    return text.size() == tag.size() || IsTagBoundary(text[tag.size()]);
}

[[nodiscard]] std::size_t SkipTag(std::string_view html, std::size_t pos) noexcept
{
    const std::string_view tail = html.substr(pos);
    const std::string_view endTag = MatchesElementName(tail, "<script")
                                        ? "</script"
                                        : (MatchesElementName(tail, "<style") ? "</style" : "");
    const std::size_t openClose = html.find('>', pos + 1U);
    if (endTag.empty() || openClose == std::string_view::npos)
    {
        return (openClose == std::string_view::npos) ? html.size() : (openClose + 1U);
    }
    if (openClose > pos && html[openClose - 1U] == '/')
    {
        return openClose + 1U;
    }
    for (std::size_t i = openClose + 1U; i + endTag.size() <= html.size(); ++i)
    {
        if (MatchesElementName(html.substr(i), endTag))
        {
            const std::size_t close = html.find('>', i + endTag.size());
            return (close == std::string_view::npos) ? html.size() : (close + 1U);
        }
    }
    return html.size();
}

[[nodiscard]] bool DecodeEntity(std::string_view tail, char& outChar, std::size_t& step) noexcept
{
    for (const auto& [token, ch] : kEntities)
    {
        if (tail.starts_with(token))
        {
            outChar = ch;
            step = token.size();
            return true;
        }
    }
    return false;
}
} // namespace

std::size_t RssFeedStore::StripHtmlSnippet(std::string_view html,
                                           std::span<char> outBuffer) noexcept
{
    if (outBuffer.empty())
    {
        return 0U;
    }
    const std::size_t maxChars = outBuffer.size() - 1U;
    std::size_t outLen = 0U;
    // Defer emitting a separator space until another visible glyph follows, avoiding trailing
    // spaces.
    bool pendingSpace = false;
    for (std::size_t i = 0U; i < html.size() && outLen < maxChars;)
    {
        if (html[i] == '<')
        {
            i = SkipTag(html, i);
            pendingSpace = (outLen > 0U);
            continue;
        }
        char ch = html[i];
        std::size_t step = 1U;
        i += (ch == '&' && DecodeEntity(html.substr(i), ch, step)) ? step : 1U;
        if (IsSpace(ch))
        {
            pendingSpace = (outLen > 0U);
            continue;
        }
        if (pendingSpace)
        {
            if (outLen + 1U >= maxChars)
            {
                break;
            }
            outBuffer[outLen++] = ' ';
            pendingSpace = false;
        }
        outBuffer[outLen++] = ch;
    }
    outBuffer[outLen] = '\0';
    return outLen;
}

Expected<std::uint32_t> RssFeedStore::SubscribeFeed(std::string_view title,
                                                    std::string_view url) noexcept
{
    const std::string_view t = AsciiText::TrimWhitespace(title);
    const std::string_view u = AsciiText::TrimWhitespace(url);
    if (t.empty() || u.empty())
    {
        return unexpected(Status{StatusCode::InvalidArgument});
    }
    if (t.size() > 47U || u.size() > 95U)
    {
        return unexpected(Status{StatusCode::BufferTooSmall});
    }
    if (m_feedCount >= kMaxFeeds)
    {
        return unexpected(Status{StatusCode::QueueFull});
    }
    for (std::size_t i = 0U; i < m_feedCount; ++i)
    {
        if (AsciiText::EqualsIgnoreCase(m_feeds[i].url.view(), u))
        {
            return unexpected(Status{StatusCode::AlreadyExists});
        }
    }
    RssFeed feed{m_nextFeedId++, {}, {}};
    if (!feed.title.assign(t) || !feed.url.assign(u))
    {
        return unexpected(Status{StatusCode::BufferTooSmall});
    }
    m_feeds[m_feedCount++] = feed;
    return feed.feedId;
}

Status RssFeedStore::UnsubscribeFeed(std::uint32_t feedId) noexcept
{
    std::size_t idx = 0U;
    while (idx < m_feedCount && m_feeds[idx].feedId != feedId)
    {
        ++idx;
    }
    if (idx == m_feedCount)
    {
        return StatusCode::NotFound;
    }
    for (std::size_t i = idx + 1U; i < m_feedCount; ++i)
    {
        m_feeds[i - 1U] = m_feeds[i];
    }
    --m_feedCount;
    for (auto i = m_articleCount; i > 0; --i)
    {
        const auto& article = m_articles[RingSlot(i - 1)];
        if (article.feedId == feedId && !article.IsSaved())
            RemoveArticle(article.articleId);
    }

    return Status::ok();
}

const RssFeed* RssFeedStore::FindFeed(std::uint32_t feedId) const noexcept
{
    for (std::size_t i = 0U; i < m_feedCount; ++i)
    {
        if (m_feeds[i].feedId == feedId)
        {
            return &m_feeds[i];
        }
    }
    return nullptr;
}

Expected<std::uint32_t> RssFeedStore::PushArticle(std::uint32_t feedId, std::string_view title,
                                                  std::string_view htmlBody,
                                                  std::uint64_t publishedMs,
                                                  std::string_view url) noexcept
{
    const std::string_view t = AsciiText::TrimWhitespace(title);
    if (FindFeed(feedId) == nullptr || t.empty())
    {
        return unexpected(Status{StatusCode::InvalidArgument});
    }
    if (t.size() > 63U)
    {
        return unexpected(Status{StatusCode::BufferTooSmall});
    }
    std::array<char, 256U> snippet{};
    const std::size_t len = StripHtmlSnippet(htmlBody, snippet);
    RssArticle art{m_nextArticleId++, feedId, 0U, publishedMs, {}, {}};
    if (!art.url.assign(url) || !art.title.assign(t) ||
        !art.snippet.assign(std::string_view{
            snippet.data(), foundation::utf8::safe_prefix_length({snippet.data(), len}, len)}))
    {
        return unexpected(Status{StatusCode::InternalError});
    }
    // Evict the oldest article by advancing `m_articleHead` once the ring is saturated.
    if (!ReserveArticle())
        return unexpected(Status{StatusCode::QueueFull});
    m_articles[RingSlot(m_articleCount++)] = art;
    return art.articleId;
}

Status RssFeedStore::SetFlag(std::uint32_t articleId, ArticleFlag flag, bool enabled) noexcept
{
    RssArticle* art = FindMutableArticle(articleId);
    if (art == nullptr)
    {
        return StatusCode::NotFound;
    }
    const auto bit = static_cast<std::uint8_t>(flag);
    art->flags = enabled ? static_cast<std::uint8_t>(art->flags | bit)
                         : static_cast<std::uint8_t>(art->flags & static_cast<std::uint8_t>(~bit));
    return Status::ok();
}

const RssArticle* RssFeedStore::FindArticle(std::uint32_t articleId) const noexcept
{
    for (std::size_t i = 0U; i < m_articleCount; ++i)
    {
        if (m_articles[RingSlot(i)].articleId == articleId)
        {
            return &m_articles[RingSlot(i)];
        }
    }
    return nullptr;
}

std::size_t RssFeedStore::UnreadCountForFeed(std::uint32_t feedId) const noexcept
{
    std::size_t n = 0U;
    for (std::size_t i = 0U; i < m_articleCount; ++i)
    {
        n += ((feedId == 0U || m_articles[RingSlot(i)].feedId == feedId) &&
              !m_articles[RingSlot(i)].IsRead())
                 ? 1U
                 : 0U;
    }
    return n;
}

std::size_t RssFeedStore::FilterArticles(const RssFilter& filter,
                                         std::span<std::uint32_t> outIds) const noexcept
{
    std::size_t n = 0U;
    for (std::size_t rev = 0U; rev < m_articleCount && n < outIds.size(); ++rev)
    {
        const RssArticle& a = m_articles[RingSlot((m_articleCount - 1U) - rev)];
        if ((filter.feedId == 0U || a.feedId == filter.feedId) &&
            (!filter.unreadOnly || !a.IsRead()) && (!filter.savedOnly || a.IsSaved()))
        {
            outIds[n++] = a.articleId;
        }
    }
    return n;
}

} // namespace gbx::apps::rss_reader
