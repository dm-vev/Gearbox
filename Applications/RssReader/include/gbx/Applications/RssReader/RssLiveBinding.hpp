/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: RssReader
 * File:   RssLiveBinding.hpp
 *
 * Live `/sd/cache/rss.ckpt` persistence, OPML feed export/sync trigger port,
 * and feed/article list scroll navigation for `RssFeedStore`.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Zero static mutable `.bss`/`.data`; caller provides checkpoint spans.
 *
 * Concurrency:
 *   - Single-threaded app-loop ownership.
 */

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Applications/RssReader/RssFeedStore.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::rss_reader
{

/// @brief Portable RSS sync + SD cache port for RssReader.
class IRssLivePort
{
public:
    virtual ~IRssLivePort() noexcept = default;

    [[nodiscard]] virtual foundation::Status RequestFeedRefresh(std::uint32_t feedId) noexcept = 0;
    [[nodiscard]] virtual foundation::Status
    WriteCache(std::string_view path, std::span<const std::uint8_t> data) noexcept = 0;
    [[nodiscard]] virtual foundation::Expected<std::size_t>
    ReadCache(std::string_view path, std::span<std::uint8_t> outData) noexcept = 0;
};

/// @brief Connects `RssFeedStore` to `/sd/cache/rss.ckpt`, refresh requests, and scrolling.
class RssLiveBinding
{
public:
    static constexpr std::string_view kCachePath = "/sd/cache/rss.ckpt";

    RssLiveBinding(RssFeedStore& store, IRssLivePort& port) noexcept
        : m_store(store)
        , m_port(port)
    {
    }

    [[nodiscard]] foundation::Status RefreshFeed(std::uint32_t feedId) noexcept
    {
        return m_port.RequestFeedRefresh(feedId);
    }

    [[nodiscard]] foundation::Status SaveState(std::span<std::uint8_t> envScratch) noexcept
    {
        const auto n = m_store.SaveCheckpoint(envScratch);
        if (!n.has_value())
        {
            return n.error();
        }
        return m_port.WriteCache(kCachePath,
                                 envScratch.subspan(0U, std::min(n.value(), envScratch.size())));
    }

    [[nodiscard]] foundation::Status LoadState(std::span<std::uint8_t> envScratch) noexcept
    {
        const auto n = m_port.ReadCache(kCachePath, envScratch);
        if (!n.has_value())
        {
            return n.error();
        }
        return m_store.RestoreCheckpoint(
            envScratch.subspan(0U, std::min(n.value(), envScratch.size())));
    }

    void ScrollFeeds(std::int32_t delta) noexcept
    {
        const std::size_t n = m_store.FeedCount();
        m_feedCursor = (n == 0U) ? 0U
                                 : static_cast<std::size_t>(std::clamp<std::int64_t>(
                                       static_cast<std::int64_t>(m_feedCursor) + delta, 0,
                                       static_cast<std::int64_t>(n - 1U)));
    }

    void ScrollArticles(std::int32_t delta) noexcept
    {
        const std::size_t n = m_store.ArticleCount();
        m_articleCursor = (n == 0U) ? 0U
                                    : static_cast<std::size_t>(std::clamp<std::int64_t>(
                                          static_cast<std::int64_t>(m_articleCursor) + delta, 0,
                                          static_cast<std::int64_t>(n - 1U)));
    }

    [[nodiscard]] RssFeedStore& Store() noexcept { return m_store; }
    [[nodiscard]] const RssFeedStore& Store() const noexcept { return m_store; }
    [[nodiscard]] std::size_t FeedCursor() const noexcept { return m_feedCursor; }
    [[nodiscard]] std::size_t ArticleCursor() const noexcept { return m_articleCursor; }

private:
    RssFeedStore& m_store;
    IRssLivePort& m_port;
    std::size_t m_feedCursor{0U};
    std::size_t m_articleCursor{0U};
};

} // namespace gbx::apps::rss_reader
