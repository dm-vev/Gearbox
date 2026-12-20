#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Api/Companion/RssFeed.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/StrongId.hpp"

namespace gbx::api::companion {

struct RssArticleIdTag {};
using RssArticleId = foundation::StrongId<RssArticleIdTag, std::uint64_t>;

// Offline-cached clean UTF-8 (Latin + Cyrillic) RSS/Atom article entry referencing a full
// Markdown body stored on `/sd/sys/cache/rss/<feed_id>/<article_id>.md`.
struct RssArticle {
  static constexpr std::size_t kMaxTitleBytes = 143U;
  static constexpr std::size_t kMaxAuthorBytes = 63U;
  static constexpr std::size_t kMaxUrlBytes = 191U;
  static constexpr std::size_t kMaxSummaryBytes = 255U;

  RssArticleId article_id{};
  RssFeedId feed_id{};
  foundation::StaticString<kMaxTitleBytes> title{};
  foundation::StaticString<kMaxAuthorBytes> author{};
  foundation::StaticString<kMaxUrlBytes> article_url{};
  system::UtcTimestamp published_utc{};
  bool read{false};
  bool starred_saved{false};
  std::uint16_t estimated_read_minutes{1U};
  foundation::StaticString<kMaxSummaryBytes> summary{};
  storage::Path content_markdown_sd_path{};

  [[nodiscard]] constexpr bool is_unread() const noexcept { return !read; }

  // Starred articles are permanently pinned on `/sd` against LRU cache pruning.
  [[nodiscard]] constexpr bool is_pinned_against_eviction() const noexcept {
    return starred_saved;
  }

  [[nodiscard]] bool has_offline_markdown() const noexcept {
    return !content_markdown_sd_path.empty();
  }
};

}  // namespace gbx::api::companion
