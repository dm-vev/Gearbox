/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiApplication
 * File:   ClipboardClient.hpp
 *
 * Layer 2 application lifecycle, manifest, settings, and runtime API header for clipboard client.
 * Primary types: ClipboardMimeKind, ClipboardItemSnapshot, ClipboardClient.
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
#include <type_traits>
#include <utility>

#include "gbx/Api/Application/Intent.hpp"
#include "gbx/Api/Ipc/MessageHeader.hpp"
#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::application {

inline constexpr std::string_view kClipboardServiceName = "gbx.app.clipboard";
inline constexpr ipc::ProtocolId kClipboardProtocol =
    ipc::protocol_id_from_name(kClipboardServiceName);

// Typed system clipboard payload classification for communicator copy/paste workflows.
enum class ClipboardMimeKind : std::uint8_t {
  PlainTextUtf8 = 0U,
  Uri = 1U,
  Coordinates = 2U,
};

// Mandatory auto-expiring TTL bounds for sensitive secrets (KeePass Vault passwords, SSH
// passphrases, & 2FA TOTP codes), aligned 1:1 with `Api::Security::VaultSession`
// (`kDefaultClipboardAutoWipe = 20s`, `kMaxClipboardAutoWipe = 60s`) so copied credentials are
// deterministically zero-scrubbed from RAM on deadline or screen lock.
inline constexpr std::size_t kMaxClipboardTextBytes = 2047U;
inline constexpr foundation::Duration kMinClipboardAutoClearTtl =
    foundation::Duration::from_seconds(1);
inline constexpr foundation::Duration kDefaultSensitiveSecretTtl =
    foundation::Duration::from_seconds(20);
inline constexpr foundation::Duration kMaxSensitiveSecretTtl =
    foundation::Duration::from_seconds(60);
inline constexpr foundation::Duration kMaxStandardClipboardTtl =
    foundation::Duration::from_seconds(3600);

using ClipboardTextBuffer = foundation::StaticString<kMaxClipboardTextBytes>;
using SensitiveClipboardBuffer = security::SecureBuffer<kMaxClipboardTextBytes>;

// Snapshot of the current system clipboard entry.
// Deterministically zero-scrubs `text_utf8` with a dead-store-resistant volatile compiler barrier
// on destruction and move-out so sensitive passwords/TOTP codes never linger on caller stacks.
struct ClipboardItemSnapshot {
  bool has_content{false};
  ClipboardMimeKind mime_kind{ClipboardMimeKind::PlainTextUtf8};
  bool sensitive_secret{false};
  std::uint64_t revision_sequence{0ULL};
  foundation::Optional<foundation::MonotonicTime> auto_clear_at{};
  ClipboardTextBuffer text_utf8{};

  ClipboardItemSnapshot() noexcept = default;

  ClipboardItemSnapshot(const ClipboardItemSnapshot& other) noexcept
      : has_content(other.has_content),
        mime_kind(other.mime_kind),
        sensitive_secret(other.sensitive_secret),
        revision_sequence(other.revision_sequence),
        auto_clear_at(other.auto_clear_at),
        text_utf8(other.text_utf8) {}

  ClipboardItemSnapshot& operator=(const ClipboardItemSnapshot& other) noexcept {
    if (this != &other) {
      zeroize();
      has_content = other.has_content;
      mime_kind = other.mime_kind;
      sensitive_secret = other.sensitive_secret;
      revision_sequence = other.revision_sequence;
      auto_clear_at = other.auto_clear_at;
      text_utf8 = other.text_utf8;
    }
    return *this;
  }

  ClipboardItemSnapshot(ClipboardItemSnapshot&& other) noexcept
      : has_content(other.has_content),
        mime_kind(other.mime_kind),
        sensitive_secret(other.sensitive_secret),
        revision_sequence(other.revision_sequence),
        auto_clear_at(other.auto_clear_at),
        text_utf8(other.text_utf8) {
    other.zeroize();
  }

  ClipboardItemSnapshot& operator=(ClipboardItemSnapshot&& other) noexcept {
    if (this != &other) {
      zeroize();
      has_content = other.has_content;
      mime_kind = other.mime_kind;
      sensitive_secret = other.sensitive_secret;
      revision_sequence = other.revision_sequence;
      auto_clear_at = other.auto_clear_at;
      text_utf8 = other.text_utf8;
      other.zeroize();
    }
    return *this;
  }

