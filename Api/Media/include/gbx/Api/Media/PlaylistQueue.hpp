/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMedia
 * File:   PlaylistQueue.hpp
 *
 * Layer 2 audio streaming, codecs, playback, and alert-tone API header for playlist queue.
 * Primary types: RepeatMode, ShuffleMode, PlaylistItem, PlaylistPsramArena.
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

#include "gbx/Api/Media/AudioSampleFormat.hpp"
#include "gbx/Api/Storage/AtomicFileCommitter.hpp"
#include "gbx/Api/Storage/Directory.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Function.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::media {

enum class RepeatMode : std::uint8_t {
  Off = 0,
  RepeatOne = 1,
  RepeatAll = 2,
};

enum class ShuffleMode : std::uint8_t {
  Sequential = 0,
  Shuffled = 1,
};

struct PlaylistItem {
  static constexpr std::size_t kMaxDisplayTitleBytes = 95U;

  storage::Path track_path{};
  foundation::StaticString<kMaxDisplayTitleBytes> display_title{};
  std::uint64_t duration_seconds{0ULL};

  [[nodiscard]] std::string_view effective_title() const noexcept {
    return !display_title.empty() ? display_title.view() : track_path.stem();
  }
};

// PSRAM-friendly backing storage arena for large 128..2048-track playlists (allocated inside a
// World1 app/daemon PSRAM TLSF arena or static BSS rather than on narrow 4..8 KiB ESP32-S3 stacks).
template <std::size_t MaxItems = 256U>
struct PlaylistPsramArena {
  static_assert(MaxItems >= 1U && MaxItems <= 4096U);

  std::array<PlaylistItem, MaxItems> items{};
  std::array<std::uint16_t, MaxItems> play_order{};
};

// Chunked O(1)-memory Extended M3U8 (`.m3u8` / `.m3u` UTF-8 Latin + Cyrillic) streaming parser.
// Processes arbitrarily large playlists on `/sd` in 512-byte sector reads (`< 1 KiB` state!)
// without artificial 16 KiB truncation limits or stack-overflow scratch buffers.
class M3u8StreamParser {
 public:
  static constexpr std::size_t kMaxLineBytes = 511U;

  explicit M3u8StreamParser(const storage::Path& base_directory) noexcept
      : base_dir_(base_directory.empty() ? storage::Path::root() : base_directory) {}

