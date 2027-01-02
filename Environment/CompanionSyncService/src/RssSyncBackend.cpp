/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   RssSyncBackend.cpp
 *
 * Zero-heap RSS 2.0/Atom XML parser, OPML 2.0 import/export, and SD article cache.
 */

#include "gbx/Environment/CompanionSyncService/RssAiBackends.hpp"

#include <cstring>

#include "gbx/Api/Companion/BridgeFrameCodec.hpp"
#include "gbx/Api/Companion/CborMiniCodec.hpp"
#include "gbx/Environment/CompanionSyncService/TelegramMailBackends.hpp"
#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"

namespace gbx::environment::companion_sync_service
{
namespace fnd = foundation;

namespace
{

[[nodiscard]] std::string_view StripCdata(std::string_view text) noexcept
{
    text = fnd::AsciiText::TrimWhitespace(text);
    constexpr std::string_view kOpen = "<![CDATA[";
    constexpr std::string_view kClose = "]]>";
    if (text.size() >= kOpen.size() + kClose.size() && text.substr(0U, kOpen.size()) == kOpen &&
        text.substr(text.size() - kClose.size()) == kClose)
    {
        return text.substr(kOpen.size(), text.size() - kOpen.size() - kClose.size());
    }
    return text;
}

[[nodiscard]] std::string_view ExtractTagBody(std::string_view block, std::string_view openTag,
                                              std::string_view closeTag) noexcept
{
    const std::size_t start = block.find(openTag);
    if (start == std::string_view::npos)
    {
        return {};
    }
    const std::size_t contentStart = start + openTag.size();
    const std::size_t end = block.find(closeTag, contentStart);
    return (end != std::string_view::npos)
               ? StripCdata(block.substr(contentStart, end - contentStart))
               : std::string_view{};
}

[[nodiscard]] std::string_view ExtractXmlAttr(std::string_view tag,
                                              std::string_view attrName) noexcept
{
    const std::size_t pos = tag.find(attrName);
    const std::size_t eq = (pos != std::string_view::npos) ? tag.find('=', pos + attrName.size())
                                                           : std::string_view::npos;
    const std::size_t q1 =
        (eq != std::string_view::npos) ? tag.find('"', eq + 1U) : std::string_view::npos;
    const std::size_t q2 =
        (q1 != std::string_view::npos) ? tag.find('"', q1 + 1U) : std::string_view::npos;
    return (q2 != std::string_view::npos) ? tag.substr(q1 + 1U, q2 - q1 - 1U) : std::string_view{};
}

[[nodiscard]] bool AppendText(std::span<char> dst, std::size_t& off, std::string_view s) noexcept
{
    if (s.size() > (dst.size() - off))
    {
        return false;
    }
    if (!s.empty())
    {
        std::memcpy(dst.data() + off, s.data(), s.size());
        off += s.size();
    }
    return true;
}

} // namespace

fnd::Expected<std::size_t>
RssSyncBackend::BuildListFeedsFrame(std::uint32_t seqId, std::span<std::uint8_t> outFrame) noexcept
{
    std::array<std::uint8_t, 64U> cbor{};
    api::companion::CborWriter w{cbor};
    if (!w.WriteMapHeader(1U).is_ok() || !w.WriteText("op").is_ok() ||
        !w.WriteText("rss_list_feeds").is_ok())
    {
        return fnd::unexpected(w.GetStatus());
    }
    return api::companion::BridgeFrameCodec::Encode(api::companion::BridgeMessageType::OutboxPush,
                                                    seqId, w.WrittenSpan(), outFrame);
}

fnd::Expected<std::size_t>
RssSyncBackend::BuildRefreshFrame(std::uint32_t seqId, bool filterFeed, std::uint64_t feedId,
                                  std::span<std::uint8_t> outFrame) noexcept
{
    std::array<std::uint8_t, 96U> cbor{};
    api::companion::CborWriter w{cbor};
    const bool ok =
        w.WriteMapHeader(filterFeed ? 2U : 1U).is_ok() && w.WriteText("op").is_ok() &&
        w.WriteText("rss_refresh").is_ok() &&
        (!filterFeed || (w.WriteText("feed_id").is_ok() && w.WriteUInt(feedId).is_ok()));
    if (!ok)
    {
        return fnd::unexpected(w.GetStatus());
    }
    return api::companion::BridgeFrameCodec::Encode(api::companion::BridgeMessageType::OutboxPush,
                                                    seqId, w.WrittenSpan(), outFrame);
}

fnd::Expected<std::size_t>
RssSyncBackend::BuildSyncItemsFrame(std::uint32_t seqId, bool filterFeed, std::uint64_t feedId,
                                    bool refresh, std::uint64_t sinceArticleId, std::uint16_t limit,
                                    std::span<std::uint8_t> outFrame, std::uint64_t after) noexcept
{
    std::array<std::uint8_t, 128U> cbor{};
    api::companion::CborWriter w{cbor};
    const std::size_t fields = (filterFeed ? 4U : 3U) + (after != UINT64_MAX);
    const bool ok =
        w.WriteMapHeader(fields).is_ok() &&
        (!filterFeed || (w.WriteText("feed_id").is_ok() && w.WriteUInt(feedId).is_ok())) &&
        w.WriteText("refresh").is_ok() && w.WriteBool(refresh).is_ok() &&
        w.WriteText("since_article_id").is_ok() && w.WriteUInt(sinceArticleId).is_ok() &&
        w.WriteText("limit").is_ok() && w.WriteUInt(limit).is_ok() &&
        (after == UINT64_MAX || (w.WriteText("after").is_ok() && w.WriteUInt(after).is_ok()));
    if (!ok)
    {
        return fnd::unexpected(w.GetStatus());
    }
    return api::companion::BridgeFrameCodec::Encode(api::companion::BridgeMessageType::RssItem,
                                                    seqId, w.WrittenSpan(), outFrame);
}

fnd::Expected<std::size_t>
RssSyncBackend::ParseFeedXml(std::string_view xml, std::span<ParsedRssArticle> outArticles) noexcept
{
    if (xml.empty())
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MalformedPayload});
    }
    const bool isAtom = (xml.find("<entry") != std::string_view::npos);
    const std::string_view itemOpen = isAtom ? "<entry" : "<item";
    const std::string_view itemClose = isAtom ? "</entry>" : "</item>";
    std::size_t count = 0U;
    std::size_t pos = 0U;

    while (count < outArticles.size())
    {
        const std::size_t s = xml.find(itemOpen, pos);
        const std::size_t gt = (s != std::string_view::npos) ? xml.find('>', s + itemOpen.size())
                                                             : std::string_view::npos;
        const std::size_t e =
            (gt != std::string_view::npos) ? xml.find(itemClose, gt + 1U) : std::string_view::npos;
        if (e == std::string_view::npos)
        {
            break;
        }
        const std::string_view block = xml.substr(gt + 1U, e - gt - 1U);
        ParsedRssArticle art{};
        const std::string_view rawTitle = ExtractTagBody(block, "<title>", "</title>");
        std::string_view rawLink = ExtractTagBody(block, "<link>", "</link>");
        if (rawLink.empty() && isAtom)
        {
            const std::size_t lk = block.find("<link");
            const std::size_t lke =
                (lk != std::string_view::npos) ? block.find('>', lk) : std::string_view::npos;
            if (lke != std::string_view::npos)
            {
                rawLink = ExtractXmlAttr(block.substr(lk, lke - lk), "href");
            }
        }
        std::string_view rawDesc = ExtractTagBody(block, "<description>", "</description>");
        if (rawDesc.empty())
        {
            rawDesc = ExtractTagBody(block, "<summary>", "</summary>");
        }
        std::array<char, 160U> cleanDesc{};
        const auto cleanLen = MailSyncBackend::HtmlToPlainText(rawDesc, cleanDesc);
        const std::string_view cleanView =
            cleanLen.has_value() ? std::string_view{cleanDesc.data(), *cleanLen} : rawDesc;

        static_cast<void>(art.title.assign(rawTitle.substr(0U, art.title.capacity())));
        static_cast<void>(art.link.assign(rawLink.substr(0U, art.link.capacity())));
        static_cast<void>(art.summary.assign(cleanView.substr(0U, art.summary.capacity())));
        if (!art.title.empty())
        {
            outArticles[count++] = art;
        }
        pos = e + itemClose.size();
    }
    return count;
}

