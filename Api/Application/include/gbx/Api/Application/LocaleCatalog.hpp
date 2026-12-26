/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiApplication
 * File:   LocaleCatalog.hpp
 *
 * Layer 2 application lifecycle, manifest, settings, and runtime API header for locale catalog.
 * Primary types: LocaleId, StringIdTag, PluralCategory, NormalizedUtf8Grapheme.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/Storage/SystemDirectories.hpp"
#include "gbx/Api/System/TimeZone.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Hash.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::api::application {

// Switchable system & application languages with full Cyrillic UTF-8 first-class support.
enum class LocaleId : std::uint8_t {
  English = 0U,
  Russian = 1U,
};

[[nodiscard]] constexpr std::string_view locale_code(LocaleId locale_id) noexcept {
  return (locale_id == LocaleId::Russian) ? "ru-RU" : "en-US";
}

[[nodiscard]] constexpr std::string_view locale_short_badge(LocaleId locale_id) noexcept {
  return (locale_id == LocaleId::Russian) ? "RU" : "EN";
}

struct StringIdTag {};
using StringId = foundation::StrongId<StringIdTag, std::uint32_t>;

// Folds a hierarchical localization key (`"mail.inbox.empty"`) into a compile-time 32-bit StringId.
[[nodiscard]] constexpr StringId string_id_from_key(std::string_view resource_key) noexcept {
  if (resource_key.empty()) {
    return StringId::invalid();
  }
  const std::uint64_t h64 = foundation::hash_fnv1a_64(resource_key);
  const auto folded = static_cast<std::uint32_t>((h64 >> 32U) ^ (h64 & 0xFFFF'FFFFULL));
  return StringId{folded != 0U ? folded : 1U};
}

// Slavic 3-form cardinal pluralization category (`1 сообщение`, `2 сообщения`, `5 сообщений`).
enum class PluralCategory : std::uint8_t {
  One = 0U,
  Few = 1U,
  Many = 2U,
};

[[nodiscard]] constexpr PluralCategory classify_plural(std::uint64_t count,
                                                       LocaleId locale_id) noexcept {
  if (locale_id == LocaleId::English) {
    return (count == 1ULL) ? PluralCategory::One : PluralCategory::Many;
  }
  const std::uint64_t mod10 = count % 10ULL;
  const std::uint64_t mod100 = count % 100ULL;
  if (mod10 == 1ULL && mod100 != 11ULL) {
    return PluralCategory::One;
  }
  if (mod10 >= 2ULL && mod10 <= 4ULL && (mod100 < 12ULL || mod100 > 14ULL)) {
    return PluralCategory::Few;
  }
  return PluralCategory::Many;
}

// --- Zero-heap NFC grapheme normalization & Latin + Cyrillic UTF-8 case folding ---

struct NormalizedUtf8Grapheme {
  char32_t codepoint{0U};
  std::size_t byte_length{0U};
  bool valid{false};
};

[[nodiscard]] constexpr bool is_combining_mark_codepoint(char32_t cp) noexcept {
  return (cp >= 0x0300U && cp <= 0x036FU) || (cp >= 0x0483U && cp <= 0x0489U);
}

// Decodes one UTF-8 grapheme cluster while performing lossless NFC composition of decomposed
// Cyrillic combining-mark sequences (matching `graphics::TextShaper::decode_grapheme`,
// `DESIGN_SYSTEM.md` §4):
//   - `Е/е + U+0308 -> Ё/ё` (`U+0401`/`U+0451`)
//   - `И/и + U+0306 -> Й/й` (`U+0419`/`U+0439`)
//   - `І/і + U+0308 -> Ї/ї` (`U+0407`/`U+0457`)
//   - `У/у + U+0306 -> Ў/ў` (`U+040E`/`U+045E`)
//   - `Е/е + U+0300 -> Ѐ/ѐ`, `И/и + U+0300 -> Ѝ/ѝ`, `Г/г + U+0301 -> Ѓ/ѓ`, `К/к + U+0301 -> Ќ/ќ`
[[nodiscard]] constexpr NormalizedUtf8Grapheme decode_nfc_grapheme(
    std::string_view remaining_utf8) noexcept {
  if (remaining_utf8.empty()) {
    return NormalizedUtf8Grapheme{0U, 0U, false};
  }
  const foundation::utf8::DecodedCodepoint base = foundation::utf8::decode_one(remaining_utf8);
  if (!base.valid || base.byte_length == 0U) {
    return NormalizedUtf8Grapheme{base.codepoint, base.byte_length, false};
  }

  std::size_t consumed = base.byte_length;
  char32_t composed = base.codepoint;
  bool all_valid = true;

  if (!is_combining_mark_codepoint(composed)) {
    while (consumed < remaining_utf8.size()) {
      const foundation::utf8::DecodedCodepoint next =
          foundation::utf8::decode_one(remaining_utf8.substr(consumed));
      if (!next.valid || next.byte_length == 0U) {
        if (consumed < remaining_utf8.size() && !next.valid) {
          all_valid = true;
        }
        break;
      }
      if (!is_combining_mark_codepoint(next.codepoint)) {
        break;
      }
      if (next.codepoint == 0x0308U) {
        if (composed == U'\u0415') {
          composed = U'\u0401';  // Е + ¨ -> Ё
        } else if (composed == U'\u0435') {
          composed = U'\u0451';  // е + ¨ -> ё
        } else if (composed == U'\u0406') {
          composed = U'\u0407';  // І + ¨ -> Ї
        } else if (composed == U'\u0456') {
          composed = U'\u0457';  // і + ¨ -> ї
        }
      } else if (next.codepoint == 0x0306U) {
        if (composed == U'\u0418') {
          composed = U'\u0419';  // И + ˘ -> Й
        } else if (composed == U'\u0438') {
          composed = U'\u0439';  // и + ˘ -> й
        } else if (composed == U'\u0423') {
          composed = U'\u040E';  // У + ˘ -> Ў
        } else if (composed == U'\u0443') {
          composed = U'\u045E';  // у + ˘ -> ў
        }
      } else if (next.codepoint == 0x0300U) {
        if (composed == U'\u0415') {
          composed = U'\u0400';  // Е + ` -> Ѐ
        } else if (composed == U'\u0435') {
          composed = U'\u0450';  // е + ` -> ѐ
        } else if (composed == U'\u0418') {
          composed = U'\u040D';  // И + ` -> Ѝ
        } else if (composed == U'\u0438') {
          composed = U'\u045D';  // и + ` -> ѝ
        }
      } else if (next.codepoint == 0x0301U) {
        if (composed == U'\u0413') {
          composed = U'\u0403';  // Г + ´ -> Ѓ
        } else if (composed == U'\u0433') {
          composed = U'\u0453';  // г + ´ -> ѓ
        } else if (composed == U'\u041A') {
          composed = U'\u040C';  // К + ´ -> Ќ
        } else if (composed == U'\u043A') {
          composed = U'\u045C';  // к + ´ -> ќ
        }
      }
      consumed += next.byte_length;
    }
  }

  return NormalizedUtf8Grapheme{composed, consumed, all_valid};
}

// Folds ASCII `A..Z`, Russian `А..Я` (`U+0410..U+042F`), `Ё`/`ё` (`U+0401`/`U+0451` -> `е` when
// `normalize_russian_yo_to_ye` is true so typing `е` matches `Артём` / `Счёт`), and extended
// Cyrillic `U+0400..U+040F -> U+0450..U+045F`.
[[nodiscard]] constexpr char32_t fold_case_codepoint(
    char32_t cp, bool normalize_russian_yo_to_ye = true) noexcept {
  if (cp >= U'A' && cp <= U'Z') {
    return cp + (U'a' - U'A');
  }
  if (cp >= 0x0410U && cp <= 0x042FU) {
    return cp + 0x20U;  // Cyrillic 'А'..'Я' -> 'а'..'я'
  }
  if (cp == 0x0401U || cp == 0x0451U) {
    return normalize_russian_yo_to_ye ? 0x0435U : 0x0451U;  // 'Ё'/'ё' -> 'е' or 'ё'
  }
  if (cp >= 0x0400U && cp <= 0x040FU) {
    return cp + 0x50U;
  }
  return cp;
}

[[nodiscard]] constexpr bool utf8_equals_case_insensitive(
    std::string_view lhs, std::string_view rhs,
    bool normalize_russian_yo_to_ye = true) noexcept {
  std::size_t lp = 0U;
  std::size_t rp = 0U;
  while (lp < lhs.size() && rp < rhs.size()) {
    const NormalizedUtf8Grapheme ld = decode_nfc_grapheme(lhs.substr(lp));
    const NormalizedUtf8Grapheme rd = decode_nfc_grapheme(rhs.substr(rp));
    if (!ld.valid || !rd.valid || ld.byte_length == 0U || rd.byte_length == 0U) {
      return false;
    }
    if (fold_case_codepoint(ld.codepoint, normalize_russian_yo_to_ye) !=
        fold_case_codepoint(rd.codepoint, normalize_russian_yo_to_ye)) {
      return false;
    }
    lp += ld.byte_length;
    rp += rd.byte_length;
  }
  return lp == lhs.size() && rp == rhs.size();
}

[[nodiscard]] constexpr bool utf8_starts_with_case_insensitive(
    std::string_view text, std::string_view prefix,
    bool normalize_russian_yo_to_ye = true) noexcept {
  std::size_t tp = 0U;
  std::size_t pp = 0U;
  while (pp < prefix.size()) {
    if (tp >= text.size()) {
      return false;
    }
    const NormalizedUtf8Grapheme td = decode_nfc_grapheme(text.substr(tp));
    const NormalizedUtf8Grapheme pd = decode_nfc_grapheme(prefix.substr(pp));
    if (!td.valid || !pd.valid || td.byte_length == 0U || pd.byte_length == 0U) {
      return false;
    }
    if (fold_case_codepoint(td.codepoint, normalize_russian_yo_to_ye) !=
        fold_case_codepoint(pd.codepoint, normalize_russian_yo_to_ye)) {
      return false;
    }
    tp += td.byte_length;
    pp += pd.byte_length;
  }
  return true;
}

// Substring search across Contacts, Notes, Books, and Mail supporting full NFC + Cyrillic folding.
[[nodiscard]] constexpr bool utf8_contains_case_insensitive(
    std::string_view haystack, std::string_view needle,
    bool normalize_russian_yo_to_ye = true) noexcept {
  if (needle.empty()) {
    return true;
  }
  std::size_t h_pos = 0U;
  while (h_pos < haystack.size()) {
    if (utf8_starts_with_case_insensitive(haystack.substr(h_pos), needle,
                                          normalize_russian_yo_to_ye)) {
      return true;
    }
    const NormalizedUtf8Grapheme step = decode_nfc_grapheme(haystack.substr(h_pos));
    h_pos += (step.byte_length > 0U) ? step.byte_length : 1U;
  }
  return false;
}

template <std::size_t Capacity>
[[nodiscard]] bool utf8_normalize_nfc_into(std::string_view source_utf8,
                                           foundation::StaticString<Capacity>& destination) noexcept {
  destination.clear();
  std::size_t pos = 0U;
  while (pos < source_utf8.size()) {
    const NormalizedUtf8Grapheme decoded = decode_nfc_grapheme(source_utf8.substr(pos));
    if (!decoded.valid || decoded.byte_length == 0U) {
      return false;
    }
    if (!destination.append_codepoint(decoded.codepoint)) {
      return false;
    }
    pos += decoded.byte_length;
  }
  return true;
}

template <std::size_t Capacity>
[[nodiscard]] bool utf8_fold_case_into(std::string_view source_utf8,
                                       foundation::StaticString<Capacity>& destination,
                                       bool normalize_russian_yo_to_ye = true) noexcept {
  destination.clear();
  std::size_t pos = 0U;
  while (pos < source_utf8.size()) {
    const NormalizedUtf8Grapheme decoded = decode_nfc_grapheme(source_utf8.substr(pos));
    if (!decoded.valid || decoded.byte_length == 0U) {
      return false;
    }
    const char32_t folded = fold_case_codepoint(decoded.codepoint, normalize_russian_yo_to_ye);
    if (!destination.append_codepoint(folded)) {
      return false;
    }
    pos += decoded.byte_length;
  }
  return true;
}

// Resolves the canonical packaged `.gblang` path `/sd/apps/<app_id>/lang/<en-US|ru-RU>.gblang`.
[[nodiscard]] inline foundation::Expected<storage::Path> locale_catalog_path_for_app(
    std::string_view app_id, LocaleId target_locale) noexcept {
  if (app_id.size() < 2U || app_id.size() > 31U) {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
  }
  for (char ch : app_id) {
    const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
                    ch == '.' || ch == '_' || ch == '-';
    if (!ok) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
  }
  foundation::StaticString<63U> rel{};
  if (!rel.assign(app_id) || !rel.append("/lang/") || !rel.append(locale_code(target_locale)) ||
      !rel.append(".gblang")) {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::PathTooLong});
  }
  return storage::SystemDirectories::resolve_subpath(
      storage::StandardDirectory::Applications, rel.view());
}