  [[nodiscard]] foundation::Status feed_chunk(
      std::string_view chunk,
      foundation::FunctionView<bool(const PlaylistItem&)> on_item) noexcept {
    if (stopped_by_consumer_) {
      return foundation::Status::ok();
    }
    for (const char ch : chunk) {
      if (!bom_checked_) {
        if (bom_index_ == 0U && static_cast<std::uint8_t>(ch) == 0xEFU) {
          bom_index_ = 1U;
          continue;
        }
        if (bom_index_ == 1U && static_cast<std::uint8_t>(ch) == 0xBBU) {
          bom_index_ = 2U;
          continue;
        }
        if (bom_index_ == 2U && static_cast<std::uint8_t>(ch) == 0xBFU) {
          bom_checked_ = true;
          bom_index_ = 0U;
          continue;
        }
        bom_checked_ = true;
        // Emit any buffered partial non-BOM prefix bytes into `line_buf_`.
        if (bom_index_ >= 1U) {
          (void)line_buf_.append_char(static_cast<char>(0xEFU));
        }
        if (bom_index_ == 2U) {
          (void)line_buf_.append_char(static_cast<char>(0xBBU));
        }
        bom_index_ = 0U;
      }

      if (ch == '\n') {
        const foundation::Status line_st = commit_current_line(on_item);
        if (!line_st.is_ok() || stopped_by_consumer_) {
          return line_st;
        }
        continue;
      }
      if (ch == '\r') {
        continue;
      }
      if (!discarding_long_comment_) {
        if (!line_buf_.append_char(ch)) {
          if (!line_buf_.empty() && line_buf_.view().front() == '#') {
            discarding_long_comment_ = true;
          } else {
            return foundation::StatusCode::PathTooLong;
          }
        }
      }
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Expected<std::size_t> finish(
      foundation::FunctionView<bool(const PlaylistItem&)> on_item) noexcept {
    if (!stopped_by_consumer_ && !line_buf_.empty()) {
      const foundation::Status st = commit_current_line(on_item);
      if (!st.is_ok()) {
        return foundation::unexpected(st);
      }
    }
    return emitted_count_;
  }

  [[nodiscard]] constexpr std::size_t emitted_count() const noexcept { return emitted_count_; }

 private:
  [[nodiscard]] foundation::Status commit_current_line(
      foundation::FunctionView<bool(const PlaylistItem&)> on_item) noexcept {
    std::string_view line = line_buf_.view();
    const bool was_discarded_comment = discarding_long_comment_;
    discarding_long_comment_ = false;
    if (was_discarded_comment) {
      line_buf_.clear();
      return foundation::Status::ok();
    }

    while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) {
      line.remove_prefix(1U);
    }
    while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) {
      line.remove_suffix(1U);
    }
    if (line.empty()) {
      line_buf_.clear();
      return foundation::Status::ok();
    }

    if (line.starts_with("#EXTINF:")) {
      std::string_view meta = line.substr(8U);
      pending_duration_sec_ = 0ULL;
      std::size_t idx = 0U;
      if (idx < meta.size() && meta[idx] == '-') {
        ++idx;
        while (idx < meta.size() && meta[idx] >= '0' && meta[idx] <= '9') {
          ++idx;
        }
      } else {
        while (idx < meta.size() && meta[idx] >= '0' && meta[idx] <= '9') {
          pending_duration_sec_ =
              (pending_duration_sec_ * 10ULL) + static_cast<std::uint64_t>(meta[idx] - '0');
          ++idx;
        }
      }
      const std::size_t comma = meta.find(',', idx);
      pending_title_.clear();
      if (comma != std::string_view::npos && comma + 1U < meta.size()) {
        (void)pending_title_.assign(meta.substr(comma + 1U));
      }
      line_buf_.clear();
      return foundation::Status::ok();
    }

    if (line.front() == '#') {
      line_buf_.clear();
      return foundation::Status::ok();
    }

    const auto resolved = (line.front() == '/') ? storage::Path::parse_normalized(line)
                                                : base_dir_.join(line);
    line_buf_.clear();
    if (!resolved.has_value()) {
      return resolved.error();
    }

    PlaylistItem entry{};
    entry.track_path = resolved.value();
    if (!pending_title_.empty()) {
      (void)entry.display_title.assign(pending_title_.view());
    }
    entry.duration_seconds = pending_duration_sec_;
    pending_title_.clear();
    pending_duration_sec_ = 0ULL;

    ++emitted_count_;
    if (on_item && !on_item(entry)) {
      stopped_by_consumer_ = true;
    }
    return foundation::Status::ok();
  }

  storage::Path base_dir_{};
  foundation::StaticString<kMaxLineBytes> line_buf_{};
  foundation::StaticString<PlaylistItem::kMaxDisplayTitleBytes> pending_title_{};
  std::uint64_t pending_duration_sec_{0ULL};
  std::size_t emitted_count_{0U};
  std::uint8_t bom_index_{0U};
  bool bom_checked_{false};
  bool discarding_long_comment_{false};
  bool stopped_by_consumer_{false};
};

// Deterministic stack-safe playback queue (`sizeof <= 3.2 KiB`) with optional bound PSRAM backing
// (`bind_external_storage` / `PlaylistPsramArena<N>`), shuffle permutation preservation, and
// chunked streaming Extended M3U8 (`.m3u8` UTF-8 Latin + Cyrillic) loader and saver.
class PlaylistQueue {
 public:
  static constexpr std::size_t kInlineQueueItems = 8U;
  static constexpr std::size_t kMaxExternalQueueItems = 4096U;

  constexpr PlaylistQueue() noexcept = default;

  constexpr PlaylistQueue(std::span<PlaylistItem> psram_items,
                          std::span<std::uint16_t> psram_play_order) noexcept {
    (void)bind_external_storage(psram_items, psram_play_order);
  }

  constexpr PlaylistQueue(const PlaylistQueue& other) noexcept { copy_from(other); }

  constexpr PlaylistQueue& operator=(const PlaylistQueue& other) noexcept {
    if (this != &other) {
      copy_from(other);
    }
    return *this;
  }

