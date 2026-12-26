/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiCompanion
 * File:   RssClient.hpp
 *
 * Layer 2 companion bridge protocol, sync, mail, RSS, and AI API header for rss client.
 * Primary types: RssClient.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Companion/OpmlDocument.hpp"
#include "gbx/Api/Companion/RssArticle.hpp"
#include "gbx/Api/Companion/RssFeed.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::api::companion {

// Offline-first RSS 2.0 / Atom 1.0 reader client supporting OPML 2.0 import/export on
// `/sd/pim/feeds.opml`, cached clean Markdown article streams on `/sd`, bilingual EN/RU offline
// full-text search across cached Markdown bodies, and coalesced Wi-Fi burst refreshes.
class RssClient {
 public:
  static constexpr std::string_view kServiceName = "gbx.companion.rss";
  static constexpr std::size_t kSearchSectorBytes = 512U;
  static constexpr std::size_t kMaxSearchOverlapBytes = 128U;

  RssClient() noexcept = default;
  explicit RssClient(ipc::RpcClient rpc_connection) noexcept
      : rpc_(std::move(rpc_connection)) {}

  RssClient(const RssClient&) = delete;
  RssClient& operator=(const RssClient&) = delete;
  RssClient(RssClient&&) noexcept = default;
  RssClient& operator=(RssClient&&) noexcept = default;
  ~RssClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<RssClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<RssClient>> async_connect(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<RssClient>> async_connect(
      const ipc::ServiceDirectory& directory,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto ep = co_await directory.async_connect_service(
        kServiceName, ipc::ServiceVersion{1U, 0U}, deadline, executor);
    if (!ep.has_value()) {
      co_return foundation::unexpected(ep.error());
    }
    co_return RssClient{
        ipc::RpcClient{std::move(ep.value()), ipc::protocol_id_from_name(kServiceName)}};
  }

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return rpc_.handle(); }