fnd::Expected<std::size_t> RssSyncBackend::ImportOpml(std::string_view opmlXml,
                                                      std::span<OpmlSubscription> outFeeds) noexcept
{
    std::size_t count = 0U;
    std::size_t pos = 0U;
    while (count < outFeeds.size())
    {
        const std::size_t s = opmlXml.find("<outline", pos);
        const std::size_t e =
            (s != std::string_view::npos) ? opmlXml.find('>', s + 8U) : std::string_view::npos;
        if (e == std::string_view::npos)
        {
            break;
        }
        const std::string_view tag = opmlXml.substr(s, e - s + 1U);
        const std::string_view url = ExtractXmlAttr(tag, "xmlUrl");
        std::string_view title = ExtractXmlAttr(tag, "text");
        if (title.empty())
        {
            title = ExtractXmlAttr(tag, "title");
        }
        if (!url.empty())
        {
            OpmlSubscription sub{};
            static_cast<void>(sub.title.assign(title.substr(0U, sub.title.capacity())));
            static_cast<void>(sub.xmlUrl.assign(url.substr(0U, sub.xmlUrl.capacity())));
            outFeeds[count++] = sub;
        }
        pos = e + 1U;
    }
    return count;
}

fnd::Expected<std::size_t> RssSyncBackend::ExportOpml(std::span<const OpmlSubscription> feeds,
                                                      std::span<char> outOpmlXml) noexcept
{
    std::size_t off = 0U;
    if (!AppendText(outOpmlXml, off,
                    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<opml version=\"2.0\"><body>\n"))
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
    }
    for (const auto& feed : feeds)
    {
        if (!AppendText(outOpmlXml, off, "  <outline type=\"rss\" text=\"") ||
            !AppendText(outOpmlXml, off, feed.title.view()) ||
            !AppendText(outOpmlXml, off, "\" xmlUrl=\"") ||
            !AppendText(outOpmlXml, off, feed.xmlUrl.view()) ||
            !AppendText(outOpmlXml, off, "\"/>\n"))
        {
            return fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
        }
    }
    if (!AppendText(outOpmlXml, off, "</body></opml>\n"))
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
    }
    return off;
}

