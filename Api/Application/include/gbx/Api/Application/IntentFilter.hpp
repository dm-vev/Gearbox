/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiApplication
 * File:   IntentFilter.hpp
 *
 * Layer 2 application lifecycle, manifest, settings, and runtime API header for intent filter.
 * Primary types: IntentActionBit, IntentFilter, IntentFilterBuilder.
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
#include <span>
#include <string_view>

#include "gbx/Api/Application/Intent.hpp"
#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::application {

enum class IntentActionBit : std::uint32_t {
  None = 0U,
  OpenDocument = (1U << static_cast<std::uint8_t>(IntentAction::OpenDocument)),
  ViewCoordinate = (1U << static_cast<std::uint8_t>(IntentAction::ViewCoordinate)),
  ComposeMessage = (1U << static_cast<std::uint8_t>(IntentAction::ComposeMessage)),
  ComposeMail = (1U << static_cast<std::uint8_t>(IntentAction::ComposeMail)),
  OpenUrl = (1U << static_cast<std::uint8_t>(IntentAction::OpenUrl)),
  PickFile = (1U << static_cast<std::uint8_t>(IntentAction::PickFile)),
  ShareText = (1U << static_cast<std::uint8_t>(IntentAction::ShareText)),
  RunTerminalCommand = (1U << static_cast<std::uint8_t>(IntentAction::RunTerminalCommand)),
};

using IntentActionMask = foundation::Flags<IntentActionBit>;

[[nodiscard]] constexpr IntentActionMask operator|(IntentActionBit lhs,
                                                   IntentActionBit rhs) noexcept {
  return IntentActionMask{lhs} | IntentActionMask{rhs};
}

[[nodiscard]] constexpr IntentActionBit action_to_bit(IntentAction verb) noexcept {
  if (static_cast<std::uint8_t>(verb) >= kIntentActionCount) {
    return IntentActionBit::None;
  }
  return static_cast<IntentActionBit>(1U << static_cast<std::uint8_t>(verb));
}

namespace detail {

[[nodiscard]] constexpr char ascii_lower_char(char ch) noexcept {
  return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
}

[[nodiscard]] constexpr bool ascii_iequals(std::string_view lhs, std::string_view rhs) noexcept {
  if (lhs.size() != rhs.size()) {
    return false;
  }
  for (std::size_t idx = 0U; idx < lhs.size(); ++idx) {
    if (ascii_lower_char(lhs[idx]) != ascii_lower_char(rhs[idx])) {
      return false;
    }
  }
  return true;
}

// Matches exact MIME (`"text/markdown"`) or wildcard subtype (`"text/*"` or `"*/*"`).
[[nodiscard]] constexpr bool mime_pattern_matches(std::string_view pattern,
                                                  std::string_view candidate_mime) noexcept {
  if (pattern.empty() || candidate_mime.empty()) {
    return false;
  }
  if (pattern == "*/*") {
    return true;
  }
  if (pattern.ends_with("/*")) {
    const std::string_view major_prefix = pattern.substr(0U, pattern.size() - 1U);
    if (candidate_mime.size() < major_prefix.size()) {
      return false;
    }
    return ascii_iequals(candidate_mime.substr(0U, major_prefix.size()), major_prefix);
  }
  return ascii_iequals(pattern, candidate_mime);
}

}  // namespace detail

// Canonical Gearbox6 OS file-extension to MIME resolver covering documents, e-books, GNSS tracks,
// retro game ROMs, KeePass vaults, and offline audio media.
[[nodiscard]] constexpr std::string_view infer_mime_from_extension(
    std::string_view extension) noexcept {
  if (extension.empty()) {
    return {};
  }
  const std::string_view normalized =
      (extension.front() == '.') ? extension.substr(1U) : extension;
  if (detail::ascii_iequals(normalized, "md") || detail::ascii_iequals(normalized, "markdown")) {
    return "text/markdown";
  }
  if (detail::ascii_iequals(normalized, "txt")) {
    return "text/plain";
  }
  if (detail::ascii_iequals(normalized, "fb2")) {
    return "application/x-fictionbook+xml";
  }
  if (detail::ascii_iequals(normalized, "epub")) {
    return "application/epub+zip";
  }
  if (detail::ascii_iequals(normalized, "gpx")) {
    return "application/gpx+xml";
  }
  if (detail::ascii_iequals(normalized, "gb") || detail::ascii_iequals(normalized, "gbc")) {
    return "application/x-gameboy-rom";
  }
  if (detail::ascii_iequals(normalized, "nes")) {
    return "application/x-nes-rom";
  }
  if (detail::ascii_iequals(normalized, "ch8")) {
    return "application/x-chip8-rom";
  }
  if (detail::ascii_iequals(normalized, "kdbx")) {
    return "application/x-keepass";
  }
  if (detail::ascii_iequals(normalized, "mp3")) {
    return "audio/mpeg";
  }
  if (detail::ascii_iequals(normalized, "wav")) {
    return "audio/wav";
  }
  if (detail::ascii_iequals(normalized, "opus")) {
    return "audio/opus";
  }
  if (detail::ascii_iequals(normalized, "vcf")) {
    return "text/vcard";
  }
  if (detail::ascii_iequals(normalized, "ics")) {
    return "text/calendar";
  }
  if (detail::ascii_iequals(normalized, "opml")) {
    return "text/x-opml";
  }
  return "application/octet-stream";
}

