/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiApplication
 * File:   SettingsClient.hpp
 *
 * Layer 2 application lifecycle, manifest, settings, and runtime API header for settings client.
 * Primary types: SettingValueWireTag, SettingsMutationOp, SettingsMutationEntry, SettingsMutationBatch.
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
#include <utility>

#include "gbx/Api/Ipc/Channel.hpp"
#include "gbx/Api/Ipc/MessageHeader.hpp"
#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/WaitSet.hpp"
#include "gbx/Api/System/WaitSignal.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Foundation/Variant.hpp"

namespace gbx::api::application {

inline constexpr std::string_view kSettingsServiceName = "gbx.app.settings";
inline constexpr ipc::ProtocolId kSettingsProtocol =
    ipc::protocol_id_from_name(kSettingsServiceName);

using SettingKey = foundation::StaticString<63U>;
using SettingString = foundation::StaticString<127U>;

// Strongly-typed zero-heap configuration value (`bool`, `int64_t`, or UTF-8 `StaticString<127>`).
using SettingValue = foundation::Variant<bool, std::int64_t, SettingString>;

enum class SettingValueWireTag : std::uint8_t {
  Boolean = 0U,
  SignedInt64 = 1U,
  Utf8String = 2U,
};

[[nodiscard]] inline foundation::Status encode_setting_value(
    const SettingValue& val, ipc::MessageWriter& writer) noexcept {
  if (const bool* b = val.get_if<bool>(); b != nullptr) {
    (void)writer.write_u8(static_cast<std::uint8_t>(SettingValueWireTag::Boolean));
    return writer.write_bool(*b);
  }
  if (const std::int64_t* i = val.get_if<std::int64_t>(); i != nullptr) {
    (void)writer.write_u8(static_cast<std::uint8_t>(SettingValueWireTag::SignedInt64));
    return writer.write_i64(*i);
  }
  if (const SettingString* s = val.get_if<SettingString>(); s != nullptr) {
    (void)writer.write_u8(static_cast<std::uint8_t>(SettingValueWireTag::Utf8String));
    return writer.write_string(s->view());
  }
  return foundation::StatusCode::InvalidArgument;
}

[[nodiscard]] inline foundation::Expected<SettingValue> decode_setting_value(
    ipc::MessageReader& reader) noexcept {
  const auto raw_tag = reader.read_u8();
  if (!raw_tag.has_value() ||
      raw_tag.value() > static_cast<std::uint8_t>(SettingValueWireTag::Utf8String)) {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
  }
  switch (static_cast<SettingValueWireTag>(raw_tag.value())) {
    case SettingValueWireTag::Boolean: {
      const auto b = reader.read_bool();
      if (!b.has_value()) {
        return foundation::unexpected(b.error());
      }
      return SettingValue{b.value()};
    }
    case SettingValueWireTag::SignedInt64: {
      const auto i = reader.read_i64();
      if (!i.has_value()) {
        return foundation::unexpected(i.error());
      }
      return SettingValue{i.value()};
    }
    case SettingValueWireTag::Utf8String: {
      const auto sv = reader.read_string(SettingString::capacity());
      if (!sv.has_value()) {
        return foundation::unexpected(sv.error());
      }
      SettingString str{};
      (void)str.assign(sv.value());
      return SettingValue{str};
    }
  }
  return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
}

// Validates hierarchical dot/slash settings keys (`"ui.theme"`, `"radio.lora.active_protocol"`).
[[nodiscard]] constexpr bool is_valid_setting_key(std::string_view candidate_key) noexcept {
  if (candidate_key.empty() || candidate_key.size() > SettingKey::capacity()) {
    return false;
  }
  if (candidate_key.front() == '.' || candidate_key.front() == '/' ||
      candidate_key.back() == '.' || candidate_key.back() == '/') {
    return false;
  }
  for (char ch : candidate_key) {
    const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                    (ch >= '0' && ch <= '9') || ch == '.' || ch == '_' || ch == '-' || ch == '/';
    if (!ok) {
      return false;
    }
  }
  return true;
}

[[nodiscard]] constexpr bool is_valid_setting_prefix(std::string_view prefix) noexcept {
  if (prefix.empty()) {
    return true;
  }
  if (prefix.size() > SettingKey::capacity() || prefix.front() == '.' || prefix.front() == '/') {
    return false;
  }
  for (char ch : prefix) {
    const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                    (ch >= '0' && ch <= '9') || ch == '.' || ch == '_' || ch == '-' || ch == '/';
    if (!ok) {
      return false;
    }
  }
  return true;
}

enum class SettingsMutationOp : std::uint8_t {
  Upsert = 0U,
  Erase = 1U,
};

struct SettingsMutationEntry {
  SettingsMutationOp operation{SettingsMutationOp::Upsert};
  SettingKey key{};
  SettingValue value{false};
};

// All-or-nothing transactional configuration batch committed atomically to journaled storage.
class SettingsMutationBatch {
 public:
  static constexpr std::size_t kMaxMutations = 16U;