fnd::Status RssSyncBackend::SaveArticleCache(ISyncFileStore& store,
                                             std::span<const ParsedRssArticle> articles,
                                             std::span<std::uint8_t> envelopeBuf,
                                             std::span<std::uint8_t> scratchBuf) noexcept
{
    fnd::BinaryWriter w{scratchBuf};
    if (!w.WriteU32(static_cast<std::uint32_t>(articles.size())).is_ok())
    {
        return w.GetStatus();
    }
    for (const auto& art : articles)
    {
        if (!w.WriteLengthPrefixedString(art.title.view()).is_ok() ||
            !w.WriteLengthPrefixedString(art.link.view()).is_ok() ||
            !w.WriteLengthPrefixedString(art.summary.view()).is_ok())
        {
            return w.GetStatus();
        }
    }
    const auto sealed =
        fnd::CheckpointEnvelope::Seal(kCacheMagic, kCacheSchema, w.WrittenSpan(), envelopeBuf);
    if (!sealed.has_value())
    {
        return sealed.error();
    }
    return store.WriteFileAtomic(kArticleCachePath, {envelopeBuf.data(), *sealed});
}

fnd::Expected<std::size_t>
RssSyncBackend::LoadArticleCache(ISyncFileStore& store, std::span<ParsedRssArticle> outArticles,
                                 std::span<std::uint8_t> readBuf) noexcept
{
    const auto len = store.ReadFile(kArticleCachePath, readBuf);
    if (!len.has_value())
    {
        return fnd::unexpected(len.error());
    }
    const auto payload =
        fnd::CheckpointEnvelope::Verify(kCacheMagic, kCacheSchema, {readBuf.data(), *len});
    if (!payload.has_value())
    {
        return fnd::unexpected(payload.error());
    }
    fnd::BinaryReader r{*payload};
    const auto count = r.ReadU32();
    if (!count.has_value() || *count > outArticles.size())
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::CheckpointCorrupt});
    }
    for (std::uint32_t i = 0U; i < *count; ++i)
    {
        const auto t = r.ReadLengthPrefixedString();
        const auto l = r.ReadLengthPrefixedString();
        const auto s = r.ReadLengthPrefixedString();
        if (!t || !l || !s || !outArticles[i].title.assign(*t) || !outArticles[i].link.assign(*l) ||
            !outArticles[i].summary.assign(*s))
        {
            return fnd::unexpected(fnd::Status{fnd::StatusCode::CheckpointCorrupt});
        }
    }
    return std::size_t{*count};
}

} // namespace gbx::environment::companion_sync_service
