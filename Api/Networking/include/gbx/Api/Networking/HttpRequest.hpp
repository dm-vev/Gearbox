/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   HttpRequest.hpp
 *
 * Layer 2 IP, DNS, HTTP, TLS, SSH, WebSocket, and Wi-Fi burst API header for http request.
 * Primary types: HttpMethod, UrlScheme, ParsedUrl, HttpRequest.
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

#include "gbx/Api/Networking/HttpHeader.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Function.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::networking {

// HTTP/1.1 & WebDAV request methods supported by Gearbox6 (including `Propfind`, `Mkcol`, `Move`,
// and `Copy` for wireless microSD / Nextcloud / `gearbox-bridge` WebDAV sync).
enum class HttpMethod : std::uint8_t {
  Get = 0,
  Head = 1,
  Post = 2,
  Put = 3,
  Delete = 4,
  Patch = 5,
  Options = 6,
  Propfind = 7,
  Mkcol = 8,
  Move = 9,
  Copy = 10,
};

[[nodiscard]] constexpr std::string_view http_method_token(HttpMethod method) noexcept {
  switch (method) {
    case HttpMethod::Get: return "GET";
    case HttpMethod::Head: return "HEAD";
    case HttpMethod::Post: return "POST";
    case HttpMethod::Put: return "PUT";
    case HttpMethod::Delete: return "DELETE";
    case HttpMethod::Patch: return "PATCH";
    case HttpMethod::Options: return "OPTIONS";
    case HttpMethod::Propfind: return "PROPFIND";
    case HttpMethod::Mkcol: return "MKCOL";
    case HttpMethod::Move: return "MOVE";
    case HttpMethod::Copy: return "COPY";
  }
  return "GET";
}

enum class UrlScheme : std::uint8_t {
  Http = 0,
  Https = 1,
  Ws = 2,
  Wss = 3,
};

// Zero-heap RFC 3986 HTTP/HTTPS/WS/WSS URL decomposition (`scheme://host[:port][/path][?query]`).
// `kMaxTargetBytes` (`1023`) accommodates signed S3/CDN redirect query strings and deep Russian
// Cyrillic WebDAV paths (`6` percent-encoded ASCII bytes `%D0%XX` per Cyrillic codepoint).
struct ParsedUrl {
  static constexpr std::size_t kMaxHostBytes = 127U;
  static constexpr std::size_t kMaxTargetBytes = 1'023U;

  UrlScheme scheme{UrlScheme::Https};
  std::uint16_t port{443U};
  bool explicit_port{false};
  foundation::StaticString<kMaxHostBytes> host{};
  foundation::StaticString<kMaxTargetBytes> request_target{};  // Always starts with '/'

  [[nodiscard]] constexpr bool uses_tls() const noexcept {
    return scheme == UrlScheme::Https || scheme == UrlScheme::Wss;
  }

  [[nodiscard]] static constexpr std::uint16_t default_port_for(UrlScheme url_scheme) noexcept {
    return (url_scheme == UrlScheme::Https || url_scheme == UrlScheme::Wss) ? 443U : 80U;
  }

  [[nodiscard]] static foundation::Expected<ParsedUrl> parse(std::string_view raw_url) noexcept {
    if (raw_url.empty()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    for (const char ch : raw_url) {
      const auto b = static_cast<std::uint8_t>(ch);
      if (b <= 0x20U || b == 0x7FU) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
      }
    }

    const std::size_t scheme_sep = raw_url.find("://");
    if (scheme_sep == std::string_view::npos || scheme_sep == 0U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const std::string_view scheme_str = raw_url.substr(0U, scheme_sep);
    ParsedUrl out{};
    if (HttpHeaderCollection::equals_case_insensitive(scheme_str, "https")) {
      out.scheme = UrlScheme::Https;
    } else if (HttpHeaderCollection::equals_case_insensitive(scheme_str, "http")) {
      out.scheme = UrlScheme::Http;
    } else if (HttpHeaderCollection::equals_case_insensitive(scheme_str, "wss")) {
      out.scheme = UrlScheme::Wss;
    } else if (HttpHeaderCollection::equals_case_insensitive(scheme_str, "ws")) {
      out.scheme = UrlScheme::Ws;
    } else {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::NotSupported});
    }
    out.port = default_port_for(out.scheme);

    const std::string_view after_scheme = raw_url.substr(scheme_sep + 3U);
    if (after_scheme.empty()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }

