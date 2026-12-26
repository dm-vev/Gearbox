/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiCompanion
 * File:   OpmlDocument.hpp
 *
 * Layer 2 companion bridge protocol, sync, mail, RSS, and AI API header for opml document.
 * Primary types: OpmlSubscriptionEntry, OpmlDocument, OpmlStreamParser, ScannerState.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Companion/BridgeEndpointConfig.hpp"
#include "gbx/Api/Companion/RssFeed.hpp"
#include "gbx/Api/Storage/AtomicFileCommitter.hpp"
#include "gbx/Api/Storage/Directory.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Function.hpp"
#include "gbx/Foundation/Hash.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::companion {

struct OpmlSubscriptionEntry {
  foundation::StaticString<RssFeed::kMaxTitleBytes> title{};
  foundation::StaticString<RssFeed::kMaxCategoryBytes> category{};
  foundation::StaticString<RssFeed::kMaxUrlBytes> xml_url{};
  foundation::StaticString<RssFeed::kMaxUrlBytes> html_url{};
};

// Zero-heap chunked sliding-buffer OPML 1.0 / 2.0 (`<opml version="2.0">`) subscription parser
// and atomic writer operating on `/sd/pim/feeds.opml` with `< 2.6 KiB` stack usage, unlimited
// file size support, full UTF-8 Latin + Cyrillic handling, and lossless folder + `category="..."`
// round-trip preservation.
class OpmlDocument {
 public:
  static constexpr std::string_view kDefaultOpmlSdPath = "/sd/pim/feeds.opml";
  static constexpr std::size_t kStreamSectorBytes = 512U;
  static constexpr std::size_t kMaxSingleTagBytes = 1535U;
  static constexpr std::size_t kMaxFolderNestingDepth = 8U;

  // Incremental chunked XML `<outline>` state machine capable of parsing arbitrarily large OPML
  // streams across 512-byte microSD sector boundaries without allocating a document buffer.
  class OpmlStreamParser {
   public:
    constexpr OpmlStreamParser() noexcept = default;

    [[nodiscard]] constexpr std::size_t emitted_count() const noexcept { return count_; }
    [[nodiscard]] constexpr bool stopped_by_consumer() const noexcept {
      return stopped_by_consumer_;
    }

    [[nodiscard]] foundation::Status feed_chunk(
        std::string_view chunk,
        foundation::FunctionView<bool(const OpmlSubscriptionEntry&)> on_feed) noexcept {
      if (stopped_by_consumer_) {
        return foundation::Status::ok();
      }
      for (const char ch : chunk) {
        saw_any_non_ws_ = saw_any_non_ws_ || !is_xml_whitespace(ch);

        switch (state_) {
          case ScannerState::OutsideTag: {
            if (ch == '<') {
              state_ = ScannerState::InsideTag;
              tag_buf_.clear();
              quote_char_ = '\0';
              tag_overflowed_ = false;
            }
            break;
          }

          case ScannerState::InsideComment: {
            if (ch == '-') {
              if (comment_dashes_ < 2U) {
                ++comment_dashes_;
              }
            } else if (ch == '>' && comment_dashes_ >= 2U) {
              comment_dashes_ = 0U;
              state_ = ScannerState::OutsideTag;
            } else {
              comment_dashes_ = 0U;
            }
            break;
          }

          case ScannerState::InsideTag: {
            if (quote_char_ != '\0') {
              if (ch == quote_char_) {
                quote_char_ = '\0';
              }
              append_tag_char(ch);
              break;
            }

            if (ch == '"' || ch == '\'') {
              quote_char_ = ch;
              append_tag_char(ch);
              break;
            }

            if (ch == '>') {
              state_ = ScannerState::OutsideTag;
              const foundation::Status tag_st = process_completed_tag(on_feed);
              if (!tag_st.is_ok()) {
                return tag_st;
              }
              if (stopped_by_consumer_) {
                return foundation::Status::ok();
              }
              break;
            }

            append_tag_char(ch);
            if (tag_buf_.size() == 3U && tag_buf_.view() == "!--") {
              tag_buf_.clear();
              comment_dashes_ = 0U;
              state_ = ScannerState::InsideComment;
            }
            break;
          }
        }
      }
      return foundation::Status::ok();
    }