  SettingsMutationBatch() noexcept = default;

  [[nodiscard]] foundation::Status set_bool(std::string_view key_path, bool flag_val) noexcept {
    return append_upsert(key_path, SettingValue{flag_val});
  }

  [[nodiscard]] foundation::Status set_int(std::string_view key_path,
                                           std::int64_t int_val) noexcept {
    return append_upsert(key_path, SettingValue{int_val});
  }

  [[nodiscard]] foundation::Status set_string(std::string_view key_path,
                                              std::string_view utf8_val) noexcept {
    if (utf8_val.size() > SettingString::capacity()) {
      return foundation::StatusCode::BufferTooSmall;
    }
    SettingString str_buf{};
    if (!str_buf.assign(utf8_val) || str_buf.size() != utf8_val.size()) {
      return foundation::StatusCode::InvalidArgument;
    }
    return append_upsert(key_path, SettingValue{str_buf});
  }

  [[nodiscard]] foundation::Status erase(std::string_view key_path) noexcept {
    if (!is_valid_setting_key(key_path)) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (count_ >= kMaxMutations) {
      return foundation::StatusCode::OutOfRange;
    }
    SettingsMutationEntry& slot = entries_[count_++];
    slot.operation = SettingsMutationOp::Erase;
    (void)slot.key.assign(key_path);
    slot.value = SettingValue{false};
    return foundation::Status::ok();
  }

  void clear() noexcept { count_ = 0U; }
  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] bool empty() const noexcept { return count_ == 0U; }