    // Strip any fragment `#...` before building the wire request-target.
    const std::size_t hash_pos = after_scheme.find('#');
    const std::string_view without_fragment =
        (hash_pos == std::string_view::npos) ? after_scheme : after_scheme.substr(0U, hash_pos);

    std::size_t authority_end = without_fragment.find('/');
    const std::size_t query_pos = without_fragment.find('?');
    if (query_pos != std::string_view::npos &&
        (authority_end == std::string_view::npos || query_pos < authority_end)) {
      authority_end = query_pos;
    }

    const std::string_view authority = (authority_end == std::string_view::npos)
                                           ? without_fragment
                                           : without_fragment.substr(0U, authority_end);
    // Reject embedded `user:pass@host` credentials inside URLs to prevent credential leakage in logs.
    if (authority.empty() || authority.find('@') != std::string_view::npos) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }

    std::string_view host_slice{};
    std::string_view port_slice{};
    if (authority.front() == '[') {
      const std::size_t close_br = authority.find(']');
      if (close_br == std::string_view::npos || close_br <= 1U) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
      }
      host_slice = authority.substr(1U, close_br - 1U);
      if ((close_br + 1U) < authority.size()) {
        if (authority[close_br + 1U] != ':') {
          return foundation::unexpected(
              foundation::Status{foundation::StatusCode::InvalidArgument});
        }
        port_slice = authority.substr(close_br + 2U);
      }
    } else {
      const std::size_t colon = authority.find(':');
      if (colon == std::string_view::npos) {
        host_slice = authority;
      } else {
        host_slice = authority.substr(0U, colon);
        port_slice = authority.substr(colon + 1U);
      }
    }

    if (host_slice.empty() || !out.host.assign(host_slice) ||
        out.host.size() != host_slice.size()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }

    if (!port_slice.empty()) {
      std::uint32_t port_acc = 0U;
      for (const char ch : port_slice) {
        if (ch < '0' || ch > '9') {
          return foundation::unexpected(
              foundation::Status{foundation::StatusCode::InvalidArgument});
        }
        port_acc = (port_acc * 10U) + static_cast<std::uint32_t>(ch - '0');
        if (port_acc > 65'535U) {
          return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
        }
      }
      if (port_acc == 0U) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
      }
      out.port = static_cast<std::uint16_t>(port_acc);
      out.explicit_port = true;
    }

    if (authority_end == std::string_view::npos) {
      (void)out.request_target.assign("/");
    } else {
      const std::string_view tail = without_fragment.substr(authority_end);
      if (tail.front() == '?') {
        (void)out.request_target.assign("/");
        if (!out.request_target.append(tail) ||
            out.request_target.size() != (1U + tail.size())) {
          return foundation::unexpected(foundation::Status{foundation::StatusCode::PathTooLong});
        }
      } else {
        if (!out.request_target.assign(tail) || out.request_target.size() != tail.size()) {
          return foundation::unexpected(foundation::Status{foundation::StatusCode::PathTooLong});
        }
      }
    }
    return out;
  }
};

// Streaming request-body pull callback (`0` bytes produced == end-of-body).
// Enables multi-megabyte SD backup / attachment uploads without loading files into PSRAM!
using HttpBodyStreamReader =
    foundation::FunctionView<foundation::Expected<std::size_t>(std::span<std::uint8_t>)>;

// Fluent zero-heap HTTP/1.1 request specification & builder supporting in-memory spans, streaming
// VFS body readers, Bearer API tokens (AI providers / `gearbox-bridge`), and RFC 7617 Basic Auth.
class HttpRequest {
 public:
  using Method = HttpMethod;

  HttpRequest() noexcept = default;

  [[nodiscard]] static HttpRequest get(std::string_view target_url) noexcept {
    return make_with_method(HttpMethod::Get, target_url);
  }
  [[nodiscard]] static HttpRequest head(std::string_view target_url) noexcept {
    return make_with_method(HttpMethod::Head, target_url);
  }
  [[nodiscard]] static HttpRequest post(std::string_view target_url) noexcept {
    return make_with_method(HttpMethod::Post, target_url);
  }
  [[nodiscard]] static HttpRequest put(std::string_view target_url) noexcept {
    return make_with_method(HttpMethod::Put, target_url);
  }
  [[nodiscard]] static HttpRequest del(std::string_view target_url) noexcept {
    return make_with_method(HttpMethod::Delete, target_url);
  }
  [[nodiscard]] static HttpRequest propfind(std::string_view target_url) noexcept {
    return make_with_method(HttpMethod::Propfind, target_url);
  }

