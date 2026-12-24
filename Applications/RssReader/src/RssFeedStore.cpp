#include "gbx/Applications/RssReader/RssFeedStore.hpp"

#include <utility>

#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"

namespace gbx::apps::rss_reader
{
namespace
{
using namespace gbx::foundation;

constexpr std::uint8_t kValidFlags =
    static_cast<std::uint8_t>(ArticleFlag::Read) | static_cast<std::uint8_t>(ArticleFlag::Saved);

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
        if (MatchesElementName(html.substr(i), endTag))
        {
            const std::size_t close = html.find('>', i + endTag.size());
            return (close == std::string_view::npos) ? html.size() : (close + 1U);
        }
    return html.size();
}

[[nodiscard]] bool DecodeEntity(std::string_view tail, char& outChar, std::size_t& step) noexcept
{
    for (const auto& [token, ch] : kEntities)
        if (tail.starts_with(token))
        {
            outChar = ch;
            step = token.size();
            return true;
        }
    return false;
}

template <std::size_t Cap>
[[nodiscard]] bool ReadStr(BinaryReader& r, StaticString<Cap>& out, bool apply) noexcept
{
    const auto s = r.ReadLengthPrefixedString();
    return s.has_value() && s.value().size() <= Cap && (!apply || out.assign(s.value()));
}

[[nodiscard]] bool ReadFeed(BinaryReader& r, RssFeed& out, bool apply) noexcept
{
    const auto id = r.ReadU32();
    if (!id.has_value() || id.value() == 0U)
        return false;
    out.feedId = apply ? id.value() : out.feedId;
    return ReadStr(r, out.title, apply) && ReadStr(r, out.url, apply);
}

[[nodiscard]] bool ReadArticle(BinaryReader& r, RssArticle& out, bool apply) noexcept
{
    const auto id = r.ReadU32();
    const auto feedId = r.ReadU32();
    const auto flags = r.ReadU8();
    const auto ts = r.ReadU64();
    if (!id.has_value() || !feedId.has_value() || !flags.has_value() || !ts.has_value() ||
        id.value() == 0U || feedId.value() == 0U ||
        (flags.value() & static_cast<std::uint8_t>(~kValidFlags)) != 0U)
        return false;
    out.articleId = apply ? id.value() : out.articleId;
    out.feedId = apply ? feedId.value() : out.feedId;
    out.flags = apply ? flags.value() : out.flags;
    out.publishedMs = apply ? ts.value() : out.publishedMs;
    return ReadStr(r, out.title, apply) && ReadStr(r, out.snippet, apply);
}
} // namespace

std::size_t RssFeedStore::StripHtmlSnippet(std::string_view html, std::span<char> outBuf) noexcept
{
    if (outBuf.empty())
        return 0U;
    const std::size_t maxChars = outBuf.size() - 1U;
    std::size_t outLen = 0U;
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
                break;
            outBuf[outLen++] = ' ';
            pendingSpace = false;
        }
        outBuf[outLen++] = ch;
    }
    outBuf[outLen] = '\0';
    return outLen;
}

Expected<std::uint32_t> RssFeedStore::SubscribeFeed(std::string_view title,
                                                    std::string_view url) noexcept
{
    const std::string_view t = AsciiText::TrimWhitespace(title);
    const std::string_view u = AsciiText::TrimWhitespace(url);
    if (t.empty() || u.empty())
        return unexpected(Status{StatusCode::InvalidArgument});
    if (t.size() > 47U || u.size() > 95U)
        return unexpected(Status{StatusCode::BufferTooSmall});
    if (m_feedCount >= kMaxFeeds)
        return unexpected(Status{StatusCode::QueueFull});
    for (std::size_t i = 0U; i < m_feedCount; ++i)
        if (AsciiText::EqualsIgnoreCase(m_feeds[i].url.view(), u))
            return unexpected(Status{StatusCode::AlreadyExists});
    RssFeed feed{m_nextFeedId++, {}, {}};
    if (!feed.title.assign(t) || !feed.url.assign(u))
        return unexpected(Status{StatusCode::BufferTooSmall});
    m_feeds[m_feedCount++] = feed;
    return feed.feedId;
}

Status RssFeedStore::UnsubscribeFeed(std::uint32_t feedId) noexcept
{
    std::size_t idx = 0U;
    while (idx < m_feedCount && m_feeds[idx].feedId != feedId)
        ++idx;
    if (idx == m_feedCount)
        return StatusCode::NotFound;
    for (std::size_t i = idx + 1U; i < m_feedCount; ++i)
        m_feeds[i - 1U] = m_feeds[i];
    --m_feedCount;
    return Status::ok();
}

const RssFeed* RssFeedStore::FindFeed(std::uint32_t feedId) const noexcept
{
    for (std::size_t i = 0U; i < m_feedCount; ++i)
        if (m_feeds[i].feedId == feedId)
            return &m_feeds[i];
    return nullptr;
}

Expected<std::uint32_t> RssFeedStore::PushArticle(std::uint32_t feedId, std::string_view title,
                                                  std::string_view htmlBody,
                                                  std::uint64_t publishedMs) noexcept
{
    const std::string_view t = AsciiText::TrimWhitespace(title);
    if (FindFeed(feedId) == nullptr || t.empty())
        return unexpected(Status{StatusCode::InvalidArgument});
    if (t.size() > 63U)
        return unexpected(Status{StatusCode::BufferTooSmall});
    std::array<char, 128U> snippet{};
    const std::size_t len = StripHtmlSnippet(htmlBody, snippet);
    RssArticle art{m_nextArticleId++, feedId, 0U, publishedMs, {}, {}};
    if (!art.title.assign(t) || !art.snippet.assign(std::string_view{snippet.data(), len}))
        return unexpected(Status{StatusCode::InternalError});
    const bool wasFull = (m_articleCount == kMaxArticles);
    m_articles[(m_articleHead + m_articleCount) % kMaxArticles] = art;
    if (wasFull)
        m_articleHead = (m_articleHead + 1U) % kMaxArticles;
    else
        ++m_articleCount;
    return art.articleId;
}

