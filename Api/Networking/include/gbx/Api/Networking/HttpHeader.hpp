/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   HttpHeader.hpp
 *
 * Layer 2 IP, DNS, HTTP, TLS, SSH, WebSocket, and Wi-Fi burst API header for http header.
 * Primary types: HttpHeaderField, HttpHeaderCollection.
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

#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::networking {

// Zero-heap single HTTP header field (`name: value`) guarded against RFC 9110 CRLF injection.
// Sized (`kMaxValueBytes == 1023`) to hold long OpenAI `sk-proj-...` / OAuth2 JWT Bearer headers,
// signed CDN `Location` redirect URLs, and percent-encoded Cyrillic WebDAV `Destination` headers.
struct HttpHeaderField {
  static constexpr std::size_t kMaxNameBytes = 63U;
  static constexpr std::size_t kMaxValueBytes = 1'023U;

  foundation::StaticString<kMaxNameBytes> name{};
  foundation::StaticString<kMaxValueBytes> value{};

  [[nodiscard]] std::string_view name_view() const noexcept { return name.view(); }
  [[nodiscard]] std::string_view value_view() const noexcept { return value.view(); }
};

// Deterministic zero-heap HTTP/1.1 header collection (`StaticString` key/value storage, RFC 9110
// token & field-value validation, and case-insensitive ASCII header lookup).
class HttpHeaderCollection {
 public:
  static constexpr std::size_t kMaxHeaders = 16U;

  constexpr HttpHeaderCollection() noexcept = default;

  // Validates RFC 9110 §5.1 `tchar` header field-name syntax (`!#$%&'*+-.^_`|~` + ALPHA + DIGIT).
  [[nodiscard]] static constexpr bool is_valid_header_name(std::string_view header_name) noexcept {
    if (header_name.empty() || header_name.size() > HttpHeaderField::kMaxNameBytes) {
      return false;
    }
    for (const char ch : header_name) {
      const bool alpha_num = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                             (ch >= '0' && ch <= '9');
      if (alpha_num) {
        continue;
      }
      switch (ch) {
        case '!':
        case '#':
        case '$':
        case '%':
        case '&':
        case '\'':
        case '*':
        case '+':
        case '-':
        case '.':
        case '^':
        case '_':
        case '`':
        case '|':
        case '~':
          break;
        default:
          return false;
      }
    }
    return true;
  }

  // Validates RFC 9110 §5.5 header field-value bytes, strictly rejecting CR (`\r`), LF (`\n`),
  // NUL (`\0`), and non-HTAB control bytes to prevent HTTP request/response splitting.
  [[nodiscard]] static constexpr bool is_valid_header_value(
      std::string_view header_value) noexcept {
    if (header_value.size() > HttpHeaderField::kMaxValueBytes) {
      return false;
    }
    for (const char ch : header_value) {
      const auto byte_val = static_cast<std::uint8_t>(ch);
      if ((byte_val < 0x20U && ch != '\t') || byte_val == 0x7FU) {
        return false;
      }
    }
    return true;
  }

  [[nodiscard]] static constexpr bool equals_case_insensitive(std::string_view lhs,
                                                              std::string_view rhs) noexcept {
    if (lhs.size() != rhs.size()) {
      return false;
    }
    for (std::size_t idx = 0U; idx < lhs.size(); ++idx) {
      if (ascii_lower(lhs[idx]) != ascii_lower(rhs[idx])) {
        return false;
      }
    }
    return true;
  }

  // Replaces the first matching header (case-insensitively) or appends a new slot.
  [[nodiscard]] foundation::Status set(std::string_view header_name,
                                       std::string_view header_value) noexcept {
    if (!is_valid_header_name(header_name) || !is_valid_header_value(header_value)) {
      return foundation::StatusCode::InvalidArgument;
    }
    for (std::size_t idx = 0U; idx < count_; ++idx) {
      if (equals_case_insensitive(fields_[idx].name_view(), header_name)) {
        if (!fields_[idx].value.assign(header_value) ||
            fields_[idx].value.size() != header_value.size()) {
          return foundation::StatusCode::BufferTooSmall;
        }
        return foundation::Status::ok();
      }
    }
    return append(header_name, header_value);
  }