  HttpRequest& method(HttpMethod req_method) noexcept {
    method_ = req_method;
    return *this;
  }

  HttpRequest& url(std::string_view raw_url) noexcept {
    const auto parsed = ParsedUrl::parse(raw_url);
    if (!parsed.has_value()) {
      sticky_error_ = parsed.error();
    } else {
      url_ = parsed.value();
      url_present_ = true;
    }
    return *this;
  }

  HttpRequest& header(std::string_view header_name, std::string_view header_value) noexcept {
    const foundation::Status st = headers_.set(header_name, header_value);
    if (!st.is_ok()) {
      sticky_error_ = st;
    }
    return *this;
  }

  HttpRequest& content_type(std::string_view media_type) noexcept {
    return header("Content-Type", media_type);
  }

  HttpRequest& accept(std::string_view media_type) noexcept { return header("Accept", media_type); }

  // Attaches `"Authorization: Bearer <token>"`, scrubbing intermediate buffer bytes on exit.
  HttpRequest& bearer_auth(std::string_view bearer_token) noexcept {
    if (bearer_token.empty()) {
      sticky_error_ = foundation::StatusCode::InvalidArgument;
      return *this;
    }
    security::SecureBuffer<HttpHeaderField::kMaxValueBytes> auth_buf{};
    if (!auth_buf.assign_text("Bearer ").is_ok() ||
        !auth_buf
             .append(std::span<const std::uint8_t>{
                 reinterpret_cast<const std::uint8_t*>(bearer_token.data()), bearer_token.size()})
             .is_ok()) {
      sticky_error_ = foundation::StatusCode::BufferTooSmall;
      return *this;
    }
    return header("Authorization", auth_buf.as_string_view());
  }