  [[nodiscard]] std::span<const SettingsMutationEntry> entries() const noexcept {
    return std::span<const SettingsMutationEntry>{entries_.data(), count_};
  }

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    (void)writer.write_u8(static_cast<std::uint8_t>(count_));
    for (std::size_t idx = 0U; idx < count_; ++idx) {
      (void)writer.write_u8(static_cast<std::uint8_t>(entries_[idx].operation));
      (void)writer.write_string(entries_[idx].key.view());
      if (entries_[idx].operation == SettingsMutationOp::Upsert) {
        const foundation::Status val_st = encode_setting_value(entries_[idx].value, writer);
        if (!val_st.is_ok()) {
          return val_st;
        }
      }
    }
    return writer.status();
  }

  [[nodiscard]] static foundation::Expected<SettingsMutationBatch> decode(
      ipc::MessageReader& reader) noexcept {
    const auto cnt = reader.read_u8();
    if (!cnt.has_value() || cnt.value() > kMaxMutations) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    SettingsMutationBatch out{};
    for (std::uint8_t idx = 0U; idx < cnt.value(); ++idx) {
      const auto raw_op = reader.read_u8();
      const auto key_sv = reader.read_string(SettingKey::capacity());
      if (!raw_op.has_value() || !key_sv.has_value() ||
          raw_op.value() > static_cast<std::uint8_t>(SettingsMutationOp::Erase) ||
          !is_valid_setting_key(key_sv.value())) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
      }
      if (static_cast<SettingsMutationOp>(raw_op.value()) == SettingsMutationOp::Erase) {
        const foundation::Status st = out.erase(key_sv.value());
        if (!st.is_ok()) {
          return foundation::unexpected(st);
        }
      } else {
        auto val_res = decode_setting_value(reader);
        if (!val_res.has_value()) {
          return foundation::unexpected(val_res.error());
        }
        const foundation::Status st =
            out.append_upsert(key_sv.value(), std::move(val_res).value());
        if (!st.is_ok()) {
          return foundation::unexpected(st);
        }
      }
    }
    return out;
  }

 private:
  [[nodiscard]] foundation::Status append_upsert(std::string_view key_path,
                                                 SettingValue&& typed_val) noexcept {
    if (!is_valid_setting_key(key_path)) {
      return foundation::StatusCode::InvalidArgument;
    }
    for (std::size_t idx = 0U; idx < count_; ++idx) {
      if (entries_[idx].key.view() == key_path) {
        entries_[idx].operation = SettingsMutationOp::Upsert;
        entries_[idx].value = std::move(typed_val);
        return foundation::Status::ok();
      }
    }
    if (count_ >= kMaxMutations) {
      return foundation::StatusCode::OutOfRange;
    }
    SettingsMutationEntry& slot = entries_[count_++];
    slot.operation = SettingsMutationOp::Upsert;
    (void)slot.key.assign(key_path);
    slot.value = std::move(typed_val);
    return foundation::Status::ok();
  }

  std::array<SettingsMutationEntry, kMaxMutations> entries_{};
  std::size_t count_{0U};
};

// Live change event emitted on `SettingsClient::watch_prefix(...)` subscriptions.
struct SettingChangeEvent {
  SettingKey key{};
  bool was_erased{false};
  SettingValue updated_value{false};
  std::uint64_t commit_revision{0ULL};

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    (void)writer.write_string(key.view());
    (void)writer.write_bool(was_erased);
    if (!was_erased) {
      const foundation::Status st = encode_setting_value(updated_value, writer);
      if (!st.is_ok()) {
        return st;
      }
    }
    return writer.write_u64(commit_revision);
  }

  [[nodiscard]] static foundation::Expected<SettingChangeEvent> decode(
      ipc::MessageReader& reader) noexcept {
    const auto key_sv = reader.read_string(SettingKey::capacity());
    const auto erased = reader.read_bool();
    if (!key_sv.has_value() || !erased.has_value() || !is_valid_setting_key(key_sv.value())) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    SettingValue val{false};
    if (!erased.value()) {
      auto parsed_val = decode_setting_value(reader);
      if (!parsed_val.has_value()) {
        return foundation::unexpected(parsed_val.error());
      }
      val = std::move(parsed_val).value();
    }
    const auto rev = reader.read_u64();
    if (!rev.has_value()) {
      return foundation::unexpected(rev.error());
    }
    SettingChangeEvent out{};
    (void)out.key.assign(key_sv.value());
    out.was_erased = erased.value();
    out.updated_value = std::move(val);
    out.commit_revision = rev.value();
    return out;
  }
};

// Move-only RAII live configuration change stream scoped to a key prefix (e.g. `"radio.lora."`).
class SettingsPrefixWatcher {
 public:
  SettingsPrefixWatcher() noexcept = default;
  explicit SettingsPrefixWatcher(ipc::Channel event_stream,
                                 std::string_view watched_prefix) noexcept
      : stream_(std::move(event_stream)) {
    (void)prefix_.assign(watched_prefix);
  }

  SettingsPrefixWatcher(const SettingsPrefixWatcher&) = delete;
  SettingsPrefixWatcher& operator=(const SettingsPrefixWatcher&) = delete;
  SettingsPrefixWatcher(SettingsPrefixWatcher&&) noexcept = default;
  SettingsPrefixWatcher& operator=(SettingsPrefixWatcher&&) noexcept = default;
  ~SettingsPrefixWatcher() noexcept = default;