// --- Zero-heap binary `.gblang` string table format & O(log N) lookup view ---
//
// Binary `.gblang` layout (little-endian, 4-byte aligned, memory-mappable from Flash or SD):
//   Header (20 bytes):
//     [0..3]   magic           = 0x474E4C47 ("GLNG")
//     [4..5]   format_version  = 1
//     [6]      locale_id       = 0 (EN) or 1 (RU)
//     [7]      reserved        = 0
//     [8..11]  entry_count     (sorted strictly ascending by `string_id`)
//     [12..15] pool_size_bytes
//     [16..19] content_crc32   (IEEE CRC32 over index entries + UTF-8 string pool)
//   Index (`entry_count * 12` bytes):
//     [0..3]   string_id
//     [4..7]   pool_offset
//     [8..11]  byte_length
//   Pool (`pool_size_bytes` bytes of packed UTF-8 strings)
class LocaleCatalog {
 public:
  static constexpr std::uint32_t kBinaryMagic = 0x474E4C47U;  // "GLNG"
  static constexpr std::uint16_t kBinaryVersion = 1U;
  static constexpr std::size_t kHeaderSizeBytes = 20U;
  static constexpr std::size_t kEntrySizeBytes = 12U;

  constexpr LocaleCatalog() noexcept = default;

