/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   RssFeedStore.hpp
 *
 * Fixed-capacity offline RSS/Atom subscription store with ring-buffered
 * articles, zero-heap HTML snippet stripping, filtering, and versioned
 * checkpoint serialization.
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

namespace gbx::apps::rss_reader
{

/// Per-article state flag bits stored in `RssArticle::flags`.
enum class ArticleFlag : std::uint8_t
{
    None = 0U,                                   ///< Unread and unsaved.
    Read = static_cast<std::uint8_t>(1U << 0U),  ///< Marked as read by the user.
    Saved = static_cast<std::uint8_t>(1U << 1U), ///< Bookmarked for offline retention.
};

/// Subscribed RSS/Atom feed metadata record.
struct RssFeed
{
    std::uint32_t feedId{0U};                   ///< Monotonic non-zero feed identifier.
    gbx::foundation::StaticString<47U> title{}; ///< Display title (UTF-8).
    gbx::foundation::StaticString<95U> url{};   ///< Feed endpoint URL.
};

/// Cached RSS/Atom article entry stored in the bounded ring buffer.
struct RssArticle
{
    std::uint32_t articleId{0U};                ///< Monotonic non-zero article identifier.
    std::uint32_t feedId{0U};                   ///< Owning `RssFeed::feedId`.
    std::uint8_t flags{0U};                     ///< Bitmask of `ArticleFlag` values.
    std::uint64_t publishedMs{0ULL};            ///< Publication timestamp in milliseconds.
    gbx::foundation::StaticString<63U> title{}; ///< Plain-text article title.
    gbx::foundation::StaticString<255U> snippet{};
    gbx::foundation::StaticString<191U> url{}; ///< HTML-stripped summary snippet.

    [[nodiscard]] bool IsRead() const noexcept
    {
        return (flags & static_cast<std::uint8_t>(ArticleFlag::Read)) != 0U;
    }
    [[nodiscard]] bool IsSaved() const noexcept
    {
        return (flags & static_cast<std::uint8_t>(ArticleFlag::Saved)) != 0U;
    }
};

/// Query predicate for `RssFeedStore::FilterArticles()`.
struct RssFilter
{
    std::uint32_t feedId{0U}; ///< 0 matches all feeds; otherwise filters to one feed.
    bool unreadOnly{false};   ///< Restrict results to unread articles.
    bool savedOnly{false};    ///< Restrict results to saved/bookmarked articles.
};

/// Offline RSS/Atom subscription store with ring-buffered articles and zero-heap HTML stripping.
class RssFeedStore
{
public:
    static constexpr std::size_t kMaxFeeds = 8U;
    static constexpr std::size_t kMaxArticles = 16U;
    static constexpr std::size_t kMaxPayloadBytes = 11264U;
    static constexpr std::uint32_t kCheckpointMagic = 0x47525331U; // "GRS1"
    static constexpr std::uint32_t kCheckpointSchemaVersion = 1U;

    /// Strips markup tags and collapses whitespace from `html` into `outBuffer`.
    [[nodiscard]] static std::size_t StripHtmlSnippet(std::string_view html,
                                                      std::span<char> outBuffer) noexcept;

    /// Adds a new feed subscription and returns its assigned feed ID.
    [[nodiscard]] gbx::foundation::Expected<std::uint32_t>
    SubscribeFeed(std::string_view title, std::string_view url) noexcept;
    /// Removes a feed and any articles belonging to it.
    [[nodiscard]] gbx::foundation::Status UnsubscribeFeed(std::uint32_t feedId) noexcept;
    [[nodiscard]] const RssFeed* FindFeed(std::uint32_t feedId) const noexcept;
    [[nodiscard]] const RssFeed* FeedAt(std::size_t i) const noexcept
    {
        return i < m_feedCount ? &m_feeds[i] : nullptr;
    }

