/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   PathView.hpp
 *
 * Pure lexical UTF-8 path inspector, normalizer, and component splitter with
 * forward-slash (`/`) semantics. Zero heap allocation, zero filesystem I/O.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::foundation {

// Pure lexical UTF-8 path inspector and component splitter (zero heap, zero filesystem dependency).
// Enforces forward-slash ('/') Gearbox6 path semantics for capability scope rules,CheckpointManager
// state file paths, and VirtualFileSystem mount routing.
class PathView {
 public:
  class ComponentIterator {
   public:
    constexpr ComponentIterator() noexcept = default;
    constexpr ComponentIterator(std::string_view full_path, std::size_t start_offset) noexcept
        : path_(full_path), offset_(start_offset) {
      advance_to_segment();
    }

    [[nodiscard]] constexpr std::string_view operator*() const noexcept {
      return path_.substr(offset_, segment_len_);
    }

    constexpr ComponentIterator& operator++() noexcept {
      offset_ += segment_len_;
      advance_to_segment();
      return *this;
    }

    [[nodiscard]] constexpr bool operator==(const ComponentIterator& other) const noexcept {
      return offset_ == other.offset_ && path_.data() == other.path_.data();
    }

    [[nodiscard]] constexpr bool operator!=(const ComponentIterator& other) const noexcept {
      return !(*this == other);
    }

   private:
    constexpr void advance_to_segment() noexcept {
      while (offset_ < path_.size() && path_[offset_] == '/') {
        ++offset_;
      }
      if (offset_ >= path_.size()) {
        offset_ = path_.size();
        segment_len_ = 0;
        return;
      }
      std::size_t end_pos = offset_;
      while (end_pos < path_.size() && path_[end_pos] != '/') {
        ++end_pos;
      }
      segment_len_ = end_pos - offset_;
    }

    std::string_view path_{};
    std::size_t offset_{0};
    std::size_t segment_len_{0};
  };

  constexpr PathView() noexcept = default;
  constexpr explicit PathView(std::string_view raw_path) noexcept : raw_(raw_path) {}

  [[nodiscard]] constexpr std::string_view view() const noexcept { return raw_; }
  [[nodiscard]] constexpr bool empty() const noexcept { return raw_.empty(); }
  [[nodiscard]] constexpr std::size_t byte_length() const noexcept { return raw_.size(); }

  [[nodiscard]] constexpr bool is_absolute() const noexcept {
    return !raw_.empty() && raw_.front() == '/';
  }

  [[nodiscard]] constexpr bool is_relative() const noexcept {
    return !raw_.empty() && raw_.front() != '/';
  }

  [[nodiscard]] constexpr bool is_root() const noexcept {
    if (!is_absolute()) {
      return false;
    }
    for (char ch : raw_) {
      if (ch != '/') {
        return false;
      }
    }
    return true;
  }

  [[nodiscard]] constexpr bool has_invalid_characters() const noexcept {
    for (char ch : raw_) {
      const auto byte_val = static_cast<std::uint8_t>(ch);
      if (byte_val < 0x20U || ch == '\\') {
        return true;
      }
    }
    return false;
  }

  // Returns true if any segment is "." or "..", allowing fast traversal rejection in security gates.
  [[nodiscard]] constexpr bool has_dot_segments() const noexcept {
    for (ComponentIterator it = begin(); it != end(); ++it) {
      const std::string_view seg = *it;
      if (seg == "." || seg == "..") {
        return true;
      }
    }
    return false;
  }

  [[nodiscard]] constexpr bool has_parent_traversal() const noexcept {
    for (ComponentIterator it = begin(); it != end(); ++it) {
      if (*it == "..") {
        return true;
      }
    }
    return false;
  }

  [[nodiscard]] constexpr PathView parent_path() const noexcept {
    std::string_view trimmed = trim_trailing_slashes(raw_);
    if (trimmed.empty() || trimmed == "/") {
      return PathView{trimmed};
    }
    const std::size_t last_slash = trimmed.rfind('/');
    if (last_slash == std::string_view::npos) {
      return PathView{};
    }
    if (last_slash == 0) {
      return PathView{"/"};
    }
    return PathView{trim_trailing_slashes(trimmed.substr(0, last_slash))};
  }

  [[nodiscard]] constexpr std::string_view file_name() const noexcept {
    std::string_view trimmed = trim_trailing_slashes(raw_);
    if (trimmed.empty() || trimmed == "/") {
      return {};
    }
    const std::size_t last_slash = trimmed.rfind('/');
    if (last_slash == std::string_view::npos) {
      return trimmed;
    }
    return trimmed.substr(last_slash + 1);
  }

  [[nodiscard]] constexpr std::string_view file_stem() const noexcept {
    const std::string_view fname = file_name();
    if (fname.empty() || fname == "." || fname == "..") {
      return fname;
    }
    const std::size_t dot = fname.rfind('.');
    if (dot == std::string_view::npos || dot == 0) {
      return fname;
    }
    return fname.substr(0, dot);
  }

  [[nodiscard]] constexpr std::string_view extension() const noexcept {
    const std::string_view fname = file_name();
    if (fname.empty() || fname == "." || fname == "..") {
      return {};
    }
    const std::size_t dot = fname.rfind('.');
    if (dot == std::string_view::npos || dot == 0) {
      return {};
    }
    return fname.substr(dot);
  }

  // Segment-exact lexical prefix match (rejects dot-segments and partial directory name prefixes:
  // "/sd/notes" matches "/sd/notes" and "/sd/notes/daily.md", never "/sd/notes_private").
  [[nodiscard]] constexpr bool is_within_lexical_prefix(PathView allowed_prefix) const noexcept {
    if (has_invalid_characters() || has_dot_segments() ||
        allowed_prefix.has_invalid_characters() || allowed_prefix.has_dot_segments()) {
      return false;
    }
    if (is_absolute() != allowed_prefix.is_absolute()) {
      return false;
    }
    if (allowed_prefix.is_root()) {
      return is_absolute();
    }

    ComponentIterator target_it = begin();
    ComponentIterator prefix_it = allowed_prefix.begin();
    for (; prefix_it != allowed_prefix.end(); ++prefix_it, ++target_it) {
      if (target_it == end() || (*target_it != *prefix_it)) {
        return false;
      }
    }
    return true;
  }

  [[nodiscard]] constexpr ComponentIterator begin() const noexcept {
    return ComponentIterator{raw_, 0};
  }

  [[nodiscard]] constexpr ComponentIterator end() const noexcept {
    return ComponentIterator{raw_, raw_.size()};
  }

 private:
  [[nodiscard]] static constexpr std::string_view trim_trailing_slashes(
      std::string_view input) noexcept {
    std::size_t len = input.size();
    while (len > 1 && input[len - 1] == '/') {
      --len;
    }
    return input.substr(0, len);
  }

  std::string_view raw_{};
};

// Normalizes a lexical path into `out_normalized` without VFS queries or dynamic allocation:
// collapses repeated '/', eliminates '.', resolves '..' on a bounded 32-depth segment stack,
// and fails with OutOfRange if '..' attempts to escape above the root.
template <std::size_t OutputCapacity>
[[nodiscard]] inline Status normalize_lexical_path(
    std::string_view input_path, StaticString<OutputCapacity>& out_normalized) noexcept {
  out_normalized.clear();
  const PathView inspected{input_path};
  if (inspected.empty() || inspected.has_invalid_characters()) {
    return StatusCode::InvalidArgument;
  }

  static constexpr std::size_t kMaxDepth = 32;
  std::array<std::string_view, kMaxDepth> segments{};
  std::size_t depth = 0;
  const bool absolute = inspected.is_absolute();

  for (PathView::ComponentIterator it = inspected.begin(); it != inspected.end(); ++it) {
    const std::string_view seg = *it;
    if (seg.empty() || seg == ".") {
      continue;
    }
    if (seg == "..") {
      if (depth == 0) {
        return StatusCode::OutOfRange;
      }
      --depth;
      continue;
    }
    if (depth >= kMaxDepth) {
      return StatusCode::PathTooLong;
    }
    segments[depth++] = seg;
  }

  if (depth == 0) {
    const std::string_view fallback = absolute ? "/" : ".";
    return out_normalized.assign(fallback) ? Status::ok() : StatusCode::PathTooLong;
  }

  for (std::size_t idx = 0; idx < depth; ++idx) {
    if (absolute || idx > 0) {
      if (!out_normalized.append_char('/')) {
        out_normalized.clear();
        return StatusCode::PathTooLong;
      }
    }
    if (!out_normalized.append(segments[idx])) {
      out_normalized.clear();
      return StatusCode::PathTooLong;
    }
  }
  return Status::ok();
}

// Safely joins a base directory and a single lexical child name (forbidding '/' or '..' in child).
template <std::size_t OutputCapacity>
[[nodiscard]] inline Status join_single_path_component(
    std::string_view directory_path, std::string_view single_component,
    StaticString<OutputCapacity>& out_joined) noexcept {
  const PathView child_view{single_component};
  if (single_component.empty() || single_component == "." || single_component == ".." ||
      single_component.find('/') != std::string_view::npos ||
      child_view.has_invalid_characters()) {
    return StatusCode::InvalidArgument;
  }

  StaticString<OutputCapacity> combined{};
  if (!combined.assign(directory_path)) {
    return StatusCode::PathTooLong;
  }
  if (!combined.empty() && !combined.ends_with("/")) {
    if (!combined.append_char('/')) {
      return StatusCode::PathTooLong;
    }
  }
  if (!combined.append(single_component)) {
    return StatusCode::PathTooLong;
  }
  return normalize_lexical_path(combined.view(), out_joined);
}

}  // namespace gbx::foundation