  // RFC 7617 HTTP Basic Authentication (`"Authorization: Basic <base64(user:password)>"`),
  // scrubbing both raw `user:password` and intermediate Base64 buffers via `SecureBuffer`.
  HttpRequest& basic_auth(std::string_view username, std::string_view password) noexcept {
    if (username.find(':') != std::string_view::npos) {
      sticky_error_ = foundation::StatusCode::InvalidArgument;
      return *this;
    }
    security::SecureBuffer<256U> combined{};
    const auto user_bytes = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(username.data()), username.size()};
    const auto pass_bytes = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(password.data()), password.size()};
    if (!combined.append(user_bytes).is_ok() ||
        !combined.append_byte(static_cast<std::uint8_t>(':')).is_ok() ||
        !combined.append(pass_bytes).is_ok()) {
      sticky_error_ = foundation::StatusCode::BufferTooSmall;
      return *this;
    }

    security::SecureBuffer<HttpHeaderField::kMaxValueBytes> header_buf{};
    if (!header_buf.assign_text("Basic ").is_ok() ||
        !append_base64_encoded(combined.bytes(), header_buf).is_ok()) {
      sticky_error_ = foundation::StatusCode::BufferTooSmall;
      return *this;
    }
    return header("Authorization", header_buf.as_string_view());
  }

  HttpRequest& body_bytes(std::span<const std::uint8_t> payload) noexcept {
    body_span_ = payload;
    stream_reader_ = HttpBodyStreamReader{};
    known_stream_length_ = foundation::kNullOpt;
    return *this;
  }

  HttpRequest& body_text(std::string_view utf8_payload,
                         std::string_view media_type = "application/json; charset=utf-8") noexcept {
    body_span_ = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(utf8_payload.data()), utf8_payload.size()};
    stream_reader_ = HttpBodyStreamReader{};
    known_stream_length_ = foundation::kNullOpt;
    return content_type(media_type);
  }

  // Configures zero-buffering streaming upload (`known_length == kNullOpt` selects
  // `Transfer-Encoding: chunked`).
  HttpRequest& body_stream(
      HttpBodyStreamReader chunk_reader,
      foundation::Optional<std::uint64_t> known_length = foundation::kNullOpt) noexcept {
    body_span_ = {};
    stream_reader_ = chunk_reader;
    known_stream_length_ = known_length;
    return *this;
  }

  [[nodiscard]] HttpMethod method() const noexcept { return method_; }
  [[nodiscard]] const ParsedUrl& parsed_url() const noexcept { return url_; }
  [[nodiscard]] const HttpHeaderCollection& headers() const noexcept { return headers_; }
  [[nodiscard]] std::span<const std::uint8_t> inline_body() const noexcept { return body_span_; }
  [[nodiscard]] bool has_streaming_body() const noexcept {
    return static_cast<bool>(stream_reader_);
  }
  [[nodiscard]] HttpBodyStreamReader streaming_body_reader() const noexcept {
    return stream_reader_;
  }
  [[nodiscard]] foundation::Optional<std::uint64_t> streaming_content_length() const noexcept {
    return known_stream_length_;
  }

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (!sticky_error_.is_ok()) {
      return sticky_error_;
    }
    if (!url_present_ || url_.host.empty()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (url_.scheme != UrlScheme::Http && url_.scheme != UrlScheme::Https) {
      return foundation::StatusCode::InvalidArgument;
    }
    return foundation::Status::ok();
  }

 private:
  [[nodiscard]] static HttpRequest make_with_method(HttpMethod req_method,
                                                    std::string_view raw_url) noexcept {
    HttpRequest req{};
    req.method(req_method).url(raw_url);
    return req;
  }

  template <std::size_t Cap>
  [[nodiscard]] static foundation::Status append_base64_encoded(
      std::span<const std::uint8_t> input, security::SecureBuffer<Cap>& out_buffer) noexcept {
    static constexpr char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::size_t idx = 0U;
    while ((idx + 3U) <= input.size()) {
      const std::uint32_t triple = (static_cast<std::uint32_t>(input[idx]) << 16U) |
                                   (static_cast<std::uint32_t>(input[idx + 1U]) << 8U) |
                                   static_cast<std::uint32_t>(input[idx + 2U]);
      if (!out_buffer.append_byte(static_cast<std::uint8_t>(kAlphabet[(triple >> 18U) & 0x3FU]))
               .is_ok() ||
          !out_buffer.append_byte(static_cast<std::uint8_t>(kAlphabet[(triple >> 12U) & 0x3FU]))
               .is_ok() ||
          !out_buffer.append_byte(static_cast<std::uint8_t>(kAlphabet[(triple >> 6U) & 0x3FU]))
               .is_ok() ||
          !out_buffer.append_byte(static_cast<std::uint8_t>(kAlphabet[triple & 0x3FU])).is_ok()) {
        return foundation::StatusCode::BufferTooSmall;
      }
      idx += 3U;
    }

    const std::size_t rem = input.size() - idx;
    if (rem == 1U) {
      const std::uint32_t val = static_cast<std::uint32_t>(input[idx]) << 16U;
      if (!out_buffer.append_byte(static_cast<std::uint8_t>(kAlphabet[(val >> 18U) & 0x3FU]))
               .is_ok() ||
          !out_buffer.append_byte(static_cast<std::uint8_t>(kAlphabet[(val >> 12U) & 0x3FU]))
               .is_ok() ||
          !out_buffer.append_byte(static_cast<std::uint8_t>('=')).is_ok() ||
          !out_buffer.append_byte(static_cast<std::uint8_t>('=')).is_ok()) {
        return foundation::StatusCode::BufferTooSmall;
      }
    } else if (rem == 2U) {
      const std::uint32_t val = (static_cast<std::uint32_t>(input[idx]) << 16U) |
                                (static_cast<std::uint32_t>(input[idx + 1U]) << 8U);
      if (!out_buffer.append_byte(static_cast<std::uint8_t>(kAlphabet[(val >> 18U) & 0x3FU]))
               .is_ok() ||
          !out_buffer.append_byte(static_cast<std::uint8_t>(kAlphabet[(val >> 12U) & 0x3FU]))
               .is_ok() ||
          !out_buffer.append_byte(static_cast<std::uint8_t>(kAlphabet[(val >> 6U) & 0x3FU]))
               .is_ok() ||
          !out_buffer.append_byte(static_cast<std::uint8_t>('=')).is_ok()) {
        return foundation::StatusCode::BufferTooSmall;
      }
    }
    return foundation::Status::ok();
  }

  HttpMethod method_{HttpMethod::Get};
  ParsedUrl url_{};
  bool url_present_{false};
  HttpHeaderCollection headers_{};
  std::span<const std::uint8_t> body_span_{};
  HttpBodyStreamReader stream_reader_{};
  foundation::Optional<std::uint64_t> known_stream_length_{foundation::kNullOpt};
  foundation::Status sticky_error_{foundation::Status::ok()};
};

static_assert(ParsedUrl::kMaxTargetBytes >= 1'023U);

}  // namespace gbx::api::networking