  constexpr PlaylistQueue(PlaylistQueue&&) noexcept = default;
  constexpr PlaylistQueue& operator=(PlaylistQueue&&) noexcept = default;
  ~PlaylistQueue() noexcept = default;

  // Binds an external PSRAM arena so this queue can hold hundreds or thousands of tracks without
  // growing `sizeof(PlaylistQueue)` on ESP32-S3 coroutine or thread stacks.
  constexpr foundation::Status bind_external_storage(
      std::span<PlaylistItem> psram_items,
      std::span<std::uint16_t> psram_play_order) noexcept {
    if (psram_items.empty() || psram_play_order.size() < psram_items.size() ||
        psram_items.size() > kMaxExternalQueueItems) {
      return foundation::StatusCode::InvalidArgument;
    }
    external_items_ = psram_items.data();
    external_order_ = psram_play_order.data();
    external_capacity_ = psram_items.size();
    count_ = 0U;
    order_cursor_ = 0U;
    return foundation::Status::ok();
  }

  template <std::size_t ArenaCap>
  constexpr void bind_arena(PlaylistPsramArena<ArenaCap>& arena) noexcept {
    (void)bind_external_storage(arena.items, arena.play_order);
  }

  [[nodiscard]] constexpr std::size_t capacity() const noexcept {
    return (external_items_ != nullptr) ? external_capacity_ : kInlineQueueItems;
  }
  [[nodiscard]] constexpr bool uses_external_psram() const noexcept {
    return external_items_ != nullptr;
  }
  [[nodiscard]] constexpr std::size_t size() const noexcept { return count_; }
  [[nodiscard]] constexpr bool empty() const noexcept { return count_ == 0U; }
  [[nodiscard]] constexpr bool full() const noexcept { return count_ >= capacity(); }
  [[nodiscard]] constexpr RepeatMode repeat_mode() const noexcept { return repeat_mode_; }
  [[nodiscard]] constexpr ShuffleMode shuffle_mode() const noexcept { return shuffle_mode_; }

  // Index in `[0, size())` of the currently active track in canonical playlist order.
  [[nodiscard]] constexpr std::size_t current_index() const noexcept {
    const auto ord = order_storage();
    return (count_ > 0U && order_cursor_ < count_) ? ord[order_cursor_] : 0U;
  }

  [[nodiscard]] constexpr foundation::Optional<PlaylistItem> current_item() const noexcept {
    if (count_ == 0U || order_cursor_ >= count_) {
      return foundation::kNullOpt;
    }
    const auto it = items_storage();
    const auto ord = order_storage();
    return it[ord[order_cursor_]];
  }

  [[nodiscard]] constexpr const PlaylistItem& item_at(std::size_t canonical_index) const noexcept {
    const auto it = items_storage();
    return it[canonical_index < count_ ? canonical_index : 0U];
  }

  [[nodiscard]] std::span<const PlaylistItem> items() const noexcept {
    return items_storage().subspan(0U, count_);
  }

  constexpr void clear() noexcept {
    count_ = 0U;
    order_cursor_ = 0U;
  }