  [[nodiscard]] static constexpr LocaleCatalog empty_for_locale(LocaleId target_locale) noexcept {
    LocaleCatalog cat{};
    cat.locale_ = target_locale;
    return cat;
  }

  // Validates a memory-mapped or static `.gblang` binary image (including CRC32 when `verify_crc`)
  // and returns a zero-heap O(log N) `LocaleCatalog` view.
  [[nodiscard]] static foundation::Expected<LocaleCatalog> from_gblang_bytes(
      std::span<const std::uint8_t> binary_image, bool verify_crc = true) noexcept {
    if (binary_image.size() < kHeaderSizeBytes) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const std::uint32_t magic = foundation::read_little_endian_u32(binary_image.data() + 0U);
    const std::uint16_t ver = foundation::read_little_endian_u16(binary_image.data() + 4U);
    const std::uint8_t raw_loc = binary_image[6];
    const std::uint32_t count = foundation::read_little_endian_u32(binary_image.data() + 8U);
    const std::uint32_t pool_len = foundation::read_little_endian_u32(binary_image.data() + 12U);
    const std::uint32_t expected_crc =
        foundation::read_little_endian_u32(binary_image.data() + 16U);

    if (magic != kBinaryMagic) {
      return foundation::unexpected(
          foundation::Status{foundation::StatusCode::InvalidPackageMagic});
    }
    if (ver != kBinaryVersion) {
      return foundation::unexpected(
          foundation::Status{foundation::StatusCode::SchemaVersionMismatch});
    }
    if (raw_loc > static_cast<std::uint8_t>(LocaleId::Russian)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const std::uint64_t index_bytes = static_cast<std::uint64_t>(count) * kEntrySizeBytes;
    const std::uint64_t required_total = kHeaderSizeBytes + index_bytes + pool_len;
    if (required_total > binary_image.size()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }

    if (verify_crc) {
      const std::size_t body_bytes = static_cast<std::size_t>(index_bytes + pool_len);
      const std::uint32_t computed_crc =
          foundation::crc32_ieee(binary_image.data() + kHeaderSizeBytes, body_bytes);
      if (computed_crc != expected_crc) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::ChecksumMismatch});
      }
    }

    const std::uint8_t* index_base = binary_image.data() + kHeaderSizeBytes;
    std::uint32_t prev_id = 0U;
    for (std::uint32_t i = 0U; i < count; ++i) {
      const std::uint8_t* rec = index_base + (static_cast<std::size_t>(i) * kEntrySizeBytes);
      const std::uint32_t sid = foundation::read_little_endian_u32(rec + 0U);
      const std::uint32_t off = foundation::read_little_endian_u32(rec + 4U);
      const std::uint32_t len = foundation::read_little_endian_u32(rec + 8U);
      if (sid == 0U || (i > 0U && sid <= prev_id)) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
      }
      if (static_cast<std::uint64_t>(off) + len > pool_len) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
      }
      prev_id = sid;
    }

    LocaleCatalog cat{};
    cat.locale_ = static_cast<LocaleId>(raw_loc);
    cat.entry_count_ = count;
    cat.index_bytes_ = std::span<const std::uint8_t>{
        index_base, static_cast<std::size_t>(index_bytes)};
    cat.pool_bytes_ = std::span<const std::uint8_t>{
        index_base + static_cast<std::size_t>(index_bytes), pool_len};
    cat.loaded_from_binary_ = true;
    return cat;
  }

  // Loads a `.gblang` binary file from `gblang_path` into caller-owned `backing_arena` (zero heap)
  // and returns a CRC32-verified `LocaleCatalog` view bound to `backing_arena`.
  [[nodiscard]] static foundation::Expected<LocaleCatalog> load_from_file_into(
      const storage::Path& gblang_path, std::span<std::uint8_t> backing_arena,
      bool verify_crc = true) noexcept {
    auto opened = storage::File::open(gblang_path, storage::OpenOptions::read_only());
    if (!opened.has_value()) {
      return foundation::unexpected(opened.error());
    }
    const auto attrs = opened.value().attributes();
    if (!attrs.has_value()) {
      return foundation::unexpected(attrs.error());
    }
    if (attrs.value().size_bytes > backing_arena.size()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    const auto target_size = static_cast<std::size_t>(attrs.value().size_bytes);
    std::size_t offset = 0U;
    while (offset < target_size) {
      const auto chunk =
          opened.value().read(backing_arena.subspan(offset, target_size - offset));
      if (!chunk.has_value()) {
        return foundation::unexpected(chunk.error());
      }
      if (chunk.value() == 0U) {
        return foundation::unexpected(
            foundation::Status{foundation::StatusCode::MalformedPayload});
      }
      offset += chunk.value();
    }
    return from_gblang_bytes(backing_arena.subspan(0U, target_size), verify_crc);
  }

  [[nodiscard]] constexpr bool is_loaded() const noexcept { return loaded_from_binary_; }
  [[nodiscard]] constexpr LocaleId locale() const noexcept { return locale_; }
  [[nodiscard]] constexpr std::uint32_t entry_count() const noexcept { return entry_count_; }

  // O(log N) binary search over the `.gblang` index table (zero heap allocation).
  [[nodiscard]] foundation::Optional<std::string_view> try_lookup(StringId id) const noexcept {
    if (!id.is_valid() || entry_count_ == 0U) {
      return foundation::kNullOpt;
    }
    std::uint32_t low = 0U;
    std::uint32_t high = entry_count_;
    while (low < high) {
      const std::uint32_t mid = low + ((high - low) / 2U);
      const std::uint8_t* rec =
          index_bytes_.data() + (static_cast<std::size_t>(mid) * kEntrySizeBytes);
      const std::uint32_t mid_id = foundation::read_little_endian_u32(rec + 0U);
      if (mid_id == id.raw()) {
        const std::uint32_t off = foundation::read_little_endian_u32(rec + 4U);
        const std::uint32_t len = foundation::read_little_endian_u32(rec + 8U);
        return std::string_view{
            reinterpret_cast<const char*>(pool_bytes_.data() + off), len};
      }
      if (mid_id < id.raw()) {
        low = mid + 1U;
      } else {
        high = mid;
      }
    }
    return foundation::kNullOpt;
  }

  [[nodiscard]] std::string_view lookup(StringId id,
                                        std::string_view fallback_text = {}) const noexcept {
    const auto found = try_lookup(id);
    return found.has_value() ? found.value() : fallback_text;
  }

  [[nodiscard]] std::string_view lookup_key(std::string_view resource_key,
                                            std::string_view fallback_text = {}) const noexcept {
    return lookup(string_id_from_key(resource_key),
                  !fallback_text.empty() ? fallback_text : resource_key);
  }

 private:
  LocaleId locale_{LocaleId::English};
  bool loaded_from_binary_{false};
  std::uint32_t entry_count_{0U};
  std::span<const std::uint8_t> index_bytes_{};
  std::span<const std::uint8_t> pool_bytes_{};
};