    // An overlapping bridge pull may replace only an unsaved article.
    [[nodiscard]] bool ReserveArticle() noexcept
    {
        if (m_articleCount < kMaxArticles)
        {
            return true;
        }
        std::size_t i = 0;
        while (i < m_articleCount && m_articles[RingSlot(i)].IsSaved())
        {
            ++i;
        }
        if (i == m_articleCount)
        {
            return false;
        }
        for (; i + 1 < m_articleCount; ++i)
        {
            m_articles[RingSlot(i)] = m_articles[RingSlot(i + 1)];
        }
        --m_articleCount;
        return true;
    }
    [[nodiscard]] std::size_t FeedCount() const noexcept { return m_feedCount; }

    /// Appends an article (evicting the oldest ring entry when full) and returns its ID.
    [[nodiscard]] gbx::foundation::Expected<std::uint32_t>
    PushArticle(std::uint32_t feedId, std::string_view title, std::string_view htmlBody,
                std::uint64_t publishedMs, std::string_view url = {}) noexcept;
    bool RemoveArticle(std::uint32_t id) noexcept
    {
        for (std::size_t i = 0; i < m_articleCount; ++i)
        {
            if (m_articles[RingSlot(i)].articleId != id)
                continue;
            for (; i + 1 < m_articleCount; ++i)
                m_articles[RingSlot(i)] = m_articles[RingSlot(i + 1)];
            m_articles[RingSlot(--m_articleCount)] = {};
            return true;
        }
        return false;
    }
    [[nodiscard]] gbx::foundation::Status SetRead(std::uint32_t articleId, bool read) noexcept
    {
        return SetFlag(articleId, ArticleFlag::Read, read);
    }
    [[nodiscard]] gbx::foundation::Status SetSaved(std::uint32_t articleId, bool saved) noexcept
    {
        return SetFlag(articleId, ArticleFlag::Saved, saved);
    }
    [[nodiscard]] const RssArticle* FindArticle(std::uint32_t articleId) const noexcept;

    [[nodiscard]] std::size_t ArticleCount() const noexcept { return m_articleCount; }
    [[nodiscard]] std::size_t TotalUnreadCount() const noexcept { return UnreadCountForFeed(0U); }
    [[nodiscard]] std::size_t UnreadCountForFeed(std::uint32_t feedId) const noexcept;
    [[nodiscard]] std::size_t SavedCount() const noexcept
    {
        std::size_t n = 0U;
        for (std::size_t i = 0U; i < m_articleCount; ++i)
        {
            n += m_articles[RingSlot(i)].IsSaved() ? 1U : 0U;
        }
        return n;
    }
    /// Writes IDs of articles matching `filter` into `outIds` and returns the count written.
    [[nodiscard]] std::size_t FilterArticles(const RssFilter& filter,
                                             std::span<std::uint32_t> outIds) const noexcept;

    /// Serializes feeds and articles into a sealed `CheckpointEnvelope`.
    [[nodiscard]] gbx::foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept;
    /// Validates first, then atomically replaces store state from `envelope`.
    [[nodiscard]] gbx::foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelope) noexcept;

private:
    [[nodiscard]] RssArticle* FindMutableArticle(std::uint32_t articleId) noexcept
    {
        return const_cast<RssArticle*>(
            const_cast<const RssFeedStore*>(this)->FindArticle(articleId));
    }
    [[nodiscard]] gbx::foundation::Status SetFlag(std::uint32_t articleId, ArticleFlag flag,
                                                  bool enabled) noexcept;
    [[nodiscard]] std::size_t RingSlot(std::size_t idx) const noexcept
    {
        return (m_articleHead + idx) % kMaxArticles;
    }
    [[nodiscard]] gbx::foundation::Status DecodePayload(std::span<const std::uint8_t> payload,
                                                        bool apply) noexcept;

    std::array<RssFeed, kMaxFeeds> m_feeds{};
    std::size_t m_feedCount{0U};
    std::uint32_t m_nextFeedId{1U};
    std::array<RssArticle, kMaxArticles> m_articles{};
    std::size_t m_articleHead{0U};
    std::size_t m_articleCount{0U};
    std::uint32_t m_nextArticleId{1U};
};

} // namespace gbx::apps::rss_reader