  [[nodiscard]] foundation::Status append_item(const PlaylistItem& entry) noexcept {
    if (entry.track_path.empty()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (count_ >= capacity()) {
      return make_media_error(MediaError::PlaylistFull);
    }
    auto it = items_storage_mut();
    auto ord = order_storage_mut();
    const auto new_slot = static_cast<std::uint16_t>(count_);
    it[count_] = entry;
    ord[count_] = new_slot;
    ++count_;
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status append_track(const storage::Path& track_path,
                                                std::string_view title = "",
                                                std::uint64_t duration_seconds = 0ULL) noexcept {
    PlaylistItem entry{};
    entry.track_path = track_path;
    if (!title.empty()) {
      (void)entry.display_title.assign(title);
    }
    entry.duration_seconds = duration_seconds;
    return append_item(entry);
  }

  [[nodiscard]] constexpr foundation::Status select_index(std::size_t canonical_index) noexcept {
    if (canonical_index >= count_) {
      return foundation::StatusCode::OutOfRange;
    }
    const auto ord = order_storage();
    for (std::size_t pos = 0U; pos < count_; ++pos) {
      if (ord[pos] == canonical_index) {
        order_cursor_ = pos;
        return foundation::Status::ok();
      }
    }
    return foundation::StatusCode::InternalError;
  }

  constexpr void set_repeat_mode(RepeatMode mode) noexcept { repeat_mode_ = mode; }

  constexpr void set_shuffle_mode(ShuffleMode mode,
                                  std::uint64_t prng_seed = 0x9E3779B97F4A7C15ULL) noexcept {
    if (count_ == 0U) {
      shuffle_mode_ = mode;
      return;
    }
    auto ord = order_storage_mut();
    const std::uint16_t active_canonical = ord[order_cursor_];
    shuffle_mode_ = mode;
    for (std::size_t idx = 0U; idx < count_; ++idx) {
      ord[idx] = static_cast<std::uint16_t>(idx);
    }
    if (mode == ShuffleMode::Sequential) {
      order_cursor_ = active_canonical;
      return;
    }

    // Keep the currently playing track at order_cursor_ = 0 and deterministically shuffle [1..N).
    ord[0] = active_canonical;
    ord[active_canonical] = 0U;
    std::uint64_t state = (prng_seed != 0ULL) ? prng_seed : 0xD1B54A32D192ED03ULL;
    for (std::size_t i = count_ - 1U; i > 1U; --i) {
      state ^= state >> 12U;
      state ^= state << 25U;
      state ^= state >> 27U;
      const std::uint64_t rnd = state * 0x2545F4914F6CDD1DULL;
      const std::size_t j = 1U + static_cast<std::size_t>(rnd % i);
      const std::uint16_t tmp = ord[i];
      ord[i] = ord[j];
      ord[j] = tmp;
    }
    order_cursor_ = 0U;
  }

  // Advances to the next track according to `RepeatMode`; returns `kNullOpt` when end of queue reached.
  [[nodiscard]] constexpr foundation::Optional<PlaylistItem> advance_next(
      bool explicit_user_skip = false) noexcept {
    if (count_ == 0U) {
      return foundation::kNullOpt;
    }
    const auto it = items_storage();
    const auto ord = order_storage();
    if (!explicit_user_skip && repeat_mode_ == RepeatMode::RepeatOne) {
      return it[ord[order_cursor_]];
    }
    if (order_cursor_ + 1U < count_) {
      ++order_cursor_;
      return it[ord[order_cursor_]];
    }
    if (repeat_mode_ == RepeatMode::RepeatAll ||
        (explicit_user_skip && repeat_mode_ == RepeatMode::RepeatOne)) {
      order_cursor_ = 0U;
      return it[ord[0]];
    }
    return foundation::kNullOpt;
  }

  [[nodiscard]] constexpr foundation::Optional<PlaylistItem> step_previous() noexcept {
    if (count_ == 0U) {
      return foundation::kNullOpt;
    }
    const auto it = items_storage();
    const auto ord = order_storage();
    if (order_cursor_ > 0U) {
      --order_cursor_;
      return it[ord[order_cursor_]];
    }
    if (repeat_mode_ == RepeatMode::RepeatAll) {
      order_cursor_ = count_ - 1U;
      return it[ord[order_cursor_]];
    }
    return it[ord[0]];
  }

  // Parses UTF-8 `.m3u8` / `.m3u` playlist contents, resolving relative paths against `base_dir`.
  [[nodiscard]] foundation::Status parse_m3u8_text(std::string_view m3u8_text,
                                                   const storage::Path& base_dir) noexcept {
    clear();
    M3u8StreamParser parser{base_dir};
    foundation::Status add_error = foundation::Status::ok();
    auto sink = [this, &add_error](const PlaylistItem& parsed_item) noexcept -> bool {
      add_error = this->append_item(parsed_item);
      return add_error.is_ok();
    };
    const foundation::FunctionView<bool(const PlaylistItem&)> view{sink};
    const foundation::Status feed_st = parser.feed_chunk(m3u8_text, view);
    if (!feed_st.is_ok()) {
      return feed_st;
    }
    if (!add_error.is_ok()) {
      return add_error;
    }
    const auto fin = parser.finish(view);
    if (!fin.has_value()) {
      return fin.error();
    }
    return add_error;
  }

  // Streams an arbitrarily large `.m3u8` file from `/sd` in 512-byte sector chunks (`< 1.5 KiB`
  // total stack footprint!) invoking `on_item` for each track until EOF or `on_item` returns false.
  [[nodiscard]] static foundation::Expected<std::size_t> stream_m3u8_from_sd(
      const storage::Path& playlist_path,
      foundation::FunctionView<bool(const PlaylistItem&)> on_item) noexcept {
    const auto opened = storage::File::open(playlist_path, storage::OpenOptions::read_only());
    if (!opened.has_value()) {
      return foundation::unexpected(opened.error());
    }
    const storage::Path parent_dir = playlist_path.parent();
    M3u8StreamParser parser{parent_dir.empty() ? storage::Path::root() : parent_dir};
    std::array<std::uint8_t, 512U> sector_buf{};
    for (;;) {
      const auto n = opened.value().read(sector_buf);
      if (!n.has_value()) {
        return foundation::unexpected(n.error());
      }
      if (n.value() == 0U) {
        break;
      }
      const std::string_view chunk_sv{
          reinterpret_cast<const char*>(sector_buf.data()), n.value()};
      const foundation::Status st = parser.feed_chunk(chunk_sv, on_item);
      if (!st.is_ok()) {
        return foundation::unexpected(st);
      }
    }
    return parser.finish(on_item);
  }

  // Streams `.m3u8` entries from `/sd` directly into a caller-supplied (e.g. PSRAM) `out_items`
  // span starting at `entry_offset`, returning the number of items written into `out_items`.
  [[nodiscard]] static foundation::Expected<std::size_t> load_m3u8_from_sd(
      const storage::Path& playlist_path,
      std::span<PlaylistItem> out_items,
      std::size_t entry_offset = 0U) noexcept {
    if (out_items.empty()) {
      return std::size_t{0U};
    }
    std::size_t seen = 0U;
    std::size_t written = 0U;
    auto sink = [&out_items, &seen, &written, entry_offset](
                    const PlaylistItem& parsed_item) noexcept -> bool {
      if (seen++ < entry_offset) {
        return true;
      }
      if (written < out_items.size()) {
        out_items[written++] = parsed_item;
      }
      return written < out_items.size();
    };
    const auto res =
        stream_m3u8_from_sd(playlist_path, foundation::FunctionView<bool(const PlaylistItem&)>{sink});
    if (!res.has_value()) {
      return foundation::unexpected(res.error());
    }
    return written;
  }

  // Populates `*this` in place (whether inline or bound to a `PlaylistPsramArena`) by streaming
  // `playlist_path` in 512-byte sector chunks with zero stack `PlaylistQueue` temporaries.
  [[nodiscard]] foundation::Expected<std::size_t> load_m3u8_file(
      const storage::Path& playlist_path) noexcept {
    clear();
    foundation::Status add_st = foundation::Status::ok();
    auto sink = [this, &add_st](const PlaylistItem& parsed_item) noexcept -> bool {
      add_st = this->append_item(parsed_item);
      return add_st.is_ok();
    };
    const auto streamed =
        stream_m3u8_from_sd(playlist_path, foundation::FunctionView<bool(const PlaylistItem&)>{sink});
    if (!streamed.has_value()) {
      return foundation::unexpected(streamed.error());
    }
    if (!add_st.is_ok()) {
      return foundation::unexpected(add_st);
    }
    return count_;
  }

  // Atomically persists this queue as an Extended UTF-8 `.m3u8` file on microSD.
  [[nodiscard]] foundation::Status save_m3u8_to_sd(
      const storage::Path& destination_playlist_path) const noexcept {
    const storage::Path parent_dir = destination_playlist_path.parent();
    if (!parent_dir.empty()) {
      const foundation::Status mkdir_st =
          storage::Directory::create_directories_recursive(parent_dir);
      if (!mkdir_st.is_ok()) {
        return mkdir_st;
      }
    }
    auto tx = storage::AtomicFileCommitter::begin(destination_playlist_path);
    if (!tx.has_value()) {
      return tx.error();
    }
    if (const auto st = tx.value().write_text("#EXTM3U\n"); !st.is_ok()) {
      return st;
    }
    const auto it = items_storage();
    for (std::size_t idx = 0U; idx < count_; ++idx) {
      const PlaylistItem& item = it[idx];
      foundation::StaticString<384> entry_line{};
      (void)entry_line.append("#EXTINF:");
      (void)entry_line.append_unsigned(item.duration_seconds);
      (void)entry_line.append_char(',');
      (void)entry_line.append(item.effective_title());
      (void)entry_line.append_char('\n');
      (void)entry_line.append(item.track_path.view());
      (void)entry_line.append_char('\n');
      if (const auto st = tx.value().write_text(entry_line.view()); !st.is_ok()) {
        return st;
      }
    }
    return tx.value().commit();
  }

 private:
  [[nodiscard]] constexpr std::span<const PlaylistItem> items_storage() const noexcept {
    return (external_items_ != nullptr)
               ? std::span<const PlaylistItem>{external_items_, external_capacity_}
               : std::span<const PlaylistItem>{inline_items_.data(), kInlineQueueItems};
  }

  [[nodiscard]] constexpr std::span<PlaylistItem> items_storage_mut() noexcept {
    return (external_items_ != nullptr)
               ? std::span<PlaylistItem>{external_items_, external_capacity_}
               : std::span<PlaylistItem>{inline_items_.data(), kInlineQueueItems};
  }

  [[nodiscard]] constexpr std::span<const std::uint16_t> order_storage() const noexcept {
    return (external_order_ != nullptr)
               ? std::span<const std::uint16_t>{external_order_, external_capacity_}
               : std::span<const std::uint16_t>{inline_play_order_.data(), kInlineQueueItems};
  }

  [[nodiscard]] constexpr std::span<std::uint16_t> order_storage_mut() noexcept {
    return (external_order_ != nullptr)
               ? std::span<std::uint16_t>{external_order_, external_capacity_}
               : std::span<std::uint16_t>{inline_play_order_.data(), kInlineQueueItems};
  }

  constexpr void copy_from(const PlaylistQueue& other) noexcept {
    repeat_mode_ = other.repeat_mode_;
    shuffle_mode_ = other.shuffle_mode_;
    if (external_items_ != nullptr) {
      // Destination owns a bound PSRAM arena: copy elements into destination's PSRAM arena.
      const std::size_t copy_n =
          (other.count_ <= external_capacity_) ? other.count_ : external_capacity_;
      const auto src_it = other.items_storage();
      const auto src_ord = other.order_storage();
      for (std::size_t i = 0U; i < copy_n; ++i) {
        external_items_[i] = src_it[i];
        external_order_[i] = (src_ord[i] < copy_n) ? src_ord[i] : static_cast<std::uint16_t>(i);
      }
      count_ = copy_n;
      order_cursor_ = (other.order_cursor_ < copy_n) ? other.order_cursor_ : 0U;
      return;
    }

    if (other.external_items_ != nullptr && other.count_ > kInlineQueueItems) {
      // Share source's external PSRAM arena view when larger than inline fallback capacity.
      external_items_ = other.external_items_;
      external_order_ = other.external_order_;
      external_capacity_ = other.external_capacity_;
      count_ = other.count_;
      order_cursor_ = other.order_cursor_;
      return;
    }

    const std::size_t copy_n =
        (other.count_ <= kInlineQueueItems) ? other.count_ : kInlineQueueItems;
    const auto src_it = other.items_storage();
    const auto src_ord = other.order_storage();
    for (std::size_t i = 0U; i < copy_n; ++i) {
      inline_items_[i] = src_it[i];
      inline_play_order_[i] = src_ord[i];
    }
    count_ = copy_n;
    order_cursor_ = (other.order_cursor_ < copy_n) ? other.order_cursor_ : 0U;
  }

  std::array<PlaylistItem, kInlineQueueItems> inline_items_{};
  std::array<std::uint16_t, kInlineQueueItems> inline_play_order_{};
  PlaylistItem* external_items_{nullptr};
  std::uint16_t* external_order_{nullptr};
  std::size_t external_capacity_{0U};
  std::size_t count_{0U};
  std::size_t order_cursor_{0U};
  RepeatMode repeat_mode_{RepeatMode::Off};
  ShuffleMode shuffle_mode_{ShuffleMode::Sequential};
};

// Enforce bounded stack-friendly value size (< 4 KiB vs former 48.4 KiB).
static_assert(sizeof(PlaylistQueue) <= 4096U);

}  // namespace gbx::api::media