// Deterministic zero-heap `.gblang` binary compiler for host tooling, tests, and built-in tables.
template <std::size_t MaxEntries = 64U, std::size_t MaxPoolBytes = 2048U>
class BinaryLocaleTableBuilder {
 public:
  explicit BinaryLocaleTableBuilder(LocaleId target_locale) noexcept : locale_(target_locale) {}

  [[nodiscard]] foundation::Status add_entry(StringId id, std::string_view utf8_value) noexcept {
    if (!id.is_valid()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (count_ >= MaxEntries || (pool_used_ + utf8_value.size()) > MaxPoolBytes) {
      return foundation::StatusCode::BufferTooSmall;
    }
    for (std::size_t idx = 0U; idx < count_; ++idx) {
      if (entries_[idx].id == id.raw()) {
        return foundation::StatusCode::AlreadyExists;
      }
    }

    const auto offset = static_cast<std::uint32_t>(pool_used_);
    if (!utf8_value.empty()) {
      std::memcpy(pool_.data() + pool_used_, utf8_value.data(), utf8_value.size());
      pool_used_ += utf8_value.size();
    }

    // Insertion-sort ascending by `id` so the emitted `.gblang` index is immediately binary-searchable.
    std::size_t insert_pos = count_;
    while (insert_pos > 0U && entries_[insert_pos - 1U].id > id.raw()) {
      entries_[insert_pos] = entries_[insert_pos - 1U];
      --insert_pos;
    }
    entries_[insert_pos] = RawEntry{id.raw(), offset, static_cast<std::uint32_t>(utf8_value.size())};
    ++count_;
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status add_key(std::string_view resource_key,
                                           std::string_view utf8_value) noexcept {
    return add_entry(string_id_from_key(resource_key), utf8_value);
  }

  [[nodiscard]] foundation::Expected<std::size_t> serialize_into(
      std::span<std::uint8_t> out_buffer) const noexcept {
    const std::size_t index_bytes = count_ * LocaleCatalog::kEntrySizeBytes;
    const std::size_t total_bytes = LocaleCatalog::kHeaderSizeBytes + index_bytes + pool_used_;
    if (out_buffer.size() < total_bytes) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }

    std::uint8_t* index_dst = out_buffer.data() + LocaleCatalog::kHeaderSizeBytes;
    for (std::size_t idx = 0U; idx < count_; ++idx) {
      std::uint8_t* rec = index_dst + (idx * LocaleCatalog::kEntrySizeBytes);
      foundation::write_little_endian_u32(rec + 0U, entries_[idx].id);
      foundation::write_little_endian_u32(rec + 4U, entries_[idx].offset);
      foundation::write_little_endian_u32(rec + 8U, entries_[idx].length);
    }
    if (pool_used_ > 0U) {
      std::memcpy(index_dst + index_bytes, pool_.data(), pool_used_);
    }

    const std::uint32_t body_crc =
        foundation::crc32_ieee(index_dst, index_bytes + pool_used_);
    foundation::write_little_endian_u32(out_buffer.data() + 0U, LocaleCatalog::kBinaryMagic);
    foundation::write_little_endian_u16(out_buffer.data() + 4U, LocaleCatalog::kBinaryVersion);
    out_buffer[6] = static_cast<std::uint8_t>(locale_);
    out_buffer[7] = 0U;
    foundation::write_little_endian_u32(out_buffer.data() + 8U,
                                        static_cast<std::uint32_t>(count_));
    foundation::write_little_endian_u32(out_buffer.data() + 12U,
                                        static_cast<std::uint32_t>(pool_used_));
    foundation::write_little_endian_u32(out_buffer.data() + 16U, body_crc);
    return total_bytes;
  }

 private:
  struct RawEntry {
    std::uint32_t id{0U};
    std::uint32_t offset{0U};
    std::uint32_t length{0U};
  };

  LocaleId locale_{LocaleId::English};
  std::array<RawEntry, MaxEntries> entries_{};
  std::size_t count_{0U};
  std::array<std::uint8_t, MaxPoolBytes> pool_{};
  std::size_t pool_used_{0U};
};

// Localized RU / EN date, clock, and compact communicator relative-age formatter (`320x240` dense).
class LocaleDateTimeFormatter {
 public:
  LocaleDateTimeFormatter() = delete;