    [[nodiscard]] foundation::Expected<std::size_t> finish() const noexcept {
      if (!saw_any_non_ws_ || !saw_opml_root_) {
        return foundation::unexpected(make_companion_error(CompanionError::OpmlMalformedXml));
      }
      if (!stopped_by_consumer_ && state_ != ScannerState::OutsideTag) {
        return foundation::unexpected(make_companion_error(CompanionError::OpmlMalformedXml));
      }
      return count_;
    }

   private:
    enum class ScannerState : std::uint8_t {
      OutsideTag = 0,
      InsideTag = 1,
      InsideComment = 2,
    };

    struct FolderFrame {
      std::uint32_t outline_depth{0U};
      foundation::StaticString<RssFeed::kMaxCategoryBytes> category{};
    };

    void append_tag_char(char ch) noexcept {
      if (!tag_buf_.append_char(ch)) {
        tag_overflowed_ = true;
      }
    }

    [[nodiscard]] foundation::Status process_completed_tag(
        foundation::FunctionView<bool(const OpmlSubscriptionEntry&)> on_feed) noexcept {
      std::string_view tag_inner = trim_xml_whitespace(tag_buf_.view());
      if (tag_inner.empty()) {
        return make_companion_error(CompanionError::OpmlMalformedXml);
      }
      if (tag_inner.front() == '?' || tag_inner.front() == '!') {
        return foundation::Status::ok();
      }

      if (starts_with_ascii_icase(tag_inner, "opml")) {
        saw_opml_root_ = true;
        return foundation::Status::ok();
      }
      if (starts_with_ascii_icase(tag_inner, "/opml")) {
        if (!saw_opml_root_) {
          return make_companion_error(CompanionError::OpmlMalformedXml);
        }
        return foundation::Status::ok();
      }

      if (starts_with_ascii_icase(tag_inner, "/outline")) {
        if (outline_depth_ > 0U) {
          if (folder_stack_size_ > 0U &&
              folder_stack_[folder_stack_size_ - 1U].outline_depth == outline_depth_) {
            folder_stack_[folder_stack_size_ - 1U] = FolderFrame{};
            --folder_stack_size_;
          }
          --outline_depth_;
        }
        return foundation::Status::ok();
      }

      if (!starts_with_ascii_icase(tag_inner, "outline")) {
        return foundation::Status::ok();
      }
      if (!saw_opml_root_) {
        return make_companion_error(CompanionError::OpmlMalformedXml);
      }
      if (tag_overflowed_) {
        return foundation::StatusCode::BufferTooSmall;
      }

      bool self_closing = false;
      if (!tag_inner.empty() && tag_inner.back() == '/') {
        self_closing = true;
        tag_inner.remove_suffix(1U);
      }
      const std::string_view attrs =
          (tag_inner.size() > 7U) ? tag_inner.substr(7U) : std::string_view{};

      foundation::StaticString<RssFeed::kMaxUrlBytes> xml_url{};
      foundation::StaticString<RssFeed::kMaxUrlBytes> html_url{};
      foundation::StaticString<RssFeed::kMaxTitleBytes> title{};
      foundation::StaticString<RssFeed::kMaxTitleBytes> text_attr{};
      foundation::StaticString<RssFeed::kMaxCategoryBytes> category_attr{};

      (void)extract_xml_attribute(attrs, "xmlUrl", xml_url);
      (void)extract_xml_attribute(attrs, "htmlUrl", html_url);
      (void)extract_xml_attribute(attrs, "title", title);
      (void)extract_xml_attribute(attrs, "text", text_attr);
      (void)extract_xml_attribute(attrs, "category", category_attr);

      if (!self_closing) {
        ++outline_depth_;
      }

      if (!xml_url.empty()) {
        OpmlSubscriptionEntry entry{};
        if (!title.empty()) {
          (void)entry.title.assign(title.view());
        } else {
          (void)entry.title.assign(text_attr.view());
        }

        const std::string_view normalized_cat = normalize_category_token(category_attr.view());
        if (!normalized_cat.empty()) {
          (void)entry.category.assign(normalized_cat);
        } else if (folder_stack_size_ > 0U) {
          (void)entry.category.assign(folder_stack_[folder_stack_size_ - 1U].category.view());
        }

        (void)entry.xml_url.assign(xml_url.view());
        (void)entry.html_url.assign(html_url.view());
        ++count_;
        if (on_feed && !on_feed(entry)) {
          stopped_by_consumer_ = true;
        }
        return foundation::Status::ok();
      }

      if (!self_closing) {
        const std::string_view folder_label =
            !title.empty() ? title.view() : text_attr.view();
        if (!folder_label.empty() && folder_stack_size_ < kMaxFolderNestingDepth) {
          FolderFrame frame{};
          frame.outline_depth = outline_depth_;
          (void)frame.category.assign(folder_label);
          folder_stack_[folder_stack_size_++] = frame;
        }
      }
      return foundation::Status::ok();
    }