// Declarative URI-scheme (`geo:`, `mailto:`, `mesh:`, `tg:`), file-extension (`.md`, `.fb2`,
// `.epub`, `.gpx`, `.gb`, `.nes`, `.kdbx`), and MIME matching rule declared in `PackageManifest`.
class IntentFilter {
 public:
  static constexpr std::size_t kMaxUriSchemes = 4U;
  static constexpr std::size_t kMaxSchemeBytes = 15U;
  static constexpr std::size_t kMaxFileExtensions = 8U;
  static constexpr std::size_t kMaxExtensionBytes = 15U;
  static constexpr std::size_t kMaxMimePatterns = 4U;
  static constexpr std::size_t kMaxMimeBytes = 63U;

  IntentFilter() noexcept = default;
  explicit constexpr IntentFilter(IntentActionMask supported_actions,
                                  std::uint8_t handler_priority = 50U) noexcept
      : actions_(supported_actions), priority_(handler_priority) {}

  void set_actions(IntentActionMask supported_actions) noexcept { actions_ = supported_actions; }
  void add_action(IntentAction verb) noexcept { actions_.set(action_to_bit(verb)); }
  [[nodiscard]] constexpr IntentActionMask actions() const noexcept { return actions_; }

  void set_priority(std::uint8_t handler_priority) noexcept { priority_ = handler_priority; }
  [[nodiscard]] constexpr std::uint8_t priority() const noexcept { return priority_; }

  // Registers a URI scheme (`"geo"` or `"geo:"` -> stored normalized lowercase without `':'`).
  [[nodiscard]] foundation::Status add_uri_scheme(std::string_view raw_scheme) noexcept {
    std::string_view trimmed = raw_scheme;
    if (trimmed.ends_with(":")) {
      trimmed = trimmed.substr(0U, trimmed.size() - 1U);
    }
    if (trimmed.empty() || trimmed.size() > kMaxSchemeBytes) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (scheme_count_ >= kMaxUriSchemes) {
      return foundation::StatusCode::OutOfRange;
    }
    foundation::StaticString<kMaxSchemeBytes> lowered{};
    for (char ch : trimmed) {
      const char lc = detail::ascii_lower_char(ch);
      const bool valid =
          (lc >= 'a' && lc <= 'z') || (lc >= '0' && lc <= '9') || lc == '+' || lc == '-';
      if (!valid || !lowered.append_char(lc)) {
        return foundation::StatusCode::InvalidArgument;
      }
    }
    schemes_[scheme_count_++] = lowered;
    return foundation::Status::ok();
  }