  [[nodiscard]] static foundation::StaticString<15U> format_clock_hm(
      const system::CivilDateTime& local_time, bool use_24_hour = true) noexcept {
    foundation::StaticString<15U> out{};
    if (use_24_hour) {
      append_two_digits(out, local_time.hour % 24U);
      (void)out.append_char(':');
      append_two_digits(out, local_time.minute % 60U);
      return out;
    }
    const std::uint8_t raw_h = local_time.hour % 24U;
    const std::uint8_t h12 =
        (raw_h == 0U) ? 12U : (raw_h > 12 ? static_cast<std::uint8_t>(raw_h - 12U) : raw_h);
    (void)out.append_unsigned(h12);
    (void)out.append_char(':');
    append_two_digits(out, local_time.minute % 60U);
    (void)out.append(raw_h >= 12U ? " PM" : " AM");
    return out;
  }

  // `"19.12.2026"` (`Russian`) vs `"2026-12-19"` (`English`).
  [[nodiscard]] static foundation::StaticString<23U> format_numeric_date(
      const system::CivilDateTime& local_date, LocaleId locale_id) noexcept {
    foundation::StaticString<23U> out{};
    const auto safe_year = static_cast<std::uint32_t>(local_date.year >= 0 ? local_date.year : 0);
    if (locale_id == LocaleId::Russian) {
      append_two_digits(out, local_date.day);
      (void)out.append_char('.');
      append_two_digits(out, local_date.month);
      (void)out.append_char('.');
      (void)out.append_unsigned(safe_year);
    } else {
      (void)out.append_unsigned(safe_year);
      (void)out.append_char('-');
      append_two_digits(out, local_date.month);
      (void)out.append_char('-');
      append_two_digits(out, local_date.day);
    }
    return out;
  }

