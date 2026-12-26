/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiStorage
 * File:   Path.hpp
 *
 * Layer 2 VFS file, directory, path, locking, and key-value storage API header for path.
 * Primary types: Path.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Hash.hpp"
#include "gbx/Foundation/PathView.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::api::storage {

// Owned zero-heap UTF-8 filesystem `Path` (`StaticString<255>`, 256 bytes null-terminated)
// enforcing both full-path (`<= 255` bytes) and per-component (`<= 63` UTF-8 bytes, matching
// `GBX_VFS_MAX_NAME_BYTES == 64`) limits with full Latin + Cyrillic codepoint safety.
class Path {
 public:
  static constexpr std::size_t kMaxPathBytes = 255U;
  static constexpr std::size_t kMaxComponentBytes = 63U;
  static constexpr std::string_view kAtomicTempSuffix = ".gbxtmp";
  static constexpr std::size_t kAtomicTempHexDigits = 8U;
  using ComponentIterator = foundation::PathView::ComponentIterator;

  constexpr Path() noexcept = default;

  // Validates UTF-8 encoding (accepting multi-byte Cyrillic/Unicode while rejecting overlongs,
  // surrogates, ASCII control bytes < 0x20, DEL 0x7F, and Windows backslashes '\\') and enforces
  // per-component byte length `<= kMaxComponentBytes` (`63` UTF-8 bytes).
  [[nodiscard]] static constexpr foundation::Status validate_utf8_lexical(
      std::string_view raw_text) noexcept {
    if (raw_text.empty()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (raw_text.size() > kMaxPathBytes) {
      return foundation::StatusCode::PathTooLong;
    }
    std::size_t pos = 0U;
    std::size_t component_bytes = 0U;
    while (pos < raw_text.size()) {
      const auto byte0 = static_cast<std::uint8_t>(raw_text[pos]);
      if (byte0 < 0x20U || byte0 == 0x7FU || raw_text[pos] == '\\') {
        return foundation::StatusCode::InvalidArgument;
      }
      if (raw_text[pos] == '/') {
        component_bytes = 0U;
        ++pos;
        continue;
      }
      const auto decoded = foundation::utf8::decode_one(raw_text.substr(pos));
      if (!decoded.valid || decoded.byte_length == 0U) {
        return foundation::StatusCode::InvalidArgument;
      }
      component_bytes += decoded.byte_length;
      if (component_bytes > kMaxComponentBytes) {
        return foundation::StatusCode::PathTooLong;
      }
      pos += decoded.byte_length;
    }
    return foundation::Status::ok();
  }

  // Formats a VFS-compliant atomic sibling temporary basename `.<utf8_stem_prefix>.<nonce8>.gbxtmp`
  // guaranteed to stay `<= max_component_budget` (`<= 63` UTF-8 bytes) without splitting any
  // multi-byte Cyrillic / Unicode codepoint.
  [[nodiscard]] static constexpr foundation::Expected<foundation::StaticString<kMaxComponentBytes>>
  format_atomic_temp_filename(std::string_view target_filename, std::uint64_t nonce,
                              std::size_t max_component_budget = kMaxComponentBytes) noexcept {
    const std::size_t effective_budget =
        (max_component_budget <= kMaxComponentBytes) ? max_component_budget : kMaxComponentBytes;
    // Fixed overhead: leading '.' (1) + separator '.' (1) + 8 hex digits + ".gbxtmp" (7) = 17B.
    constexpr std::size_t kFixedEnvelopeBytes =
        1U + 1U + kAtomicTempHexDigits + kAtomicTempSuffix.size();
    if (target_filename.empty() || target_filename == "." || target_filename == ".." ||
        target_filename.find('/') != std::string_view::npos) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    if (effective_budget <= kFixedEnvelopeBytes) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::PathTooLong});
    }

    const std::string_view raw_stem = foundation::PathView{target_filename}.file_stem();
    const std::string_view base_stem =
        (!raw_stem.empty() && raw_stem != "." && raw_stem != "..") ? raw_stem : std::string_view{"f"};
    const std::size_t max_stem_bytes = effective_budget - kFixedEnvelopeBytes;

    std::size_t safe_stem_len = 0U;
    while (safe_stem_len < base_stem.size()) {
      const auto cp = foundation::utf8::decode_one(base_stem.substr(safe_stem_len));
      if (!cp.valid || cp.byte_length == 0U) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
      }
      if ((safe_stem_len + cp.byte_length) > max_stem_bytes) {
        break;
      }
      safe_stem_len += cp.byte_length;
    }

    const std::string_view stem_prefix =
        (safe_stem_len > 0U) ? base_stem.substr(0U, safe_stem_len) : std::string_view{"f"};
    if (stem_prefix.size() > max_stem_bytes) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::PathTooLong});
    }

    constexpr std::string_view kHexDigits = "0123456789abcdef";
    char hex_buf[kAtomicTempHexDigits]{};
    const std::uint32_t folded_nonce =
        static_cast<std::uint32_t>((nonce >> 32U) ^ (nonce & 0xFFFF'FFFFULL));
    for (std::size_t i = 0U; i < kAtomicTempHexDigits; ++i) {
      const std::uint32_t shift =
          static_cast<std::uint32_t>((kAtomicTempHexDigits - 1U - i) * 4U);
      hex_buf[i] = kHexDigits[(folded_nonce >> shift) & 0x0FU];
    }

    foundation::StaticString<kMaxComponentBytes> out_name{};
    if (!out_name.append_char('.') || !out_name.append(stem_prefix) ||
        !out_name.append_char('.') ||
        !out_name.append(std::string_view{hex_buf, kAtomicTempHexDigits}) ||
        !out_name.append(kAtomicTempSuffix)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::PathTooLong});
    }
    return out_name;
  }

  // Builds a full sibling temporary `Path` in the same mount directory as `target_final_path`,
  // respecting both `kMaxComponentBytes` (63) and `kMaxPathBytes` (255).
  [[nodiscard]] static foundation::Expected<Path> make_atomic_temp_sibling(
      const Path& target_final_path, std::uint64_t nonce) noexcept {
    if (target_final_path.empty() || target_final_path.is_root()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const auto norm_res = target_final_path.normalize();
    if (!norm_res.has_value()) {
      return foundation::unexpected(norm_res.error());
    }
    const Path& norm_target = norm_res.value();
    const Path parent_dir = norm_target.parent();
    const std::string_view fname = norm_target.filename();

    std::size_t parent_overhead = 0U;
    if (!parent_dir.empty()) {
      parent_overhead = parent_dir.is_root() ? 1U : (parent_dir.size_bytes() + 1U);
    }
    if (parent_overhead >= kMaxPathBytes) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::PathTooLong});
    }
    const std::size_t remaining_path_budget = kMaxPathBytes - parent_overhead;
    const std::size_t component_budget =
        (remaining_path_budget < kMaxComponentBytes) ? remaining_path_budget : kMaxComponentBytes;

    const auto temp_name = format_atomic_temp_filename(fname, nonce, component_budget);
    if (!temp_name.has_value()) {
      return foundation::unexpected(temp_name.error());
    }
    if (parent_dir.empty()) {
      return parse_normalized(temp_name.value().view());
    }
    return parent_dir.join_single_component(temp_name.value().view());
  }

  [[nodiscard]] static foundation::Expected<Path> parse(std::string_view raw_utf8) noexcept {
    const foundation::Status valid_st = validate_utf8_lexical(raw_utf8);
    if (!valid_st.is_ok()) {
      return foundation::unexpected(valid_st);
    }
    Path result{};
    if (!result.storage_.assign(raw_utf8) || result.storage_.size() != raw_utf8.size()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::PathTooLong});
    }
    return result;
  }

  [[nodiscard]] static foundation::Expected<Path> parse_normalized(
      std::string_view raw_utf8) noexcept {
    const foundation::Status valid_st = validate_utf8_lexical(raw_utf8);
    if (!valid_st.is_ok()) {
      return foundation::unexpected(valid_st);
    }
    Path result{};
    const foundation::Status norm_st =
        foundation::normalize_lexical_path(raw_utf8, result.storage_);
    if (!norm_st.is_ok()) {
      return foundation::unexpected(norm_st);
    }
    const foundation::Status post_st = validate_utf8_lexical(result.storage_.view());
    if (!post_st.is_ok()) {
      return foundation::unexpected(post_st);
    }
    return result;
  }

  [[nodiscard]] static Path root() noexcept {
    Path r{};
    (void)r.storage_.assign("/");
    return r;
  }

  [[nodiscard]] std::string_view view() const noexcept { return storage_.view(); }
  [[nodiscard]] const char* c_str() const noexcept { return storage_.c_str(); }
  [[nodiscard]] foundation::PathView as_path_view() const noexcept {
    return foundation::PathView{storage_.view()};
  }

  [[nodiscard]] std::size_t size_bytes() const noexcept { return storage_.size(); }
  [[nodiscard]] std::size_t codepoint_count() const noexcept {
    return foundation::utf8::count_codepoints(storage_.view());
  }
  [[nodiscard]] bool empty() const noexcept { return storage_.empty(); }

  void clear() noexcept { storage_.clear(); }

  [[nodiscard]] bool is_absolute() const noexcept { return as_path_view().is_absolute(); }
  [[nodiscard]] bool is_relative() const noexcept { return as_path_view().is_relative(); }
  [[nodiscard]] bool is_root() const noexcept { return as_path_view().is_root(); }
  [[nodiscard]] bool has_dot_segments() const noexcept { return as_path_view().has_dot_segments(); }
  [[nodiscard]] bool has_parent_traversal() const noexcept {
    return as_path_view().has_parent_traversal();
  }

  [[nodiscard]] Path parent() const noexcept {
    const std::string_view parent_sv = as_path_view().parent_path().view();
    Path out{};
    if (!parent_sv.empty()) {
      (void)out.storage_.assign(parent_sv);
    }
    return out;
  }

  [[nodiscard]] std::string_view filename() const noexcept { return as_path_view().file_name(); }
  [[nodiscard]] std::string_view stem() const noexcept { return as_path_view().file_stem(); }
  [[nodiscard]] std::string_view extension() const noexcept { return as_path_view().extension(); }

  [[nodiscard]] foundation::Expected<Path> normalize() const noexcept {
    if (empty()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    Path normalized{};
    const foundation::Status st =
        foundation::normalize_lexical_path(storage_.view(), normalized.storage_);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    const foundation::Status valid_st = validate_utf8_lexical(normalized.storage_.view());
    if (!valid_st.is_ok()) {
      return foundation::unexpected(valid_st);
    }
    return normalized;
  }

  // Lexically joins a relative UTF-8 sub-path onto this path and normalizes the combined result.
  // Rejects absolute `relative_subpath`, per-component overflow (`> 63`B), or `..` escapes above root.
  [[nodiscard]] foundation::Expected<Path> join(std::string_view relative_subpath) const noexcept {
    const foundation::Status valid_st = validate_utf8_lexical(relative_subpath);
    if (!valid_st.is_ok()) {
      return foundation::unexpected(valid_st);
    }
    const foundation::PathView sub_view{relative_subpath};
    if (sub_view.is_absolute()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    if (empty()) {
      return parse_normalized(relative_subpath);
    }

    foundation::StaticString<kMaxPathBytes> combined{};
    if (!combined.assign(storage_.view())) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::PathTooLong});
    }
    if (!combined.ends_with("/")) {
      if (!combined.append_char('/')) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::PathTooLong});
      }
    }
    if (!combined.append(relative_subpath) ||
        combined.size() < (storage_.size() + relative_subpath.size())) {
      if (storage_.ends_with("/") &&
          combined.size() == (storage_.size() + relative_subpath.size())) {
        // Exact fit when base already ended with '/'.
      } else if (!storage_.ends_with("/") &&
                 combined.size() == (storage_.size() + 1U + relative_subpath.size())) {
        // Exact fit with inserted '/'.
      } else {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::PathTooLong});
      }
    }

    Path out{};
    const foundation::Status norm_st =
        foundation::normalize_lexical_path(combined.view(), out.storage_);
    if (!norm_st.is_ok()) {
      return foundation::unexpected(norm_st);
    }
    const foundation::Status post_st = validate_utf8_lexical(out.storage_.view());
    if (!post_st.is_ok()) {
      return foundation::unexpected(post_st);
    }
    return out;
  }

  // Strictly appends a single filename component (`<= 63`B, forbidding `/`, `.`, and `..` traversal).
  [[nodiscard]] foundation::Expected<Path> join_single_component(
      std::string_view child_filename) const noexcept {
    if (child_filename.size() > kMaxComponentBytes) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::PathTooLong});
    }
    const foundation::Status valid_st = validate_utf8_lexical(child_filename);
    if (!valid_st.is_ok()) {
      return foundation::unexpected(valid_st);
    }
    Path out{};
    const foundation::Status st =
        foundation::join_single_path_component(storage_.view(), child_filename, out.storage_);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    const foundation::Status post_st = validate_utf8_lexical(out.storage_.view());
    if (!post_st.is_ok()) {
      return foundation::unexpected(post_st);
    }
    return out;
  }

  // Replaces or appends a file extension (e.g. `.md` or `tmp` -> `.tmp`).
  [[nodiscard]] foundation::Expected<Path> with_extension(
      std::string_view new_extension) const noexcept {
    if (!new_extension.empty()) {
      const foundation::Status valid_st = validate_utf8_lexical(new_extension);
      if (!valid_st.is_ok()) {
        return foundation::unexpected(valid_st);
      }
      if (new_extension.find('/') != std::string_view::npos) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
      }
    }
    const std::string_view current_fname = filename();
    if (current_fname.empty() || current_fname == "." || current_fname == "..") {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }

    const std::string_view current_stem = stem();
    foundation::StaticString<kMaxPathBytes> updated_name{};
    if (!updated_name.assign(current_stem)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::PathTooLong});
    }
    if (!new_extension.empty()) {
      if (new_extension.front() != '.') {
        if (!updated_name.append_char('.')) {
          return foundation::unexpected(foundation::Status{foundation::StatusCode::PathTooLong});
        }
      }
      if (!updated_name.append(new_extension)) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::PathTooLong});
      }
    }
    if (updated_name.size() > kMaxComponentBytes) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::PathTooLong});
    }

    const Path parent_dir = parent();
    if (parent_dir.empty()) {
      return parse_normalized(updated_name.view());
    }
    return parent_dir.join_single_component(updated_name.view());
  }

  // Segment-exact lexical prefix check (`/sd/notes` matches `/sd/notes/a.md`, NOT `/sd/notes2`).
  [[nodiscard]] bool has_prefix(std::string_view allowed_prefix) const noexcept {
    return as_path_view().is_within_lexical_prefix(foundation::PathView{allowed_prefix});
  }

  [[nodiscard]] bool has_prefix(const Path& allowed_prefix) const noexcept {
    return has_prefix(allowed_prefix.view());
  }

  [[nodiscard]] ComponentIterator begin() const noexcept { return as_path_view().begin(); }
  [[nodiscard]] ComponentIterator end() const noexcept { return as_path_view().end(); }

  [[nodiscard]] std::uint64_t hash64() const noexcept {
    return foundation::hash_fnv1a_64(storage_.view());
  }

  [[nodiscard]] bool operator==(const Path& other) const noexcept {
    return storage_.view() == other.storage_.view();
  }

  [[nodiscard]] bool operator==(std::string_view other) const noexcept {
    return storage_.view() == other;
  }

  [[nodiscard]] std::strong_ordering operator<=>(const Path& other) const noexcept {
    return storage_.view() <=> other.storage_.view();
  }

 private:
  foundation::StaticString<kMaxPathBytes> storage_{};
};

static_assert(Path::validate_utf8_lexical("/sd/notes/Заметки_Gearbox6.md").is_ok());
// 32 Cyrillic letters = 64 UTF-8 bytes > kMaxComponentBytes (63) -> must fail with PathTooLong!
static_assert(
    Path::validate_utf8_lexical("/sd/notes/АБВГДЕЖЗИЙКЛМНОПРСТУФХЦЧШЩЪЫЬЭЮЯ").code() ==
    foundation::StatusCode::PathTooLong);
static_assert(
    Path::validate_utf8_lexical("/sd/notes/АБВГДЕЖЗИЙКЛМНОПРСТУФХЦЧШЩЪЫЬЭЮ").is_ok());
static_assert(!Path::validate_utf8_lexical("/sd/notes\\bad.md").is_ok());
static_assert(!Path::validate_utf8_lexical("").is_ok());

}  // namespace gbx::api::storage