  [[nodiscard]] bool is_active() const noexcept { return stream_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_active(); }
  [[nodiscard]] std::string_view prefix() const noexcept { return prefix_.view(); }
  [[nodiscard]] system::BorrowedHandle channel_handle() const noexcept { return stream_.handle(); }

  void unsubscribe() noexcept { (void)stream_.release_handle().reset(); }

  [[nodiscard]] foundation::Expected<foundation::Optional<SettingChangeEvent>>
  poll_change() noexcept;

  // Non-blocking WaitSet-driven C++20 coroutine awaiting the next configuration change event.
  [[nodiscard]] coroutines::Task<foundation::Expected<SettingChangeEvent>> async_next_change(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    if (!is_active()) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    for (;;) {
      auto polled = poll_change();
      if (!polled.has_value()) {
        co_return foundation::unexpected(polled.error());
      }
      if (polled.value().has_value()) {
        co_return std::move(polled.value()).value();
      }

      const auto ready = co_await system::async_wait_handle_once(
          stream_.handle(), system::SignalMask::channel_readable_or_closed(), deadline, executor);
      if (!ready.has_value()) {
        co_return foundation::unexpected(ready.error());
      }
      if (ready.value().is_peer_closed() && !ready.value().is_readable()) {
        auto final_drain = poll_change();
        if (final_drain.has_value() && final_drain.value().has_value()) {
          co_return std::move(final_drain.value()).value();
        }
        co_return foundation::unexpected(foundation::Status{foundation::StatusCode::PeerClosed});
      }
    }
  }

 private:
  ipc::Channel stream_{};
  SettingKey prefix_{};
};

// Typed transactional OS & per-app settings client with prefix watch streams.
// All `async_*` methods suspend non-blockingly on `WaitSet` / `EventLoop` via `ipc::RpcClient`.
// Writes to system namespaces require `ServiceCapability::SettingsWrite`; apps always retain
// read/write access to their own `apps.<app_id>.*` subtree.
class SettingsClient {
 public:
  static constexpr ipc::MethodOrdinal kMethodGetValue = 1U;
  static constexpr ipc::MethodOrdinal kMethodSetBatch = 2U;
  static constexpr ipc::MethodOrdinal kMethodWatchPrefix = 3U;

  SettingsClient() noexcept = default;
  explicit SettingsClient(system::DescriptorHandle store_endpoint) noexcept
      : rpc_(std::move(store_endpoint), kSettingsProtocol) {}
  explicit SettingsClient(ipc::RpcClient rpc_client) noexcept : rpc_(std::move(rpc_client)) {}

  SettingsClient(const SettingsClient&) = delete;
  SettingsClient& operator=(const SettingsClient&) = delete;
  SettingsClient(SettingsClient&&) noexcept = default;
  SettingsClient& operator=(SettingsClient&&) noexcept = default;
  ~SettingsClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<SettingsClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<SettingsClient>> async_connect(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto dir = ipc::ServiceDirectory::connect(foundation::Deadline::immediate());
    if (!dir.has_value()) {
      co_return foundation::unexpected(dir.error());
    }
    auto endpoint_res = co_await dir.value().async_connect_service(
        kSettingsServiceName, ipc::ServiceVersion{1U, 0U}, deadline, executor);
    if (!endpoint_res.has_value()) {
      co_return foundation::unexpected(endpoint_res.error());
    }
    co_return SettingsClient{std::move(endpoint_res).value()};
  }