  // Imports subscriptions from an OPML 2.0 file on microSD (default `/sd/pim/feeds.opml`),
  // returning the number of newly added or updated feeds.
  [[nodiscard]] foundation::Expected<std::size_t> import_opml(
      const storage::Path& opml_sd_path,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Exports all active feed subscriptions atomically to `opml_sd_path` (e.g. `/sd/pim/feeds.opml`).
  [[nodiscard]] foundation::Expected<std::size_t> export_opml(
      const storage::Path& opml_sd_path,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<RssFeedId> add_subscription(
      std::string_view feed_url, std::string_view category = "",
      ArticleFetchMode fetch_mode = ArticleFetchMode::BridgeExtractedFullMarkdown,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status remove_subscription(
      RssFeedId feed_id,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<std::size_t> list_feeds(
      std::span<RssFeed> out_feeds,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<std::size_t> list_articles(
      std::span<RssArticle> out_articles,
      foundation::Optional<RssFeedId> feed_filter = foundation::kNullOpt,
      bool unread_only = false,
      bool starred_only = false,
      std::size_t offset = 0U,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Full-text UTF-8 (English Latin + Russian Cyrillic) local SD search across cached RSS/Atom
  // titles, summaries, authors, and `/sd/sys/cache/rss/<feed_id>/<article_id>.md` Markdown bodies.
  [[nodiscard]] foundation::Expected<std::size_t> search_local_articles(
      std::string_view utf8_query,
      std::span<RssArticle> out_matches,
      foundation::Optional<RssFeedId> feed_filter = foundation::kNullOpt,
      bool starred_only = false,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_search_local_articles(
      std::string_view utf8_query,
      std::span<RssArticle> out_matches,
      foundation::Optional<RssFeedId> feed_filter = foundation::kNullOpt,
      bool starred_only = false,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Zero-heap streaming EN/RU case-insensitive matcher evaluating `article`'s header metadata and
  // cached Markdown file on `/sd` across 512-byte sectors with UTF-8 boundary-safe overlap.
  [[nodiscard]] static foundation::Expected<bool> article_matches_query_on_sd(
      const RssArticle& article, std::string_view utf8_query) noexcept {
    if (utf8_query.empty()) {
      return true;
    }
    if (utf8_query.size() > kMaxSearchOverlapBytes) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    if (contains_en_ru_icase(article.title.view(), utf8_query) ||
        contains_en_ru_icase(article.summary.view(), utf8_query) ||
        contains_en_ru_icase(article.author.view(), utf8_query)) {
      return true;
    }
    if (!article.has_offline_markdown()) {
      return false;
    }

    const auto file =
        storage::File::open(article.content_markdown_sd_path, storage::OpenOptions::read_only());
    if (!file.has_value()) {
      if (file.error().code() == foundation::StatusCode::NotFound) {
        return false;
      }
      return foundation::unexpected(file.error());
    }

    std::array<std::uint8_t, kMaxSearchOverlapBytes + kSearchSectorBytes> window{};
    std::size_t carry_bytes = 0U;
    for (;;) {
      const auto n = file.value().read(
          std::span<std::uint8_t>{window.data() + carry_bytes, kSearchSectorBytes});
      if (!n.has_value()) {
        return foundation::unexpected(n.error());
      }
      if (n.value() == 0U) {
        break;
      }
      const std::size_t total = carry_bytes + n.value();
      const std::string_view window_sv{reinterpret_cast<const char*>(window.data()), total};
      if (contains_en_ru_icase(window_sv, utf8_query)) {
        return true;
      }

      const std::size_t desired_tail =
          (utf8_query.size() + 3U <= kMaxSearchOverlapBytes) ? (utf8_query.size() + 3U)
                                                             : kMaxSearchOverlapBytes;
      if (total <= desired_tail) {
        carry_bytes = total;
      } else {
        std::size_t tail_start = total - desired_tail;
        // Align overlap start onto a UTF-8 lead byte (`(b & 0xC0) != 0x80`).
        while (tail_start < total && (window[tail_start] & 0xC0U) == 0x80U) {
          ++tail_start;
        }
        carry_bytes = total - tail_start;
        if (carry_bytes > 0U) {
          std::memmove(window.data(), window.data() + tail_start, carry_bytes);
        }
      }
    }
    return false;
  }

  // Opens a read-only `storage::File` directly over the cached clean Markdown article on `/sd`.
  [[nodiscard]] foundation::Expected<storage::File> open_article_stream(
      const RssArticle& article) const noexcept {
    if (!article.has_offline_markdown()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::NotFound});
    }
    return storage::File::open(article.content_markdown_sd_path,
                               storage::OpenOptions::read_only());
  }

  [[nodiscard]] foundation::Status mark_read(
      RssArticleId article_id, bool read_state = true,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status mark_feed_all_read(
      RssFeedId feed_id,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Flips `starred_saved` and returns the updated star boolean (`true` = pinned on `/sd`).
  [[nodiscard]] foundation::Expected<bool> toggle_starred(
      RssArticleId article_id,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<std::size_t> refresh_feeds(
      foundation::Optional<RssFeedId> single_feed = foundation::kNullOpt,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_refresh_feeds(
      foundation::Optional<RssFeedId> single_feed = foundation::kNullOpt,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] static constexpr bool contains_en_ru_icase(
      std::string_view haystack, std::string_view needle) noexcept {
    if (needle.empty()) {
      return true;
    }
    if (haystack.empty()) {
      return false;
    }
    std::size_t h_pos = 0U;
    while (h_pos < haystack.size()) {
      std::size_t h_cur = h_pos;
      std::size_t n_cur = 0U;
      bool matched = true;
      while (n_cur < needle.size()) {
        if (h_cur >= haystack.size()) {
          matched = false;
          break;
        }
        const auto h_cp = foundation::utf8::decode_one(haystack.substr(h_cur));
        const auto n_cp = foundation::utf8::decode_one(needle.substr(n_cur));
        if (!h_cp.valid || !n_cp.valid || h_cp.byte_length == 0U || n_cp.byte_length == 0U) {
          matched = false;
          break;
        }
        if (fold_en_ru_cp(h_cp.codepoint) != fold_en_ru_cp(n_cp.codepoint)) {
          matched = false;
          break;
        }
        h_cur += h_cp.byte_length;
        n_cur += n_cp.byte_length;
      }
      if (matched) {
        return true;
      }
      const auto step = foundation::utf8::decode_one(haystack.substr(h_pos));
      h_pos += (step.byte_length > 0U) ? step.byte_length : 1U;
    }
    return false;
  }

 private:
  [[nodiscard]] static constexpr char32_t fold_en_ru_cp(char32_t cp) noexcept {
    if (cp >= U'A' && cp <= U'Z') {
      return cp + (U'a' - U'A');
    }
    if (cp >= 0x0410U && cp <= 0x042FU) {
      return cp + 0x20U;
    }
    if (cp == 0x0401U) {
      return 0x0451U;
    }
    return cp;
  }

  ipc::RpcClient rpc_{};
};

static_assert(RssClient::contains_en_ru_icase("Автономная радиосвязь LoRa на ESP32-S3", "РАДИОСВЯЗЬ"));
static_assert(RssClient::contains_en_ru_icase("Offline Markdown RSS Reader", "markdown"));

}  // namespace gbx::api::companion