  // `"19 дек 2026"` (`Russian`) vs `"19 Dec 2026"` (`English`).
  [[nodiscard]] static foundation::StaticString<31U> format_short_date(
      const system::CivilDateTime& local_date, LocaleId locale_id,
      bool include_year = true) noexcept {
    static constexpr std::array<std::string_view, 12U> kMonthsEn{{
        "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec",
    }};
    static constexpr std::array<std::string_view, 12U> kMonthsRu{{
        "янв", "фев", "мар", "апр", "мая", "июн", "июл", "авг", "сен", "окт", "ноя", "дек",
    }};
    foundation::StaticString<31U> out{};
    (void)out.append_unsigned(local_date.day);
    (void)out.append_char(' ');
    const std::uint8_t m_idx =
        (local_date.month >= 1U && local_date.month <= 12U)
            ? static_cast<std::uint8_t>(local_date.month - 1U)
            : 0U;
    (void)out.append(locale_id == LocaleId::Russian ? kMonthsRu[m_idx] : kMonthsEn[m_idx]);
    if (include_year && local_date.year > 0) {
      (void)out.append_char(' ');
      (void)out.append_unsigned(static_cast<std::uint64_t>(local_date.year));
    }
    return out;
  }

  // Compact list-row age label (`"сейчас"`, `"5 мин"`, `"2 ч"`, `"вчера"`, `"4 дн."` /
  // `"now"`, `"5m"`, `"2h"`, `"yesterday"`, `"4d"`).
  [[nodiscard]] static foundation::StaticString<31U> format_relative_age(
      foundation::Duration elapsed_age, LocaleId locale_id,
      bool include_ago_suffix = false) noexcept {
    foundation::StaticString<31U> out{};
    const std::int64_t total_sec = elapsed_age.milliseconds() / 1000LL;
    if (total_sec < 60LL) {
      (void)out.assign(locale_id == LocaleId::Russian ? "сейчас" : "now");
      return out;
    }
    const std::int64_t total_min = total_sec / 60LL;
    if (total_min < 60LL) {
      (void)out.append_unsigned(static_cast<std::uint64_t>(total_min));
      if (locale_id == LocaleId::Russian) {
        (void)out.append(include_ago_suffix ? " мин назад" : " мин");
      } else {
        (void)out.append(include_ago_suffix ? "m ago" : "m");
      }
      return out;
    }
    const std::int64_t total_hours = total_min / 60LL;
    if (total_hours < 24LL) {
      (void)out.append_unsigned(static_cast<std::uint64_t>(total_hours));
      if (locale_id == LocaleId::Russian) {
        (void)out.append(include_ago_suffix ? " ч назад" : " ч");
      } else {
        (void)out.append(include_ago_suffix ? "h ago" : "h");
      }
      return out;
    }
    const std::int64_t total_days = total_hours / 24LL;
    if (total_days == 1LL) {
      (void)out.assign(locale_id == LocaleId::Russian ? "вчера" : "yesterday");
      return out;
    }
    (void)out.append_unsigned(static_cast<std::uint64_t>(total_days));
    if (locale_id == LocaleId::Russian) {
      (void)out.append(include_ago_suffix ? " дн. назад" : " дн.");
    } else {
      (void)out.append(include_ago_suffix ? "d ago" : "d");
    }
    return out;
  }