  ~ClipboardItemSnapshot() noexcept { zeroize(); }

  void zeroize() noexcept {
    security::secure_zero_memory(&text_utf8, sizeof(text_utf8));
    text_utf8.clear();
    has_content = false;
    mime_kind = ClipboardMimeKind::PlainTextUtf8;
    sensitive_secret = false;
    revision_sequence = 0ULL;
    auto_clear_at.reset();
  }

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    (void)writer.write_bool(has_content);
    (void)writer.write_u8(static_cast<std::uint8_t>(mime_kind));
    (void)writer.write_bool(sensitive_secret);
    (void)writer.write_u64(revision_sequence);
    (void)writer.write_bool(auto_clear_at.has_value());
    if (auto_clear_at.has_value()) {
      (void)writer.write_monotonic_time(auto_clear_at.value());
    }
    return writer.write_string(text_utf8.view());
  }

  [[nodiscard]] static foundation::Expected<ClipboardItemSnapshot> decode(
      ipc::MessageReader& reader) noexcept {
    const auto has_c = reader.read_bool();
    const auto raw_mime = reader.read_u8();
    const auto is_sens = reader.read_bool();
    const auto rev = reader.read_u64();
    const auto has_exp = reader.read_bool();
    if (!has_c.has_value() || !raw_mime.has_value() || !is_sens.has_value() || !rev.has_value() ||
        !has_exp.has_value() ||
        raw_mime.value() > static_cast<std::uint8_t>(ClipboardMimeKind::Coordinates)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }

    foundation::Optional<foundation::MonotonicTime> exp_ts{foundation::kNullOpt};
    if (has_exp.value()) {
      const auto parsed_ts = reader.read_monotonic_time();
      if (!parsed_ts.has_value()) {
        return foundation::unexpected(parsed_ts.error());
      }
      exp_ts.emplace(parsed_ts.value());
    }

    const auto txt_sv = reader.read_string(kMaxClipboardTextBytes);
    if (!txt_sv.has_value()) {
      return foundation::unexpected(txt_sv.error());
    }

    ClipboardItemSnapshot out{};
    out.has_content = has_c.value();
    out.mime_kind = static_cast<ClipboardMimeKind>(raw_mime.value());
    out.sensitive_secret = is_sens.value();
    out.revision_sequence = rev.value();
    out.auto_clear_at = exp_ts;
    (void)out.text_utf8.assign(txt_sv.value());
    return out;
  }
};

// Move-only RAII system clipboard client supporting UTF-8 text, URIs, WGS84 coordinates, and
// mandatory auto-expiring TTL scrubbing for Vault passwords & TOTP codes.
// All `async_*` methods suspend non-blockingly on `WaitSet` / `EventLoop` via `ipc::RpcClient`.
// Requires `ServiceCapability::ClipboardAccess`.
class ClipboardClient {
 public:
  static constexpr ipc::MethodOrdinal kMethodWriteEntry = 1U;
  static constexpr ipc::MethodOrdinal kMethodGetText = 2U;
  static constexpr ipc::MethodOrdinal kMethodReadSnapshot = 3U;
  static constexpr ipc::MethodOrdinal kMethodClear = 4U;

  ClipboardClient() noexcept = default;
  explicit ClipboardClient(system::DescriptorHandle broker_endpoint) noexcept
      : rpc_(std::move(broker_endpoint), kClipboardProtocol) {}
  explicit ClipboardClient(ipc::RpcClient rpc_client) noexcept : rpc_(std::move(rpc_client)) {}

  ClipboardClient(const ClipboardClient&) = delete;
  ClipboardClient& operator=(const ClipboardClient&) = delete;
  ClipboardClient(ClipboardClient&&) noexcept = default;
  ClipboardClient& operator=(ClipboardClient&&) noexcept = default;
  ~ClipboardClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<ClipboardClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<ClipboardClient>> async_connect(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto dir = ipc::ServiceDirectory::connect(foundation::Deadline::immediate());
    if (!dir.has_value()) {
      co_return foundation::unexpected(dir.error());
    }
    auto endpoint_res = co_await dir.value().async_connect_service(
        kClipboardServiceName, ipc::ServiceVersion{1U, 0U}, deadline, executor);
    if (!endpoint_res.has_value()) {
      co_return foundation::unexpected(endpoint_res.error());
    }
    co_return ClipboardClient{std::move(endpoint_res).value()};
  }

