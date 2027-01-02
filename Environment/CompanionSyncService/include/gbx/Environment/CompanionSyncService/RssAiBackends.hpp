/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   RssAiBackends.hpp
 *
 * CompanionSyncService backends for RSS/Atom/OPML syndication and streaming AI Assist.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Companion/BridgeMessageCodec.hpp"
#include "gbx/Environment/CompanionSyncService/OutboxDiskPersistence.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::companion_sync_service
{

struct ParsedRssArticle
{
    foundation::StaticString<96U> title{};
    foundation::StaticString<128U> link{};
    foundation::StaticString<160U> summary{};
};

struct OpmlSubscription
{
    foundation::StaticString<64U> title{};
    foundation::StaticString<128U> xmlUrl{};
};

// Zero-heap RSS 2.0 / Atom XML parser, OPML 2.0 importer/exporter, and SD article cache.
class RssSyncBackend
{
public:
    static constexpr std::uint32_t kCacheMagic = 0x43535352U; // "RSSC"
    static constexpr std::uint32_t kCacheSchema = 1U;
    static constexpr std::string_view kArticleCachePath = "/sd/rss/articles.gbx";

    [[nodiscard]] static foundation::Expected<std::size_t>
    BuildListFeedsFrame(std::uint32_t seqId, std::span<std::uint8_t> outFrame) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    BuildRefreshFrame(std::uint32_t seqId, bool filterFeed, std::uint64_t feedId,
                      std::span<std::uint8_t> outFrame) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    BuildSyncItemsFrame(std::uint32_t seqId, bool filterFeed, std::uint64_t feedId, bool refresh,
                        std::uint64_t sinceArticleId, std::uint16_t limit,
                        std::span<std::uint8_t> outFrame,
                        std::uint64_t after = UINT64_MAX) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    ParseFeedXml(std::string_view xml, std::span<ParsedRssArticle> outArticles) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    ImportOpml(std::string_view opmlXml, std::span<OpmlSubscription> outFeeds) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    ExportOpml(std::span<const OpmlSubscription> feeds, std::span<char> outOpmlXml) noexcept;

    [[nodiscard]] static foundation::Status
    SaveArticleCache(ISyncFileStore& store, std::span<const ParsedRssArticle> articles,
                     std::span<std::uint8_t> envelopeBuf,
                     std::span<std::uint8_t> scratchBuf) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    LoadArticleCache(ISyncFileStore& store, std::span<ParsedRssArticle> outArticles,
                     std::span<std::uint8_t> readBuf) noexcept;
};

struct AiChatTurn
{
    std::uint64_t requestId{0ULL};
    bool isAssistant{false};
    foundation::StaticString<192U> text{};
};

// Streaming AI Assist client matching gearbox_bridge.py ("ai_complete" + AI_CHUNK frames)
// with bounded SD chat history persistence (/sd/ai/history.gbx).
class AiSyncBackend
{
public:
    static constexpr std::size_t kMaxHistoryTurns = 12U;
    static constexpr std::uint32_t kHistoryMagic = 0x48434941U; // "AICH"
    static constexpr std::uint32_t kHistorySchema = 1U;
    static constexpr std::string_view kHistoryPath = "/sd/ai/history.gbx";

    [[nodiscard]] static foundation::Expected<std::size_t>
    BuildCompleteRequestFrame(std::uint32_t seqId, std::uint64_t requestId, std::string_view prompt,
                              std::string_view model, std::span<std::uint8_t> outFrame,
                              std::string_view clientId = {}) noexcept;

    void BeginStream(std::uint64_t requestId, std::string_view userPrompt) noexcept;

    // Appends an incoming AI_CHUNK; commits assistant turn into history when isFinal is true.
    [[nodiscard]] foundation::Status
    IngestStreamChunk(const api::companion::AiChunkMessage& chunk) noexcept;

    [[nodiscard]] bool IsStreamComplete() const noexcept { return m_streamComplete; }
    [[nodiscard]] std::string_view CurrentReply() const noexcept { return m_activeReply.view(); }
    [[nodiscard]] std::span<const AiChatTurn> History() const noexcept
    {
        return std::span<const AiChatTurn>{m_history.data(), m_historyCount};
    }

    [[nodiscard]] foundation::Status SaveHistory(ISyncFileStore& store,
                                                 std::span<std::uint8_t> envelopeBuf,
                                                 std::span<std::uint8_t> scratchBuf) const noexcept;

    [[nodiscard]] foundation::Status LoadHistory(ISyncFileStore& store,
                                                 std::span<std::uint8_t> readBuf) noexcept;

private:
    void PushTurn(const AiChatTurn& turn) noexcept;

    std::uint64_t m_activeRequestId{0ULL};
    std::uint32_t m_expectedChunkIndex{0U};
    bool m_streamComplete{false};
    foundation::StaticString<192U> m_activeReply{};
    std::array<AiChatTurn, kMaxHistoryTurns> m_history{};
    std::size_t m_historyCount{0U};
};

} // namespace gbx::environment::companion_sync_service