 private:
  template <std::size_t Cap>
  static void append_two_digits(foundation::StaticString<Cap>& dst, std::uint32_t value) noexcept {
    (void)dst.append_char(static_cast<char>('0' + ((value / 10U) % 10U)));
    (void)dst.append_char(static_cast<char>('0' + (value % 10U)));
  }
};

static_assert(utf8_equals_case_insensitive("Заметки Gearbox6", "заметки gearbox6"));
static_assert(utf8_contains_case_insensitive("Контакт: Артём Соколов", "артем"));
// Decomposed NFD Cyrillic `Е/е + U+0308` (`\xCC\x88`) and `И/и + U+0306` (`\xCC\x86`) tests:
static_assert(utf8_equals_case_insensitive("Арт\xD0\xB5\xCC\x88м", "АРТЁМ", false));
static_assert(utf8_equals_case_insensitive("Арт\xD0\x95\xCC\x88м", "артём", false));
static_assert(utf8_equals_case_insensitive("\xD0\x98\xCC\x86ошкар-Ола", "йошкар-ола"));
static_assert(utf8_contains_case_insensitive("Файл: отч\xD0\xB5\xCC\x88т_\xD0\xBC\xD0\xB0\xD0\xB8\xCC\x86.md",
                                             "ОТЧЁТ_МАЙ", false));
static_assert(!utf8_starts_with_case_insensitive("\xD0\xB8\xCC\x86огурт", "и"));
static_assert(classify_plural(1, LocaleId::Russian) == PluralCategory::One);
static_assert(classify_plural(3, LocaleId::Russian) == PluralCategory::Few);
static_assert(classify_plural(14, LocaleId::Russian) == PluralCategory::Many);
static_assert(classify_plural(21, LocaleId::Russian) == PluralCategory::One);

}  // namespace gbx::api::application