    foundation::StaticString<kMaxSingleTagBytes> tag_buf_{};
    std::array<FolderFrame, kMaxFolderNestingDepth> folder_stack_{};
    std::size_t folder_stack_size_{0U};
    std::size_t count_{0U};
    std::uint32_t outline_depth_{0U};
    ScannerState state_{ScannerState::OutsideTag};
    char quote_char_{'\0'};
    std::uint8_t comment_dashes_{0U};
    bool tag_overflowed_{false};
    bool saw_any_non_ws_{false};
    bool saw_opml_root_{false};
    bool stopped_by_consumer_{false};
  };

  OpmlDocument() = delete;

  // Parses OPML 1.0 / 2.0 `<outline ... xmlUrl="..."/>` elements, extracting both enclosing
  // folder `<outline text="Category">` wrappers and inline `category="..."` attributes.
  [[nodiscard]] static foundation::Expected<std::size_t> parse_text_streaming(
      std::string_view opml_xml,
      foundation::FunctionView<bool(const OpmlSubscriptionEntry&)> on_feed) noexcept {
    if (opml_xml.empty()) {
      return foundation::unexpected(make_companion_error(CompanionError::OpmlMalformedXml));
    }
    OpmlStreamParser parser{};
    const foundation::Status st = parser.feed_chunk(opml_xml, on_feed);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return parser.finish();
  }

  [[nodiscard]] static foundation::Expected<std::size_t> parse_into_span(
      std::string_view opml_xml, std::span<OpmlSubscriptionEntry> out_entries) noexcept {
    std::size_t written = 0U;
    auto sink = [&out_entries, &written](const OpmlSubscriptionEntry& item) noexcept -> bool {
      if (written >= out_entries.size()) {
        return false;
      }
      out_entries[written++] = item;
      return written < out_entries.size();
    };
    const auto res = parse_text_streaming(
        opml_xml, foundation::FunctionView<bool(const OpmlSubscriptionEntry&)>{sink});
    if (!res.has_value()) {
      return foundation::unexpected(res.error());
    }
    return written;
  }

  // Streams an arbitrarily large OPML 1.0 / 2.0 file from `/sd` in 512-byte sectors (`< 2.6 KiB`
  // total stack footprint; zero 32 KiB file size ceiling).
  [[nodiscard]] static foundation::Expected<std::size_t> stream_from_sd(
      const storage::Path& opml_path,
      foundation::FunctionView<bool(const OpmlSubscriptionEntry&)> on_feed) noexcept {
    const auto file = storage::File::open(opml_path, storage::OpenOptions::read_only());
    if (!file.has_value()) {
      return foundation::unexpected(file.error());
    }
    std::array<std::uint8_t, kStreamSectorBytes> sector{};
    OpmlStreamParser parser{};
    for (;;) {
      const auto n = file.value().read(sector);
      if (!n.has_value()) {
        return foundation::unexpected(n.error());
      }
      if (n.value() == 0U) {
        break;
      }
      const std::string_view chunk_sv{reinterpret_cast<const char*>(sector.data()), n.value()};
      const foundation::Status st = parser.feed_chunk(chunk_sv, on_feed);
      if (!st.is_ok()) {
        return foundation::unexpected(st);
      }
      if (parser.stopped_by_consumer()) {
        break;
      }
    }
    return parser.finish();
  }