  // Appends an additional header line (supporting multi-valued fields such as `Set-Cookie`).
  [[nodiscard]] foundation::Status append(std::string_view header_name,
                                          std::string_view header_value) noexcept {
    if (!is_valid_header_name(header_name) || !is_valid_header_value(header_value)) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (count_ >= kMaxHeaders) {
      return foundation::StatusCode::OutOfRange;
    }
    auto& slot = fields_[count_];
    if (!slot.name.assign(header_name) || !slot.value.assign(header_value) ||
        slot.value.size() != header_value.size()) {
      slot.name.clear();
      slot.value.clear();
      return foundation::StatusCode::BufferTooSmall;
    }
    ++count_;
    return foundation::Status::ok();
  }

  bool remove(std::string_view header_name) noexcept {
    bool removed_any = false;
    std::size_t write_idx = 0U;
    for (std::size_t read_idx = 0U; read_idx < count_; ++read_idx) {
      if (equals_case_insensitive(fields_[read_idx].name_view(), header_name)) {
        removed_any = true;
        continue;
      }
      if (write_idx != read_idx) {
        fields_[write_idx] = fields_[read_idx];
      }
      ++write_idx;
    }
    for (std::size_t idx = write_idx; idx < count_; ++idx) {
      fields_[idx].name.clear();
      fields_[idx].value.clear();
    }
    count_ = write_idx;
    return removed_any;
  }

  void clear() noexcept {
    for (std::size_t idx = 0U; idx < count_; ++idx) {
      fields_[idx].name.clear();
      fields_[idx].value.clear();
    }
    count_ = 0U;
  }

  [[nodiscard]] foundation::Optional<std::string_view> find(
      std::string_view header_name) const noexcept {
    for (std::size_t idx = 0U; idx < count_; ++idx) {
      if (equals_case_insensitive(fields_[idx].name_view(), header_name)) {
        return fields_[idx].value_view();
      }
    }
    return foundation::kNullOpt;
  }

  [[nodiscard]] bool contains(std::string_view header_name) const noexcept {
    return find(header_name).has_value();
  }

  [[nodiscard]] foundation::Optional<std::uint64_t> content_length() const noexcept {
    const auto raw_val = find("Content-Length");
    if (!raw_val.has_value() || raw_val.value().empty()) {
      return foundation::kNullOpt;
    }
    std::uint64_t acc = 0ULL;
    for (const char ch : raw_val.value()) {
      if (ch < '0' || ch > '9') {
        return foundation::kNullOpt;
      }
      const auto digit = static_cast<std::uint64_t>(ch - '0');
      if (acc > (0xFFFF'FFFF'FFFF'FFFFULL - digit) / 10ULL) {
        return foundation::kNullOpt;
      }
      acc = (acc * 10ULL) + digit;
    }
    return acc;
  }

  [[nodiscard]] bool has_chunked_transfer_encoding() const noexcept {
    const auto raw_te = find("Transfer-Encoding");
    if (!raw_te.has_value()) {
      return false;
    }
    const std::string_view val = raw_te.value();
    static constexpr std::string_view kChunked = "chunked";
    if (val.size() < kChunked.size()) {
      return false;
    }
    for (std::size_t offset = 0U; (offset + kChunked.size()) <= val.size(); ++offset) {
      if (equals_case_insensitive(val.substr(offset, kChunked.size()), kChunked)) {
        return true;
      }
    }
    return false;
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] static constexpr std::size_t capacity() noexcept { return kMaxHeaders; }
  [[nodiscard]] bool empty() const noexcept { return count_ == 0U; }

  [[nodiscard]] std::span<const HttpHeaderField> fields() const noexcept {
    return std::span<const HttpHeaderField>{fields_.data(), count_};
  }

  [[nodiscard]] const HttpHeaderField* begin() const noexcept { return fields_.data(); }
  [[nodiscard]] const HttpHeaderField* end() const noexcept { return fields_.data() + count_; }

 private:
  [[nodiscard]] static constexpr char ascii_lower(char ch) noexcept {
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch + ('a' - 'A')) : ch;
  }

  std::array<HttpHeaderField, kMaxHeaders> fields_{};
  std::size_t count_{0U};
};

static_assert(HttpHeaderField::kMaxValueBytes >= 1'023U);
static_assert(HttpHeaderCollection::is_valid_header_name("X-Gearbox-Bridge-Token"));
static_assert(!HttpHeaderCollection::is_valid_header_name("Bad Header"));
static_assert(!HttpHeaderCollection::is_valid_header_value("evil\r\nInjected: 1"));

}  // namespace gbx::api::networking