Status RssFeedStore::SetFlag(std::uint32_t articleId, ArticleFlag flag, bool enabled) noexcept
{
    RssArticle* art = FindMutableArticle(articleId);
    if (art == nullptr)
        return StatusCode::NotFound;
    const auto bit = static_cast<std::uint8_t>(flag);
    art->flags = enabled ? static_cast<std::uint8_t>(art->flags | bit)
                         : static_cast<std::uint8_t>(art->flags & static_cast<std::uint8_t>(~bit));
    return Status::ok();
}

const RssArticle* RssFeedStore::FindArticle(std::uint32_t articleId) const noexcept
{
    for (std::size_t i = 0U; i < m_articleCount; ++i)
        if (m_articles[RingSlot(i)].articleId == articleId)
            return &m_articles[RingSlot(i)];
    return nullptr;
}

std::size_t RssFeedStore::UnreadCountForFeed(std::uint32_t feedId) const noexcept
{
    std::size_t n = 0U;
    for (std::size_t i = 0U; i < m_articleCount; ++i)
        n += ((feedId == 0U || m_articles[RingSlot(i)].feedId == feedId) &&
              !m_articles[RingSlot(i)].IsRead())
                 ? 1U
                 : 0U;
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
            outIds[n++] = a.articleId;
    }
    return n;
}

Expected<std::size_t>
RssFeedStore::SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept
{
    std::array<std::uint8_t, kMaxPayloadBytes> payload{};
    BinaryWriter w{payload};
    bool ok = w.WriteU32(m_nextFeedId).is_ok() && w.WriteU32(m_nextArticleId).is_ok() &&
              w.WriteU16(static_cast<std::uint16_t>(m_feedCount)).is_ok();
    for (std::size_t i = 0U; i < m_feedCount && ok; ++i)
        ok = w.WriteU32(m_feeds[i].feedId).is_ok() &&
             w.WriteLengthPrefixedString(m_feeds[i].title.view()).is_ok() &&
             w.WriteLengthPrefixedString(m_feeds[i].url.view()).is_ok();
    ok = ok && w.WriteU16(static_cast<std::uint16_t>(m_articleCount)).is_ok();
    for (std::size_t i = 0U; i < m_articleCount && ok; ++i)
    {
        const RssArticle& a = m_articles[RingSlot(i)];
        ok = w.WriteU32(a.articleId).is_ok() && w.WriteU32(a.feedId).is_ok() &&
             w.WriteU8(a.flags).is_ok() && w.WriteU64(a.publishedMs).is_ok() &&
             w.WriteLengthPrefixedString(a.title.view()).is_ok() &&
             w.WriteLengthPrefixedString(a.snippet.view()).is_ok();
    }
    if (!ok)
        return unexpected(w.GetStatus().is_ok() ? Status{StatusCode::BufferTooSmall}
                                                : w.GetStatus());
    return CheckpointEnvelope::Seal(kCheckpointMagic, kCheckpointSchemaVersion, w.WrittenSpan(),
                                    destination);
}

Status RssFeedStore::DecodePayload(std::span<const std::uint8_t> payload, bool apply) noexcept
{
    BinaryReader r{payload};
    const auto nextFeed = r.ReadU32();
    const auto nextArt = r.ReadU32();
    const auto fCount = r.ReadU16();
    if (!nextFeed.has_value() || !nextArt.has_value() || !fCount.has_value() ||
        nextFeed.value() == 0U || nextArt.value() == 0U || fCount.value() > kMaxFeeds)
        return StatusCode::MalformedPayload;
    if (apply)
    {
        m_nextFeedId = nextFeed.value();
        m_nextArticleId = nextArt.value();
        m_feedCount = fCount.value();
    }
    RssFeed sFeed{};
    for (std::size_t i = 0U; i < fCount.value(); ++i)
        if (!ReadFeed(r, apply ? m_feeds[i] : sFeed, apply))
            return StatusCode::MalformedPayload;
    const auto aCount = r.ReadU16();
    if (!aCount.has_value() || aCount.value() > kMaxArticles)
        return StatusCode::MalformedPayload;
    if (apply)
    {
        m_articleHead = 0U;
        m_articleCount = aCount.value();
    }
    RssArticle sArt{};
    for (std::size_t i = 0U; i < aCount.value(); ++i)
        if (!ReadArticle(r, apply ? m_articles[i] : sArt, apply))
            return StatusCode::MalformedPayload;
    return r.IsAtEnd() ? Status::ok() : StatusCode::MalformedPayload;
}

Status RssFeedStore::RestoreCheckpoint(std::span<const std::uint8_t> envelope) noexcept
{
    const auto payload =
        CheckpointEnvelope::Verify(kCheckpointMagic, kCheckpointSchemaVersion, envelope);
    if (!payload.has_value())
        return payload.error();
    const Status valid = DecodePayload(payload.value(), false);
    return valid.is_ok() ? DecodePayload(payload.value(), true) : valid;
}

} // namespace gbx::apps::rss_reader