  // Registers a file extension (`".md"` or `"md"` -> stored normalized lowercase with leading `.`).
  [[nodiscard]] foundation::Status add_file_extension(std::string_view raw_ext) noexcept {
    std::string_view trimmed = raw_ext;
    if (!trimmed.empty() && trimmed.front() == '.') {
      trimmed = trimmed.substr(1U);
    }
    if (trimmed.empty() || (trimmed.size() + 1U) > kMaxExtensionBytes) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (extension_count_ >= kMaxFileExtensions) {
      return foundation::StatusCode::OutOfRange;
    }
    foundation::StaticString<kMaxExtensionBytes> formatted{};
    (void)formatted.append_char('.');
    for (char ch : trimmed) {
      const char lc = detail::ascii_lower_char(ch);
      const bool valid = (lc >= 'a' && lc <= 'z') || (lc >= '0' && lc <= '9') || lc == '_';
      if (!valid || !formatted.append_char(lc)) {
        return foundation::StatusCode::InvalidArgument;
      }
    }
    extensions_[extension_count_++] = formatted;
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status add_mime_pattern(std::string_view mime_pattern) noexcept {
    if (mime_pattern.empty() || mime_pattern.size() > kMaxMimeBytes ||
        mime_pattern.find('/') == std::string_view::npos) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (mime_count_ >= kMaxMimePatterns) {
      return foundation::StatusCode::OutOfRange;
    }
    if (!mime_patterns_[mime_count_].assign(mime_pattern)) {
      return foundation::StatusCode::BufferTooSmall;
    }
    ++mime_count_;
    return foundation::Status::ok();
  }

  [[nodiscard]] std::span<const foundation::StaticString<kMaxSchemeBytes>> uri_schemes()
      const noexcept {
    return std::span<const foundation::StaticString<kMaxSchemeBytes>>{schemes_.data(),
                                                                      scheme_count_};
  }

  [[nodiscard]] std::span<const foundation::StaticString<kMaxExtensionBytes>> file_extensions()
      const noexcept {
    return std::span<const foundation::StaticString<kMaxExtensionBytes>>{extensions_.data(),
                                                                         extension_count_};
  }

  [[nodiscard]] std::span<const foundation::StaticString<kMaxMimeBytes>> mime_patterns()
      const noexcept {
    return std::span<const foundation::StaticString<kMaxMimeBytes>>{mime_patterns_.data(),
                                                                    mime_count_};
  }

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (actions_.empty()) {
      return foundation::StatusCode::InvalidArgument;
    }
    return foundation::Status::ok();
  }

  // Computes match specificity (`0` = no match; higher = more exact URI/extension/MIME match).
  [[nodiscard]] std::uint16_t match_specificity_score(const Intent& candidate) const noexcept {
    if (!actions_.has(action_to_bit(candidate.action()))) {
      return 0U;
    }
    std::uint16_t score = static_cast<std::uint16_t>(100U + priority_);

    if (scheme_count_ > 0U) {
      const std::string_view cand_scheme = candidate.uri_scheme();
      bool matched_scheme = false;
      for (std::size_t idx = 0U; idx < scheme_count_; ++idx) {
        if (detail::ascii_iequals(schemes_[idx].view(), cand_scheme)) {
          matched_scheme = true;
          score = static_cast<std::uint16_t>(score + 400U);
          break;
        }
      }
      if (!matched_scheme) {
        return 0U;
      }
    }

    const bool constrains_type = (extension_count_ > 0U) || (mime_count_ > 0U);
    if (constrains_type) {
      bool matched_ext = false;
      std::string_view cand_ext{};
      if (candidate.file_path().has_value()) {
        cand_ext = candidate.file_path().value().extension();
      }
      if (extension_count_ > 0U && !cand_ext.empty()) {
        for (std::size_t idx = 0U; idx < extension_count_; ++idx) {
          if (detail::ascii_iequals(extensions_[idx].view(), cand_ext)) {
            matched_ext = true;
            score = static_cast<std::uint16_t>(score + 350U);
            break;
          }
        }
      }

      bool matched_mime = false;
      std::string_view effective_mime = candidate.mime_type();
      if (effective_mime.empty() && !cand_ext.empty()) {
        effective_mime = infer_mime_from_extension(cand_ext);
      }
      if (mime_count_ > 0U && !effective_mime.empty()) {
        for (std::size_t idx = 0U; idx < mime_count_; ++idx) {
          const std::string_view pat = mime_patterns_[idx].view();
          if (detail::mime_pattern_matches(pat, effective_mime)) {
            matched_mime = true;
            const std::uint16_t bonus =
                (pat == "*/*") ? 50U : (pat.ends_with("/*") ? 150U : 300U);
            score = static_cast<std::uint16_t>(score + bonus);
            break;
          }
        }
      }

      if (!matched_ext && !matched_mime) {
        return 0U;
      }
    }

    return score;
  }

