/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   HttpClient.hpp
 *
 * Layer 2 IP, DNS, HTTP, TLS, SSH, WebSocket, and Wi-Fi burst API header for http client.
 * Primary types: HttpClientConfiguration, HttpDownloadOutcome, HttpPoolTelemetry, HttpClient.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

#include "gbx/Api/Networking/HttpRequest.hpp"
#include "gbx/Api/Networking/HttpResponse.hpp"
#include "gbx/Api/Networking/NetworkingError.hpp"
#include "gbx/Api/Networking/SocketOptions.hpp"
#include "gbx/Api/Networking/TlsConfiguration.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::networking {

struct HttpClientConfiguration {
  static constexpr std::uint8_t kMaxKeepAlivePoolSize = 6U;
  static constexpr std::size_t kDefaultMaxHeaderBytes = 16'384U;

  std::uint8_t max_idle_connections{4U};
  std::uint8_t max_redirects{3U};
  bool allow_https_to_http_downgrade_redirect{false};
  std::size_t max_response_header_bytes{kDefaultMaxHeaderBytes};
  foundation::Duration idle_keep_alive_ttl{foundation::Duration::from_seconds(25)};
  SocketOptions socket_options{};
  TlsConfiguration tls_configuration{};
  foundation::StaticString<47U> user_agent{"Gearbox6/1.0 (T-Deck-Plus)"};

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (max_idle_connections > kMaxKeepAlivePoolSize || max_response_header_bytes < 512U ||
        max_response_header_bytes > 32'768U) {
      return foundation::StatusCode::OutOfRange;
    }
    if (const auto sock_st = socket_options.validate(); !sock_st.is_ok()) {
      return sock_st;
    }
    return tls_configuration.validate();
  }
};

struct HttpDownloadOutcome {
  std::uint16_t status_code{0U};
  bool not_modified_304{false};
  std::uint64_t bytes_written_to_file{0ULL};
  foundation::StaticString<63U> etag{};
  foundation::StaticString<47U> last_modified{};
};

struct HttpPoolTelemetry {
  std::uint8_t active_connections{0U};
  std::uint8_t idle_pooled_connections{0U};
  std::uint32_t total_requests_executed{0U};
  std::uint32_t reused_keep_alive_hits{0U};
};

// Move-only connection-pooling embedded HTTPS / HTTP/1.1 client optimized for Gearbox6's burst
// Wi-Fi model (reusing warm TLS 1.3 sessions + `DnsTtlCache` across RSS feeds, Telegram bridge
// attachment pulls, LLM API completions, OTA package downloads, and offline map tile fetches).
class HttpClient {
 public:
  static constexpr std::size_t kDefaultFileStreamChunkBytes = 4'096U;

  HttpClient() noexcept = default;
  explicit HttpClient(system::DescriptorHandle client_pool_handle) noexcept
      : pool_handle_(std::move(client_pool_handle)) {}

  HttpClient(const HttpClient&) = delete;
  HttpClient& operator=(const HttpClient&) = delete;
  HttpClient(HttpClient&&) noexcept = default;
  HttpClient& operator=(HttpClient&&) noexcept = default;
  ~HttpClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<HttpClient> create(
      const HttpClientConfiguration& configuration = {}) noexcept;

  [[nodiscard]] bool is_valid() const noexcept { return pool_handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_valid(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return pool_handle_.borrow(); }

  // Executes an HTTP/1.1 or HTTPS request (automatically following up to `max_redirects` safe
  // redirects while stripping `Authorization` headers across cross-origin redirects!).
  [[nodiscard]] foundation::Expected<HttpResponse> execute(
      const HttpRequest& request,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Non-coroutine thin wrapper eagerly serializing `request` headers/URL before suspension so
  // temporary `HttpRequest::get(...)` builders never dangle if the returned `Task` is stored,
  // moved, or spawned via `DetachedTask::spawn`, while keeping the coroutine frame < 256 bytes.
  [[nodiscard]] coroutines::Task<foundation::Expected<HttpResponse>> async_execute(
      const HttpRequest& request,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    auto pending = begin_async_execute(request, deadline);
    return complete_async_execute(std::move(pending), executor, deadline);
  }

  // Streams an HTTP/HTTPS resource directly into an open `storage::File` on microSD in 4 KiB
  // chunks (`zero` full-file PSRAM buffering) with optional `If-None-Match` ETag caching and
  // `max_download_bytes` quota protection.
  [[nodiscard]] foundation::Expected<HttpDownloadOutcome> download_to_file(
      std::string_view url,
      storage::File& destination_file,
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      std::uint64_t max_download_bytes = 64ULL * 1024ULL * 1024ULL,
      std::string_view cached_etag = {}) const noexcept;

  // Non-coroutine thin wrapper eagerly capturing `url` and `cached_etag` before suspension so
  // temporary URL/ETag `string_view`s never dangle across lazy `Task` scheduling (`destination_file`
  // is the caller-owned output VFS file that must outlive the `co_await`).
  [[nodiscard]] coroutines::Task<foundation::Expected<HttpDownloadOutcome>> async_download_to_file(
      std::string_view url,
      storage::File& destination_file,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      std::uint64_t max_download_bytes = 64ULL * 1024ULL * 1024ULL,
      std::string_view cached_etag = {}) const noexcept {
    auto pending = begin_async_download_to_file(url, cached_etag, max_download_bytes, deadline);
    return complete_async_download_to_file(std::move(pending), &destination_file, executor,
                                           deadline, max_download_bytes);
  }

  // Closes all idle keep-alive sockets immediately (called before releasing a `WifiBurstLease`).
  [[nodiscard]] foundation::Status close_idle_connections() const noexcept;

  [[nodiscard]] foundation::Expected<HttpPoolTelemetry> pool_telemetry() const noexcept;

 private:
  [[nodiscard]] foundation::Expected<system::DescriptorHandle> begin_async_execute(
      const HttpRequest& request,
      foundation::Deadline deadline) const noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<HttpResponse>> complete_async_execute(
      foundation::Expected<system::DescriptorHandle> pending_transaction,
      coroutines::IAsyncExecutor* executor,
      foundation::Deadline deadline) noexcept;

  [[nodiscard]] foundation::Expected<system::DescriptorHandle> begin_async_download_to_file(
      std::string_view url,
      std::string_view cached_etag,
      std::uint64_t max_download_bytes,
      foundation::Deadline deadline) const noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<HttpDownloadOutcome>>
  complete_async_download_to_file(foundation::Expected<system::DescriptorHandle> pending_download,
                                  storage::File* destination_file,
                                  coroutines::IAsyncExecutor* executor,
                                  foundation::Deadline deadline,
                                  std::uint64_t max_download_bytes) noexcept;

  system::DescriptorHandle pool_handle_{};
};

}  // namespace gbx::api::networking