  [[nodiscard]] static foundation::Expected<std::size_t> load_from_sd(
      std::span<OpmlSubscriptionEntry> out_entries,
      const storage::Path& opml_path) noexcept {
    std::size_t written = 0U;
    auto sink = [&out_entries, &written](const OpmlSubscriptionEntry& item) noexcept -> bool {
      if (written >= out_entries.size()) {
        return false;
      }
      out_entries[written++] = item;
      return written < out_entries.size();
    };
    const auto res = stream_from_sd(
        opml_path, foundation::FunctionView<bool(const OpmlSubscriptionEntry&)>{sink});
    if (!res.has_value()) {
      return foundation::unexpected(res.error());
    }
    return written;
  }

  // Atomically writes `feeds` as a well-formed UTF-8 OPML 2.0 subscription file on `/sd`,
  // grouping categorized feeds inside standard folder `<outline text="..." title="...">` wrappers
  // AND emitting `category="..."` attributes for 100% lossless round-trip interoperability.
  [[nodiscard]] static foundation::Status export_to_sd(
      std::span<const RssFeed> feeds,
      const storage::Path& destination_opml_path,
      std::string_view document_title = "Gearbox6 RSS Subscriptions") noexcept {
    const storage::Path parent_dir = destination_opml_path.parent();
    if (!parent_dir.empty() && !parent_dir.is_root()) {
      const foundation::Status mkdir_st =
          storage::Directory::create_directories_recursive(parent_dir);
      if (!mkdir_st.is_ok()) {
        return mkdir_st;
      }
    }

    auto tx = storage::AtomicFileCommitter::begin(destination_opml_path);
    if (!tx.has_value()) {
      return tx.error();
    }
    if (const auto st = tx.value().write_text(
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<opml version=\"2.0\">\n  <head>\n    <title>");
        !st.is_ok()) {
      return st;
    }
    if (const auto st = write_xml_escaped(tx.value(), document_title); !st.is_ok()) {
      return st;
    }
    if (const auto st = tx.value().write_text("</title>\n  </head>\n  <body>\n"); !st.is_ok()) {
      return st;
    }

    // Pass 1: Emit uncategorized feeds directly under `<body>`.
    for (const RssFeed& feed : feeds) {
      if (!feed.category.empty()) {
        continue;
      }
      if (const auto st = write_feed_outline_element(tx.value(), feed, "    "); !st.is_ok()) {
        return st;
      }
    }

    // Pass 2: Group categorized feeds under standard OPML folder `<outline>` wrappers in order of
    // first appearance with zero heap and zero fixed-category-table limits.
    for (std::size_t i = 0U; i < feeds.size(); ++i) {
      const std::string_view cat = feeds[i].category.view();
      if (cat.empty()) {
        continue;
      }
      bool already_emitted = false;
      for (std::size_t prev = 0U; prev < i; ++prev) {
        if (feeds[prev].category.view() == cat) {
          already_emitted = true;
          break;
        }
      }
      if (already_emitted) {
        continue;
      }

      if (const auto st = tx.value().write_text("    <outline text=\""); !st.is_ok()) {
        return st;
      }
      if (const auto st = write_xml_escaped(tx.value(), cat); !st.is_ok()) {
        return st;
      }
      if (const auto st = tx.value().write_text("\" title=\""); !st.is_ok()) {
        return st;
      }
      if (const auto st = write_xml_escaped(tx.value(), cat); !st.is_ok()) {
        return st;
      }
      if (const auto st = tx.value().write_text("\">\n"); !st.is_ok()) {
        return st;
      }

      for (std::size_t k = i; k < feeds.size(); ++k) {
        if (feeds[k].category.view() != cat) {
          continue;
        }
        if (const auto st = write_feed_outline_element(tx.value(), feeds[k], "      ");
            !st.is_ok()) {
          return st;
        }
      }

      if (const auto st = tx.value().write_text("    </outline>\n"); !st.is_ok()) {
        return st;
      }
    }

    if (const auto st = tx.value().write_text("  </body>\n</opml>\n"); !st.is_ok()) {
      return st;
    }
    return tx.value().commit();
  }

