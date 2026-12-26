/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiCompanion
 * File:   RssFeed.hpp
 *
 * Layer 2 companion bridge protocol, sync, mail, RSS, and AI API header for rss feed.
 * Primary types: RssFeedIdTag, ArticleFetchMode, RssFeed.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"

namespace gbx::api::companion {

struct RssFeedIdTag {};
using RssFeedId = foundation::StrongId<RssFeedIdTag, std::uint32_t>;

// Controls whether ESP32-S3 fetches Atom/RSS 2.0 XML directly over Wi-Fi or requests clean
// clutter-free full-article Markdown extracted by `gearbox-bridge`.
enum class ArticleFetchMode : std::uint8_t {
  DirectDeviceXmlFeed = 0,
  BridgeExtractedFullMarkdown = 1,
};

// Subscribed Atom 1.0 / RSS 2.0 feed metadata persisted on `/sd/pim/` and synced offline.
struct RssFeed {
  static constexpr std::size_t kMaxTitleBytes = 95U;
  static constexpr std::size_t kMaxCategoryBytes = 47U;
  static constexpr std::size_t kMaxUrlBytes = 191U;

  RssFeedId feed_id{};
  foundation::StaticString<kMaxTitleBytes> title{};
  foundation::StaticString<kMaxCategoryBytes> category{};
  foundation::StaticString<kMaxUrlBytes> feed_url{};
  foundation::StaticString<kMaxUrlBytes> site_html_url{};
  std::uint32_t unread_count{0U};
  std::uint32_t cached_article_count{0U};
  system::UtcTimestamp last_fetched_utc{};
  ArticleFetchMode fetch_mode{ArticleFetchMode::BridgeExtractedFullMarkdown};
  std::uint16_t max_retained_articles{50U};
  bool muted{false};

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (feed_url.empty() ||
        (!feed_url.starts_with("https://") && !feed_url.starts_with("http://"))) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (max_retained_articles == 0U) {
      return foundation::StatusCode::InvalidArgument;
    }
    return foundation::Status::ok();
  }
};

}  // namespace gbx::api::companion