  [[nodiscard]] bool matches(const Intent& candidate) const noexcept {
    return match_specificity_score(candidate) > 0U;
  }

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    (void)writer.write_u16(actions_.bits());
    (void)writer.write_u8(priority_);
    (void)writer.write_u8(scheme_count_);
    for (std::size_t idx = 0U; idx < scheme_count_; ++idx) {
      (void)writer.write_string(schemes_[idx].view());
    }
    (void)writer.write_u8(extension_count_);
    for (std::size_t idx = 0U; idx < extension_count_; ++idx) {
      (void)writer.write_string(extensions_[idx].view());
    }
    (void)writer.write_u8(mime_count_);
    for (std::size_t idx = 0U; idx < mime_count_; ++idx) {
      (void)writer.write_string(mime_patterns_[idx].view());
    }
    return writer.status();
  }

  [[nodiscard]] static foundation::Expected<IntentFilter> decode(
      ipc::MessageReader& reader) noexcept {
    const auto raw_actions = reader.read_u16();
    const auto prio = reader.read_u8();
    const auto sc_count = reader.read_u8();
    if (!raw_actions.has_value() || !prio.has_value() || !sc_count.has_value() ||
        sc_count.value() > kMaxUriSchemes) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }

    IntentFilter out{IntentActionMask{raw_actions.value()}, prio.value()};
    for (std::uint8_t idx = 0U; idx < sc_count.value(); ++idx) {
      const auto s = reader.read_string(kMaxSchemeBytes);
      if (!s.has_value()) {
        return foundation::unexpected(s.error());
      }
      const foundation::Status st = out.add_uri_scheme(s.value());
      if (!st.is_ok()) {
        return foundation::unexpected(st);
      }
    }

    const auto ext_count = reader.read_u8();
    if (!ext_count.has_value() || ext_count.value() > kMaxFileExtensions) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    for (std::uint8_t idx = 0U; idx < ext_count.value(); ++idx) {
      const auto e = reader.read_string(kMaxExtensionBytes);
      if (!e.has_value()) {
        return foundation::unexpected(e.error());
      }
      const foundation::Status st = out.add_file_extension(e.value());
      if (!st.is_ok()) {
        return foundation::unexpected(st);
      }
    }

    const auto m_count = reader.read_u8();
    if (!m_count.has_value() || m_count.value() > kMaxMimePatterns) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    for (std::uint8_t idx = 0U; idx < m_count.value(); ++idx) {
      const auto m = reader.read_string(kMaxMimeBytes);
      if (!m.has_value()) {
        return foundation::unexpected(m.error());
      }
      const foundation::Status st = out.add_mime_pattern(m.value());
      if (!st.is_ok()) {
        return foundation::unexpected(st);
      }
    }

    const foundation::Status valid_st = out.validate();
    if (!valid_st.is_ok()) {
      return foundation::unexpected(valid_st);
    }
    return out;
  }

 private:
  IntentActionMask actions_{};
  std::uint8_t priority_{50U};
  std::uint8_t scheme_count_{0U};
  std::array<foundation::StaticString<kMaxSchemeBytes>, kMaxUriSchemes> schemes_{};
  std::uint8_t extension_count_{0U};
  std::array<foundation::StaticString<kMaxExtensionBytes>, kMaxFileExtensions> extensions_{};
  std::uint8_t mime_count_{0U};
  std::array<foundation::StaticString<kMaxMimeBytes>, kMaxMimePatterns> mime_patterns_{};
};

// Fluent builder for declarative `IntentFilter` registration in `PackageManifest`.
class IntentFilterBuilder {
 public:
  IntentFilterBuilder() noexcept = default;

  IntentFilterBuilder& for_action(IntentAction verb) noexcept {
    filter_.add_action(verb);
    return *this;
  }

  IntentFilterBuilder& with_priority(std::uint8_t handler_priority) noexcept {
    filter_.set_priority(handler_priority);
    return *this;
  }

  IntentFilterBuilder& with_uri_scheme(std::string_view scheme_token) noexcept {
    record_status(filter_.add_uri_scheme(scheme_token));
    return *this;
  }

  IntentFilterBuilder& with_file_extension(std::string_view extension_token) noexcept {
    record_status(filter_.add_file_extension(extension_token));
    return *this;
  }

  IntentFilterBuilder& with_mime_pattern(std::string_view pattern_token) noexcept {
    record_status(filter_.add_mime_pattern(pattern_token));
    return *this;
  }

  [[nodiscard]] foundation::Expected<IntentFilter> build() const noexcept {
    if (!sticky_error_.is_ok()) {
      return foundation::unexpected(sticky_error_);
    }
    const foundation::Status valid_st = filter_.validate();
    if (!valid_st.is_ok()) {
      return foundation::unexpected(valid_st);
    }
    return filter_;
  }

 private:
  void record_status(foundation::Status st) noexcept {
    if (sticky_error_.is_ok() && !st.is_ok()) {
      sticky_error_ = st;
    }
  }

  IntentFilter filter_{};
  foundation::Status sticky_error_{foundation::Status::ok()};
};

static_assert(infer_mime_from_extension(".fb2") == "application/x-fictionbook+xml");
static_assert(infer_mime_from_extension(".epub") == "application/epub+zip");
static_assert(infer_mime_from_extension(".gpx") == "application/gpx+xml");
static_assert(infer_mime_from_extension(".kdbx") == "application/x-keepass");
static_assert(infer_mime_from_extension(".nes") == "application/x-nes-rom");

}  // namespace gbx::api::application