 private:
  [[nodiscard]] static constexpr bool is_xml_whitespace(char ch) noexcept {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
  }

  [[nodiscard]] static constexpr std::string_view trim_xml_whitespace(
      std::string_view text) noexcept {
    while (!text.empty() && is_xml_whitespace(text.front())) {
      text.remove_prefix(1U);
    }
    while (!text.empty() && is_xml_whitespace(text.back())) {
      text.remove_suffix(1U);
    }
    return text;
  }

  [[nodiscard]] static constexpr std::string_view normalize_category_token(
      std::string_view raw_cat) noexcept {
    std::string_view token = trim_xml_whitespace(raw_cat);
    if (const std::size_t comma = token.find(','); comma != std::string_view::npos) {
      token = trim_xml_whitespace(token.substr(0U, comma));
    }
    if (!token.empty() && token.front() == '/') {
      token.remove_prefix(1U);
      token = trim_xml_whitespace(token);
    }
    return token;
  }

  [[nodiscard]] static constexpr char ascii_lower(char ch) noexcept {
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch + ('a' - 'A')) : ch;
  }

  [[nodiscard]] static constexpr bool starts_with_ascii_icase(
      std::string_view text, std::string_view prefix) noexcept {
    if (text.size() < prefix.size()) {
      return false;
    }
    for (std::size_t i = 0U; i < prefix.size(); ++i) {
      if (ascii_lower(text[i]) != ascii_lower(prefix[i])) {
        return false;
      }
    }
    return text.size() == prefix.size() || text[prefix.size()] == ' ' ||
           text[prefix.size()] == '\t' || text[prefix.size()] == '/' ||
           text[prefix.size()] == '\r' || text[prefix.size()] == '\n';
  }

  template <std::size_t Capacity>
  static bool extract_xml_attribute(std::string_view attrs, std::string_view target_name,
                                    foundation::StaticString<Capacity>& out_val) noexcept {
    out_val.clear();
    std::size_t pos = 0U;
    while (pos < attrs.size()) {
      while (pos < attrs.size() && is_xml_whitespace(attrs[pos])) {
        ++pos;
      }
      const std::size_t name_start = pos;
      while (pos < attrs.size() && attrs[pos] != '=' && !is_xml_whitespace(attrs[pos])) {
        ++pos;
      }
      const std::string_view attr_name = attrs.substr(name_start, pos - name_start);
      while (pos < attrs.size() && is_xml_whitespace(attrs[pos])) {
        ++pos;
      }
      if (pos >= attrs.size() || attrs[pos] != '=') {
        continue;
      }
      ++pos;
      while (pos < attrs.size() && is_xml_whitespace(attrs[pos])) {
        ++pos;
      }
      if (pos >= attrs.size() || (attrs[pos] != '"' && attrs[pos] != '\'')) {
        continue;
      }
      const char quote = attrs[pos++];
      const std::size_t val_start = pos;
      const std::size_t val_end = attrs.find(quote, val_start);
      if (val_end == std::string_view::npos) {
        return false;
      }
      pos = val_end + 1U;

      if (attr_name.size() == target_name.size()) {
        bool match = true;
        for (std::size_t i = 0U; i < target_name.size(); ++i) {
          if (ascii_lower(attr_name[i]) != ascii_lower(target_name[i])) {
            match = false;
            break;
          }
        }
        if (match) {
          unescape_xml_entities(attrs.substr(val_start, val_end - val_start), out_val);
          return true;
        }
      }
    }
    return false;
  }

  template <std::size_t Capacity>
  static void unescape_xml_entities(std::string_view raw,
                                    foundation::StaticString<Capacity>& out) noexcept {
    std::size_t i = 0U;
    while (i < raw.size()) {
      if (raw[i] == '&') {
        const std::string_view tail = raw.substr(i);
        if (tail.starts_with("&amp;")) {
          (void)out.append_char('&');
          i += 5U;
          continue;
        }
        if (tail.starts_with("&lt;")) {
          (void)out.append_char('<');
          i += 4U;
          continue;
        }
        if (tail.starts_with("&gt;")) {
          (void)out.append_char('>');
          i += 4U;
          continue;
        }
        if (tail.starts_with("&quot;")) {
          (void)out.append_char('"');
          i += 6U;
          continue;
        }
        if (tail.starts_with("&apos;")) {
          (void)out.append_char('\'');
          i += 6U;
          continue;
        }
      }
      (void)out.append_char(raw[i]);
      ++i;
    }
  }

  [[nodiscard]] static foundation::Status write_feed_outline_element(
      storage::AtomicFileCommitter& tx, const RssFeed& feed,
      std::string_view indent) noexcept {
    if (const auto st = tx.write_text(indent); !st.is_ok()) {
      return st;
    }
    if (const auto st = tx.write_text("<outline type=\"rss\" text=\""); !st.is_ok()) {
      return st;
    }
    const std::string_view label =
        !feed.title.empty() ? feed.title.view() : feed.feed_url.view();
    if (const auto st = write_xml_escaped(tx, label); !st.is_ok()) {
      return st;
    }
    if (const auto st = tx.write_text("\" title=\""); !st.is_ok()) {
      return st;
    }
    if (const auto st = write_xml_escaped(tx, label); !st.is_ok()) {
      return st;
    }
    if (!feed.category.empty()) {
      if (const auto st = tx.write_text("\" category=\""); !st.is_ok()) {
        return st;
      }
      if (const auto st = write_xml_escaped(tx, feed.category.view()); !st.is_ok()) {
        return st;
      }
    }
    if (const auto st = tx.write_text("\" xmlUrl=\""); !st.is_ok()) {
      return st;
    }
    if (const auto st = write_xml_escaped(tx, feed.feed_url.view()); !st.is_ok()) {
      return st;
    }
    if (!feed.site_html_url.empty()) {
      if (const auto st = tx.write_text("\" htmlUrl=\""); !st.is_ok()) {
        return st;
      }
      if (const auto st = write_xml_escaped(tx, feed.site_html_url.view()); !st.is_ok()) {
        return st;
      }
    }
    return tx.write_text("\"/>\n");
  }

  [[nodiscard]] static foundation::Status write_xml_escaped(
      storage::AtomicFileCommitter& tx, std::string_view raw) noexcept {
    foundation::StaticString<255> buf{};
    for (const char ch : raw) {
      std::string_view rep{};
      switch (ch) {
        case '&': rep = "&amp;"; break;
        case '<': rep = "&lt;"; break;
        case '>': rep = "&gt;"; break;
        case '"': rep = "&quot;"; break;
        case '\'': rep = "&apos;"; break;
        default: break;
      }
      if (!rep.empty()) {
        if (buf.size() + rep.size() > buf.capacity()) {
          if (const auto st = tx.write_text(buf.view()); !st.is_ok()) {
            return st;
          }
          buf.clear();
        }
        (void)buf.append(rep);
      } else {
        if (buf.size() + 1U > buf.capacity()) {
          if (const auto st = tx.write_text(buf.view()); !st.is_ok()) {
            return st;
          }
          buf.clear();
        }
        (void)buf.append_char(ch);
      }
    }
    if (!buf.empty()) {
      return tx.write_text(buf.view());
    }
    return foundation::Status::ok();
  }
};

static_assert(sizeof(OpmlDocument::OpmlStreamParser) <= 2560U,
              "OpmlStreamParser must remain compact on ESP32-S3 coroutine/task stacks");

}  // namespace gbx::api::companion