  [[nodiscard]] static ClipboardClient adopt(system::DescriptorHandle broker_endpoint) noexcept {
    return ClipboardClient{std::move(broker_endpoint)};
  }

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return rpc_.handle(); }

  // Copies `utf8_text` into the system clipboard with an optional `auto_clear_ttl` timer.
  // Pass `auto_clear_ttl` (e.g. `kDefaultSensitiveSecretTtl` = 20 s) for Vault passwords & TOTP!
  [[nodiscard]] foundation::Status set_text(
      std::string_view utf8_text,
      foundation::Optional<foundation::Duration> auto_clear_ttl = foundation::kNullOpt)
      const noexcept {
    return write_entry(ClipboardMimeKind::PlainTextUtf8, utf8_text, auto_clear_ttl, false);
  }

  [[nodiscard]] coroutines::Task<foundation::Status> async_set_text(
      std::string_view utf8_text,
      foundation::Optional<foundation::Duration> auto_clear_ttl = foundation::kNullOpt,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    co_return co_await async_write_entry(
        ClipboardMimeKind::PlainTextUtf8, utf8_text, auto_clear_ttl, false, executor, deadline);
  }

  // Dedicated high-assurance clipboard setter for KeePass Vault passwords, SSH passphrases, and
  // 2FA TOTP codes: enforces a finite TTL in `[1 s, 60 s]` (default 20 s) and flags the broker
  // to zero-scrub the buffer immediately upon TTL expiry or screen lock.
  [[nodiscard]] foundation::Status set_sensitive_secret(
      std::string_view secret_utf8,
      foundation::Duration mandatory_auto_clear_ttl = kDefaultSensitiveSecretTtl) const noexcept {
    if (mandatory_auto_clear_ttl.is_infinite() ||
        mandatory_auto_clear_ttl < kMinClipboardAutoClearTtl ||
        mandatory_auto_clear_ttl > kMaxSensitiveSecretTtl) {
      return foundation::StatusCode::OutOfRange;
    }
    return write_entry(
        ClipboardMimeKind::PlainTextUtf8, secret_utf8,
        foundation::Optional<foundation::Duration>{mandatory_auto_clear_ttl}, true);
  }

  [[nodiscard]] coroutines::Task<foundation::Status> async_set_sensitive_secret(
      std::string_view secret_utf8,
      foundation::Duration mandatory_auto_clear_ttl = kDefaultSensitiveSecretTtl,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (mandatory_auto_clear_ttl.is_infinite() ||
        mandatory_auto_clear_ttl < kMinClipboardAutoClearTtl ||
        mandatory_auto_clear_ttl > kMaxSensitiveSecretTtl) {
      co_return foundation::Status{foundation::StatusCode::OutOfRange};
    }
    co_return co_await async_write_entry(
        ClipboardMimeKind::PlainTextUtf8, secret_utf8,
        foundation::Optional<foundation::Duration>{mandatory_auto_clear_ttl}, true, executor,
        deadline);
  }

  [[nodiscard]] foundation::Status set_uri(
      std::string_view uri_text,
      foundation::Optional<foundation::Duration> auto_clear_ttl = foundation::kNullOpt)
      const noexcept {
    if (uri_text.find(':') == std::string_view::npos) {
      return foundation::StatusCode::InvalidArgument;
    }
    return write_entry(ClipboardMimeKind::Uri, uri_text, auto_clear_ttl, false);
  }

  [[nodiscard]] coroutines::Task<foundation::Status> async_set_uri(
      std::string_view uri_text,
      foundation::Optional<foundation::Duration> auto_clear_ttl = foundation::kNullOpt,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (uri_text.find(':') == std::string_view::npos) {
      co_return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    co_return co_await async_write_entry(
        ClipboardMimeKind::Uri, uri_text, auto_clear_ttl, false, executor, deadline);
  }

  [[nodiscard]] foundation::Status set_coordinates(
      GeoCoordinate coordinate,
      foundation::Optional<foundation::Duration> auto_clear_ttl = foundation::kNullOpt)
      const noexcept {
    if (!coordinate.is_valid()) {
      return foundation::StatusCode::OutOfRange;
    }
    const auto formatted = coordinate.to_geo_uri();
    return write_entry(ClipboardMimeKind::Coordinates, formatted.view(), auto_clear_ttl, false);
  }

  [[nodiscard]] coroutines::Task<foundation::Status> async_set_coordinates(
      GeoCoordinate coordinate,
      foundation::Optional<foundation::Duration> auto_clear_ttl = foundation::kNullOpt,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!coordinate.is_valid()) {
      co_return foundation::Status{foundation::StatusCode::OutOfRange};
    }
    const auto formatted = coordinate.to_geo_uri();
    co_return co_await async_write_entry(
        ClipboardMimeKind::Coordinates, formatted.view(), auto_clear_ttl, false, executor,
        deadline);
  }

  // Reads current UTF-8 text from the clipboard (returns empty string if clipboard is cleared).
  // Prefer `get_sensitive_text()` / `get_text_into(SensitiveClipboardBuffer&)` when reading
  // potentially secret clipboard entries so caller storage is RAII-zeroized on scope exit.
  [[nodiscard]] foundation::Expected<ClipboardTextBuffer> get_text() const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<ClipboardTextBuffer>> async_get_text(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    ipc::InlineMessageWriter<16U> req{};
    ipc::InlineMessageReceiveBuffer<kMaxClipboardTextBytes + 64U> rep_buf{};
    security::ScopedMemoryZeroizer rep_guard{rep_buf.byte_storage()};
    ipc::MessageReader rep = rep_buf.prepare_reader();

    const foundation::Status st =
        co_await rpc_.async_call(kMethodGetText, req, rep, deadline, executor);
    if (!st.is_ok()) {
      co_return foundation::unexpected(st);
    }
    const auto text_sv = rep.read_string(kMaxClipboardTextBytes);
    if (!text_sv.has_value()) {
      co_return foundation::unexpected(text_sv.error());
    }
    ClipboardTextBuffer out{};
    (void)out.assign(text_sv.value());
    co_return out;
  }

  // Reads current clipboard UTF-8 bytes directly into a move-only `SensitiveClipboardBuffer`
  // (`security::SecureBuffer<2047>`) that deterministically zero-scrubs on destruction or move-out.
  [[nodiscard]] foundation::Status get_text_into(
      SensitiveClipboardBuffer& out_secret,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    out_secret.zeroize();
    ipc::InlineMessageWriter<16U> req{};
    ipc::InlineMessageReceiveBuffer<kMaxClipboardTextBytes + 64U> rep_buf{};
    security::ScopedMemoryZeroizer rep_guard{rep_buf.byte_storage()};
    ipc::MessageReader rep = rep_buf.prepare_reader();

    const foundation::Status st = rpc_.call(kMethodGetText, req, rep, deadline);
    if (!st.is_ok()) {
      return st;
    }
    const auto text_sv = rep.read_string(kMaxClipboardTextBytes);
    if (!text_sv.has_value()) {
      return text_sv.error();
    }
    return out_secret.assign_text(text_sv.value());
  }

  [[nodiscard]] foundation::Expected<SensitiveClipboardBuffer> get_sensitive_text(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    SensitiveClipboardBuffer secret{};
    const foundation::Status st = get_text_into(secret, deadline);
    if (!st.is_ok()) {
      secret.zeroize();
      return foundation::unexpected(st);
    }
    return secret;
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<SensitiveClipboardBuffer>>
  async_get_sensitive_text(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    ipc::InlineMessageWriter<16U> req{};
    ipc::InlineMessageReceiveBuffer<kMaxClipboardTextBytes + 64U> rep_buf{};
    security::ScopedMemoryZeroizer rep_guard{rep_buf.byte_storage()};
    ipc::MessageReader rep = rep_buf.prepare_reader();

    const foundation::Status st =
        co_await rpc_.async_call(kMethodGetText, req, rep, deadline, executor);
    if (!st.is_ok()) {
      co_return foundation::unexpected(st);
    }
    const auto text_sv = rep.read_string(kMaxClipboardTextBytes);
    if (!text_sv.has_value()) {
      co_return foundation::unexpected(text_sv.error());
    }
    SensitiveClipboardBuffer secret{};
    const foundation::Status assign_st = secret.assign_text(text_sv.value());
    if (!assign_st.is_ok()) {
      secret.zeroize();
      co_return foundation::unexpected(assign_st);
    }
    co_return secret;
  }

  [[nodiscard]] foundation::Expected<ClipboardItemSnapshot> read_snapshot() const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<ClipboardItemSnapshot>> async_read_snapshot(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    ipc::InlineMessageWriter<16U> req{};
    ipc::InlineMessageReceiveBuffer<kMaxClipboardTextBytes + 96U> rep_buf{};
    security::ScopedMemoryZeroizer rep_guard{rep_buf.byte_storage()};
    ipc::MessageReader rep = rep_buf.prepare_reader();

    const foundation::Status st =
        co_await rpc_.async_call(kMethodReadSnapshot, req, rep, deadline, executor);
    if (!st.is_ok()) {
      co_return foundation::unexpected(st);
    }
    co_return ClipboardItemSnapshot::decode(rep);
  }

  // Immediately zero-scrubs and empties the system clipboard buffer.
  [[nodiscard]] foundation::Status clear() const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_clear(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    ipc::InlineMessageWriter<16U> req{};
    ipc::InlineMessageReceiveBuffer<32U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    co_return co_await rpc_.async_call(kMethodClear, req, rep, deadline, executor);
  }

 private:
  [[nodiscard]] static foundation::Status validate_entry_args(
      std::string_view utf8_payload,
      foundation::Optional<foundation::Duration> auto_clear_ttl) noexcept {
    if (utf8_payload.size() > kMaxClipboardTextBytes) {
      return foundation::StatusCode::MessageTooLarge;
    }
    if (auto_clear_ttl.has_value()) {
      const foundation::Duration ttl = auto_clear_ttl.value();
      if (ttl.is_infinite() || ttl < kMinClipboardAutoClearTtl || ttl > kMaxStandardClipboardTtl) {
        return foundation::StatusCode::OutOfRange;
      }
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status write_entry(
      ClipboardMimeKind mime_kind, std::string_view utf8_payload,
      foundation::Optional<foundation::Duration> auto_clear_ttl,
      bool sensitive_secret) const noexcept {
    const foundation::Status valid_st = validate_entry_args(utf8_payload, auto_clear_ttl);
    if (!valid_st.is_ok()) {
      return valid_st;
    }
    return commit_clipboard_entry_raw(mime_kind, utf8_payload, auto_clear_ttl, sensitive_secret);
  }

  [[nodiscard]] coroutines::Task<foundation::Status> async_write_entry(
      ClipboardMimeKind mime_kind, std::string_view utf8_payload,
      foundation::Optional<foundation::Duration> auto_clear_ttl, bool sensitive_secret,
      coroutines::IAsyncExecutor* executor, foundation::Deadline deadline) const noexcept {
    const foundation::Status valid_st = validate_entry_args(utf8_payload, auto_clear_ttl);
    if (!valid_st.is_ok()) {
      co_return valid_st;
    }

    alignas(8) std::array<std::uint8_t, kMaxClipboardTextBytes + 64U> req_storage{};
    security::ScopedMemoryZeroizer req_guard{req_storage};
    ipc::MessageWriter req{req_storage};
    (void)req.write_u8(static_cast<std::uint8_t>(mime_kind));
    (void)req.write_bool(sensitive_secret);
    (void)req.write_bool(auto_clear_ttl.has_value());
    if (auto_clear_ttl.has_value()) {
      (void)req.write_duration(auto_clear_ttl.value());
    }
    const foundation::Status enc_st = req.write_string(utf8_payload);
    if (!enc_st.is_ok()) {
      co_return enc_st;
    }

    ipc::InlineMessageReceiveBuffer<32U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    co_return co_await rpc_.async_call(kMethodWriteEntry, req, rep, deadline, executor);
  }

  [[nodiscard]] foundation::Status commit_clipboard_entry_raw(
      ClipboardMimeKind mime_kind, std::string_view utf8_payload,
      foundation::Optional<foundation::Duration> auto_clear_ttl,
      bool sensitive_secret) const noexcept;

  ipc::RpcClient rpc_{};
};

static_assert(kDefaultSensitiveSecretTtl.milliseconds() == 20'000);
static_assert(kMaxSensitiveSecretTtl.milliseconds() == 60'000);
static_assert(!std::is_trivially_destructible_v<ClipboardItemSnapshot>);

}  // namespace gbx::api::application
