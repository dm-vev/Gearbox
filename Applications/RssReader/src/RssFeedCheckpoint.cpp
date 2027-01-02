/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   RssFeedCheckpoint.cpp
 *
 * Two-phase (validate-then-apply) checkpoint codec for `RssFeedStore`.
 * Ensures malformed envelopes never leave the in-memory store partially mutated.
 */

#include "gbx/Applications/RssReader/RssFeedStore.hpp"

#include <array>

#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"

namespace gbx::apps::rss_reader
{
using namespace gbx::foundation;
namespace
{
constexpr std::uint8_t kValidFlags =
    static_cast<std::uint8_t>(ArticleFlag::Read) | static_cast<std::uint8_t>(ArticleFlag::Saved);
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
    {
        return false;
    }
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
    {
        return false;
    }
    out.articleId = apply ? id.value() : out.articleId;
    out.feedId = apply ? feedId.value() : out.feedId;
    out.flags = apply ? flags.value() : out.flags;
    out.publishedMs = apply ? ts.value() : out.publishedMs;
    return ReadStr(r, out.title, apply) && ReadStr(r, out.snippet, apply);
}
} // namespace

Expected<std::size_t>
RssFeedStore::SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept
{
    std::array<std::uint8_t, kMaxPayloadBytes> payload{};
    BinaryWriter w{payload};
    bool ok = w.WriteU32(m_nextFeedId).is_ok() && w.WriteU32(m_nextArticleId).is_ok() &&
              w.WriteU16(static_cast<std::uint16_t>(m_feedCount)).is_ok();
    for (std::size_t i = 0U; i < m_feedCount && ok; ++i)
    {
        ok = w.WriteU32(m_feeds[i].feedId).is_ok() &&
             w.WriteLengthPrefixedString(m_feeds[i].title.view()).is_ok() &&
             w.WriteLengthPrefixedString(m_feeds[i].url.view()).is_ok();
    }
    ok = ok && w.WriteU16(static_cast<std::uint16_t>(m_articleCount)).is_ok();
    for (std::size_t i = 0U; i < m_articleCount && ok; ++i)
    {
        const RssArticle& a = m_articles[RingSlot(i)];
        ok = w.WriteU32(a.articleId).is_ok() && w.WriteU32(a.feedId).is_ok() &&
             w.WriteU8(a.flags).is_ok() && w.WriteU64(a.publishedMs).is_ok() &&
             w.WriteLengthPrefixedString(a.title.view()).is_ok() &&
             w.WriteLengthPrefixedString(a.snippet.view()).is_ok();
    }
    // Optional trailing URL table keeps pre-URL caches readable.
    for (std::size_t i = 0; i < m_articleCount && ok; ++i)
        ok = w.WriteLengthPrefixedString(m_articles[RingSlot(i)].url.view()).is_ok();
    if (!ok)
    {
        return unexpected(w.GetStatus().is_ok() ? Status{StatusCode::BufferTooSmall}
                                                : w.GetStatus());
    }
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
    {
        return StatusCode::MalformedPayload;
    }
    if (apply)
    {
        m_nextFeedId = nextFeed.value();
        m_nextArticleId = nextArt.value();
        m_feedCount = fCount.value();
    }
    RssFeed sFeed{};
    for (std::size_t i = 0U; i < fCount.value(); ++i)
    {
        if (!ReadFeed(r, apply ? m_feeds[i] : sFeed, apply))
        {
            return StatusCode::MalformedPayload;
        }
    }
    const auto aCount = r.ReadU16();
    if (!aCount.has_value() || aCount.value() > kMaxArticles)
    {
        return StatusCode::MalformedPayload;
    }
    if (apply)
    {
        m_articleHead = 0U;
        m_articleCount = aCount.value();
    }
    RssArticle sArt{};
    for (std::size_t i = 0U; i < aCount.value(); ++i)
    {
        if (!ReadArticle(r, apply ? m_articles[i] : sArt, apply))
        {
            return StatusCode::MalformedPayload;
        }
    }
    const bool links = !r.IsAtEnd();
    for (std::size_t i = 0; i < *aCount; ++i)
    {
        auto& url = apply ? m_articles[i].url : sArt.url;
        if (!links)
            url.clear();
        else if (!ReadStr(r, url, apply))
            return StatusCode::MalformedPayload;
    }
    return r.IsAtEnd() ? Status::ok() : StatusCode::MalformedPayload;
}

Status RssFeedStore::RestoreCheckpoint(std::span<const std::uint8_t> envelope) noexcept
{
    const auto payload =
        CheckpointEnvelope::Verify(kCheckpointMagic, kCheckpointSchemaVersion, envelope);
    if (!payload.has_value())
    {
        return payload.error();
    }
    // Two-phase decode: dry-run validate into scratch records before mutating live state.
    const Status valid = DecodePayload(payload.value(), false);
    return valid.is_ok() ? DecodePayload(payload.value(), true) : valid;
}

} // namespace gbx::apps::rss_reader
