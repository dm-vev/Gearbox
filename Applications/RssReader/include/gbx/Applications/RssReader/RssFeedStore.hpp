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

enum class ArticleFlag : std::uint8_t
{
    None = 0U,
    Read = static_cast<std::uint8_t>(1U << 0U),
    Saved = static_cast<std::uint8_t>(1U << 1U),
};

struct RssFeed
{
    std::uint32_t feedId{0U};
    gbx::foundation::StaticString<47U> title{};
    gbx::foundation::StaticString<95U> url{};
};

struct RssArticle
{
    std::uint32_t articleId{0U};
    std::uint32_t feedId{0U};
    std::uint8_t flags{0U};
    std::uint64_t publishedMs{0ULL};
    gbx::foundation::StaticString<63U> title{};
    gbx::foundation::StaticString<127U> snippet{};

    [[nodiscard]] bool IsRead() const noexcept
    {
        return (flags & static_cast<std::uint8_t>(ArticleFlag::Read)) != 0U;
    }
    [[nodiscard]] bool IsSaved() const noexcept
    {
        return (flags & static_cast<std::uint8_t>(ArticleFlag::Saved)) != 0U;
    }
};

struct RssFilter
{
    std::uint32_t feedId{0U};
    bool unreadOnly{false};
    bool savedOnly{false};
};

// Offline RSS/Atom subscription store with ring-buffered articles and zero-heap HTML stripping.
class RssFeedStore
{
public:
    static constexpr std::size_t kMaxFeeds = 8U;
    static constexpr std::size_t kMaxArticles = 16U;
    static constexpr std::size_t kMaxPayloadBytes = 6144U;
    static constexpr std::uint32_t kCheckpointMagic = 0x47525331U;
    static constexpr std::uint32_t kCheckpointSchemaVersion = 1U;

    [[nodiscard]] static std::size_t StripHtmlSnippet(std::string_view html,
                                                      std::span<char> outBuffer) noexcept;

    [[nodiscard]] gbx::foundation::Expected<std::uint32_t>
    SubscribeFeed(std::string_view title, std::string_view url) noexcept;
    [[nodiscard]] gbx::foundation::Status UnsubscribeFeed(std::uint32_t feedId) noexcept;
    [[nodiscard]] const RssFeed* FindFeed(std::uint32_t feedId) const noexcept;
    [[nodiscard]] std::size_t FeedCount() const noexcept { return m_feedCount; }

    [[nodiscard]] gbx::foundation::Expected<std::uint32_t>
    PushArticle(std::uint32_t feedId, std::string_view title, std::string_view htmlBody,
                std::uint64_t publishedMs) noexcept;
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
    [[nodiscard]] std::size_t FilterArticles(const RssFilter& filter,
                                             std::span<std::uint32_t> outIds) const noexcept;

    [[nodiscard]] gbx::foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept;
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