  [[nodiscard]] static SettingsClient adopt(system::DescriptorHandle store_endpoint) noexcept {
    return SettingsClient{std::move(store_endpoint)};
  }

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return rpc_.handle(); }

  // --- Typed readers ---

  [[nodiscard]] foundation::Expected<SettingValue> get_value(
      std::string_view key_path) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<SettingValue>> async_get_value(
      std::string_view key_path, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_valid_setting_key(key_path)) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    ipc::InlineMessageWriter<96U> req{};
    (void)req.write_string(key_path);

    ipc::InlineMessageReceiveBuffer<256U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    const foundation::Status call_st =
        co_await rpc_.async_call(kMethodGetValue, req, rep, deadline, executor);
    if (!call_st.is_ok()) {
      co_return foundation::unexpected(call_st);
    }
    co_return decode_setting_value(rep);
  }

  [[nodiscard]] foundation::Expected<bool> get_bool(std::string_view key_path) const noexcept {
    auto res = get_value(key_path);
    if (!res.has_value()) {
      return foundation::unexpected(res.error());
    }
    const bool* ptr = res.value().get_if<bool>();
    if (ptr == nullptr) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::WrongObjectType});
    }
    return *ptr;
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<bool>> async_get_bool(
      std::string_view key_path, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    auto res = co_await async_get_value(key_path, executor, deadline);
    if (!res.has_value()) {
      co_return foundation::unexpected(res.error());
    }
    const bool* ptr = res.value().get_if<bool>();
    if (ptr == nullptr) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::WrongObjectType});
    }
    co_return *ptr;
  }

  [[nodiscard]] bool get_bool_or(std::string_view key_path, bool fallback_value) const noexcept {
    const auto res = get_bool(key_path);
    return res.has_value() ? res.value() : fallback_value;
  }

  [[nodiscard]] foundation::Expected<std::int64_t> get_int(
      std::string_view key_path) const noexcept {
    auto res = get_value(key_path);
    if (!res.has_value()) {
      return foundation::unexpected(res.error());
    }
    const std::int64_t* ptr = res.value().get_if<std::int64_t>();
    if (ptr == nullptr) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::WrongObjectType});
    }
    return *ptr;
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<std::int64_t>> async_get_int(
      std::string_view key_path, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    auto res = co_await async_get_value(key_path, executor, deadline);
    if (!res.has_value()) {
      co_return foundation::unexpected(res.error());
    }
    const std::int64_t* ptr = res.value().get_if<std::int64_t>();
    if (ptr == nullptr) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::WrongObjectType});
    }
    co_return *ptr;
  }

  [[nodiscard]] std::int64_t get_int_or(std::string_view key_path,
                                        std::int64_t fallback_value) const noexcept {
    const auto res = get_int(key_path);
    return res.has_value() ? res.value() : fallback_value;
  }

  [[nodiscard]] foundation::Expected<SettingString> get_string(
      std::string_view key_path) const noexcept {
    auto res = get_value(key_path);
    if (!res.has_value()) {
      return foundation::unexpected(res.error());
    }
    const SettingString* ptr = res.value().get_if<SettingString>();
    if (ptr == nullptr) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::WrongObjectType});
    }
    return *ptr;
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<SettingString>> async_get_string(
      std::string_view key_path, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    auto res = co_await async_get_value(key_path, executor, deadline);
    if (!res.has_value()) {
      co_return foundation::unexpected(res.error());
    }
    const SettingString* ptr = res.value().get_if<SettingString>();
    if (ptr == nullptr) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::WrongObjectType});
    }
    co_return *ptr;
  }

  // --- Atomic single-key & transactional multi-key writers ---

  [[nodiscard]] foundation::Expected<std::uint64_t> set_batch(
      const SettingsMutationBatch& batch) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<std::uint64_t>> async_set_batch(
      SettingsMutationBatch batch, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (batch.empty()) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    ipc::InlineMessageWriter<3584U> req{};
    const foundation::Status enc_st = batch.encode(req);
    if (!enc_st.is_ok()) {
      co_return foundation::unexpected(enc_st);
    }

    ipc::InlineMessageReceiveBuffer<64U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    const foundation::Status call_st =
        co_await rpc_.async_call(kMethodSetBatch, req, rep, deadline, executor);
    if (!call_st.is_ok()) {
      co_return foundation::unexpected(call_st);
    }
    const auto rev = rep.read_u64();
    if (!rev.has_value()) {
      co_return foundation::unexpected(rev.error());
    }
    co_return rev.value();
  }

  [[nodiscard]] foundation::Status set_bool(std::string_view key_path,
                                            bool flag_val) const noexcept {
    SettingsMutationBatch single{};
    const foundation::Status st = single.set_bool(key_path, flag_val);
    if (!st.is_ok()) {
      return st;
    }
    const auto rev = set_batch(single);
    return rev.has_value() ? foundation::Status::ok() : rev.error();
  }

  [[nodiscard]] coroutines::Task<foundation::Status> async_set_bool(
      std::string_view key_path, bool flag_val, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    SettingsMutationBatch single{};
    const foundation::Status st = single.set_bool(key_path, flag_val);
    if (!st.is_ok()) {
      co_return st;
    }
    const auto rev = co_await async_set_batch(std::move(single), executor, deadline);
    co_return rev.has_value() ? foundation::Status::ok() : rev.error();
  }

  [[nodiscard]] foundation::Status set_int(std::string_view key_path,
                                           std::int64_t int_val) const noexcept {
    SettingsMutationBatch single{};
    const foundation::Status st = single.set_int(key_path, int_val);
    if (!st.is_ok()) {
      return st;
    }
    const auto rev = set_batch(single);
    return rev.has_value() ? foundation::Status::ok() : rev.error();
  }

  [[nodiscard]] coroutines::Task<foundation::Status> async_set_int(
      std::string_view key_path, std::int64_t int_val,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    SettingsMutationBatch single{};
    const foundation::Status st = single.set_int(key_path, int_val);
    if (!st.is_ok()) {
      co_return st;
    }
    const auto rev = co_await async_set_batch(std::move(single), executor, deadline);
    co_return rev.has_value() ? foundation::Status::ok() : rev.error();
  }

  [[nodiscard]] foundation::Status set_string(std::string_view key_path,
                                              std::string_view utf8_val) const noexcept {
    SettingsMutationBatch single{};
    const foundation::Status st = single.set_string(key_path, utf8_val);
    if (!st.is_ok()) {
      return st;
    }
    const auto rev = set_batch(single);
    return rev.has_value() ? foundation::Status::ok() : rev.error();
  }

  [[nodiscard]] coroutines::Task<foundation::Status> async_set_string(
      std::string_view key_path, std::string_view utf8_val,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    SettingsMutationBatch single{};
    const foundation::Status st = single.set_string(key_path, utf8_val);
    if (!st.is_ok()) {
      co_return st;
    }
    const auto rev = co_await async_set_batch(std::move(single), executor, deadline);
    co_return rev.has_value() ? foundation::Status::ok() : rev.error();
  }

  // Subscribes to live configuration updates matching `key_prefix` (empty = watch all visible).
  [[nodiscard]] foundation::Expected<SettingsPrefixWatcher> watch_prefix(
      std::string_view key_prefix) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<SettingsPrefixWatcher>> async_watch_prefix(
      std::string_view key_prefix, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_valid_setting_prefix(key_prefix)) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    ipc::InlineMessageWriter<96U> req{};
    (void)req.write_string(key_prefix);

    ipc::InlineMessageReceiveBuffer<64U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    const foundation::Status call_st =
        co_await rpc_.async_call(kMethodWatchPrefix, req, rep, deadline, executor);
    if (!call_st.is_ok()) {
      co_return foundation::unexpected(call_st);
    }
    const auto slot_idx = rep.read_u16();
    if (!slot_idx.has_value()) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    auto ch_handle = rep.take_handle(slot_idx.value(), system::ObjectKind::Channel);
    if (!ch_handle.has_value()) {
      co_return foundation::unexpected(ch_handle.error());
    }
    co_return SettingsPrefixWatcher{ipc::Channel::adopt(std::move(ch_handle).value()), key_prefix};
  }

 private:
  ipc::RpcClient rpc_{};
};

static_assert(is_valid_setting_key("ui.theme.active_variant"));
static_assert(is_valid_setting_key("radio/lora/region"));
static_assert(!is_valid_setting_key(".leading.dot"));

}  // namespace gbx::api::application
