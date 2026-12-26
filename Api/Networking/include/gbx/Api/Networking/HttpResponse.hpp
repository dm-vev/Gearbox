/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   HttpResponse.hpp
 *
 * Layer 2 IP, DNS, HTTP, TLS, SSH, WebSocket, and Wi-Fi burst API header for http response.
 * Primary types: HttpBodyFraming, HttpResponse.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Networking/HttpHeader.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::networking {

enum class HttpBodyFraming : std::uint8_t {
  EmptyNoBody = 0,
  FixedContentLength = 1,
  ChunkedTransferEncoding = 2,
  CloseDelimited = 3,
};

// Move-only RAII HTTP/1.1 response header + streaming body reader.
// Transparently deframes both `Content-Length` and RFC 9112 `Transfer-Encoding: chunked` streams
// (including SSE `text/event-stream` LLM token streams and multi-megabyte RSS/OTA/map payloads)
// without buffering full responses in PSRAM, and returns clean keep-alive connections back to
// `HttpClient`'s pool once `body_complete()` reaches true.
class HttpResponse {
 public:
  static constexpr std::size_t kMaxReasonPhraseBytes = 47U;

  HttpResponse() noexcept = default;

  HttpResponse(system::DescriptorHandle body_stream_handle, std::uint16_t http_status_code,
               std::string_view reason_text, const HttpHeaderCollection& parsed_headers,
               HttpBodyFraming body_framing) noexcept
      : body_stream_handle_(std::move(body_stream_handle)),
        status_code_(http_status_code),
        framing_(body_framing),
        headers_(parsed_headers),
        eof_reached_(body_framing == HttpBodyFraming::EmptyNoBody) {
    (void)reason_phrase_.assign(reason_text);
  }

  HttpResponse(const HttpResponse&) = delete;
  HttpResponse& operator=(const HttpResponse&) = delete;

  HttpResponse(HttpResponse&& other) noexcept
      : body_stream_handle_(std::move(other.body_stream_handle_)),
        status_code_(std::exchange(other.status_code_, 0U)),
        framing_(other.framing_),
        reason_phrase_(other.reason_phrase_),
        headers_(other.headers_),
        bytes_read_so_far_(std::exchange(other.bytes_read_so_far_, 0ULL)),
        eof_reached_(std::exchange(other.eof_reached_, true)) {}

  HttpResponse& operator=(HttpResponse&& other) noexcept {
    if (this != &other) {
      abort_stream();
      body_stream_handle_ = std::move(other.body_stream_handle_);
      status_code_ = std::exchange(other.status_code_, 0U);
      framing_ = other.framing_;
      reason_phrase_ = other.reason_phrase_;
      headers_ = other.headers_;
      bytes_read_so_far_ = std::exchange(other.bytes_read_so_far_, 0ULL);
      eof_reached_ = std::exchange(other.eof_reached_, true);
    }
    return *this;
  }

  ~HttpResponse() noexcept { abort_stream(); }

  // --- HTTP Status Code Predicates ---

  [[nodiscard]] constexpr std::uint16_t status_code() const noexcept { return status_code_; }
  [[nodiscard]] std::string_view reason_phrase() const noexcept { return reason_phrase_.view(); }

  [[nodiscard]] constexpr bool is_informational() const noexcept {
    return status_code_ >= 100U && status_code_ < 200U;
  }

  [[nodiscard]] constexpr bool is_success() const noexcept {
    return status_code_ >= 200U && status_code_ < 300U;
  }

  [[nodiscard]] constexpr bool is_redirect() const noexcept {
    return status_code_ >= 300U && status_code_ < 400U;
  }

  [[nodiscard]] constexpr bool is_not_modified() const noexcept { return status_code_ == 304U; }

  [[nodiscard]] constexpr bool is_client_error() const noexcept {
    return status_code_ >= 400U && status_code_ < 500U;
  }

  [[nodiscard]] constexpr bool is_server_error() const noexcept {
    return status_code_ >= 500U && status_code_ < 600U;
  }

  // --- Parsed Response Headers ---

  [[nodiscard]] const HttpHeaderCollection& headers() const noexcept { return headers_; }

  [[nodiscard]] foundation::Optional<std::string_view> header(
      std::string_view header_name) const noexcept {
    return headers_.find(header_name);
  }

  [[nodiscard]] foundation::Optional<std::uint64_t> content_length() const noexcept {
    return headers_.content_length();
  }

  [[nodiscard]] HttpBodyFraming body_framing() const noexcept { return framing_; }

  [[nodiscard]] bool is_chunked() const noexcept {
    return framing_ == HttpBodyFraming::ChunkedTransferEncoding;
  }

  [[nodiscard]] std::uint64_t body_bytes_read() const noexcept { return bytes_read_so_far_; }
  [[nodiscard]] bool body_complete() const noexcept { return eof_reached_; }

  // --- Streaming Deframed Body Reader (`0` returned == clean end of HTTP response body) ---

  [[nodiscard]] foundation::Expected<std::size_t> read_body_chunk(
      std::span<std::uint8_t> destination,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_read_body_chunk(
      std::span<std::uint8_t> destination,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  // Reads the entire remaining response body into `destination_buffer`, failing with
  // `StatusCode::MessageTooLarge` if the server sends more than `destination_buffer.size()` bytes.
  [[nodiscard]] foundation::Expected<std::size_t> read_full_body_bounded(
      std::span<std::uint8_t> destination_buffer,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    std::size_t total = 0U;
    while (!eof_reached_) {
      if (total >= destination_buffer.size()) {
        std::uint8_t probe = 0U;
        const auto extra = read_body_chunk(std::span<std::uint8_t>{&probe, 1U}, deadline);
        if (!extra.has_value()) {
          return foundation::unexpected(extra.error());
        }
        if (extra.value() > 0U) {
          abort_stream();
          return foundation::unexpected(
              foundation::Status{foundation::StatusCode::MessageTooLarge});
        }
        break;
      }
      const auto chunk = read_body_chunk(destination_buffer.subspan(total), deadline);
      if (!chunk.has_value()) {
        return foundation::unexpected(chunk.error());
      }
      if (chunk.value() == 0U) {
        break;
      }
      total += chunk.value();
    }
    return total;
  }

  void abort_stream() noexcept {
    (void)body_stream_handle_.reset();
    eof_reached_ = true;
  }

 private:
  system::DescriptorHandle body_stream_handle_{};
  std::uint16_t status_code_{0U};
  HttpBodyFraming framing_{HttpBodyFraming::EmptyNoBody};
  foundation::StaticString<kMaxReasonPhraseBytes> reason_phrase_{};
  HttpHeaderCollection headers_{};
  std::uint64_t bytes_read_so_far_{0ULL};
  bool eof_reached_{true};
};

}  // namespace gbx::api::networking
