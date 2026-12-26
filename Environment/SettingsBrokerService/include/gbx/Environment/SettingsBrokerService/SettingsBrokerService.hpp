/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   SettingsBrokerService.hpp
 *
 * World1 settings broker daemon mediating journaled system-flash and
 * per-profile SD key-value configuration stores with capability checks.
 *
 * Invariants:
 *   - Uses Layer 2 Api/ and Libraries/{Foundation,Coroutines} only.
 *   - Writes commit atomically through JournaledKeyValueStore.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Application/PackageManifest.hpp"
#include "gbx/Api/Application/ServiceCapability.hpp"
#include "gbx/Api/Application/SettingsClient.hpp"
#include "gbx/Api/Ipc/Channel.hpp"
#include "gbx/Api/Ipc/EventBusClient.hpp"
#include "gbx/Api/Ipc/RpcServer.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/Storage/JournaledKeyValueStore.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/EventLoop.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::settings_broker_service {

enum class SettingsBackingTier : std::uint8_t {
  SystemFlashConfig = 0U,   // `/flash/config/settings.gbkv` (boot, radio region, UI theme/locale)
  ActiveUserProfileSd = 1U  // `/sd/sys/profile_settings.gbkv` (apps.<app_id>.* & per-profile prefs)
};

struct PrefixWatchSubscriptionSlot {
  bool occupied{false};
  std::uint64_t watcher_id{0ULL};
  api::system::ProcessId subscriber_pid{};
  foundation::StaticString<31U> subscriber_app_id{};
  api::application::SettingKey key_prefix{};
  api::ipc::Channel notification_stream{};
};

// World1 Transactional Journaled Key-Value Settings Broker & Live Prefix-Watch Notification
// daemon (`gbx.app.settings`):
//   - Wraps crash-safe IEEE CRC32 `JournaledKeyValueStore` backends for `/flash/config` system
//     keys and active user-profile `/sd` settings
//   - Enforces strict capability isolation: writes to system namespaces (`ui.*`, `radio.*`,
//     `power.*`, `security.*`) require `ServiceCapability::SettingsWrite`, whereas unprivileged
//     `.gbx` applications are sandboxed strictly to their own `apps.<caller_app_id>.*` subtree
//   - Commits `SettingsMutationBatch` updates with monotonic 64-bit revision numbers and fans out
//     live `SettingChangeEvent` deltas to matching prefix watchers
class SettingsBrokerService {
 public:
  static constexpr std::size_t kMaxSystemKeys = 128U;
  static constexpr std::size_t kMaxProfileKeys = 256U;
  static constexpr std::size_t kMaxKeyBytes = 63U;
  static constexpr std::size_t kMaxEncodedValueBytes = 160U;
  static constexpr std::size_t kMaxPrefixWatchers = 24U;
  static constexpr std::string_view kServiceName = api::application::kSettingsServiceName;

  using SystemKvStore =
      api::storage::JournaledKeyValueStore<kMaxSystemKeys, kMaxKeyBytes, kMaxEncodedValueBytes>;
  using ProfileKvStore =
      api::storage::JournaledKeyValueStore<kMaxProfileKeys, kMaxKeyBytes, kMaxEncodedValueBytes>;

  SettingsBrokerService() noexcept : event_loop_(frame_pool_) {}

  SettingsBrokerService(const SettingsBrokerService&) = delete;
  SettingsBrokerService& operator=(const SettingsBrokerService&) = delete;
  ~SettingsBrokerService() noexcept = default;

  [[nodiscard]] api::system::EventLoop& event_loop() noexcept { return event_loop_; }
  [[nodiscard]] std::uint64_t current_revision() const noexcept { return commit_revision_; }
  [[nodiscard]] bool is_system_store_open() const noexcept { return system_store_.is_open(); }
  [[nodiscard]] bool is_profile_store_open() const noexcept { return profile_store_.is_open(); }

  [[nodiscard]] foundation::Status open_stores(
      const api::storage::Path& system_flash_journal_path,
      const foundation::Optional<api::storage::Path>& profile_sd_journal_path =
          foundation::kNullOpt) noexcept {
    api::storage::JournalStoreOptions sys_opts{};
    sys_opts.sync_on_every_mutation = true;
    const foundation::Status sys_st =
        system_store_.open_in_place(system_flash_journal_path, sys_opts);
    if (!sys_st.is_ok()) {
      return sys_st;
    }
    if (profile_sd_journal_path.has_value()) {
      return bind_profile_sd_store(profile_sd_journal_path.value());
    }
    return foundation::Status::ok();
  }

  // Rebinds (or detaches on SD hot-unmount / Decoy domain switch) the `/sd` profile store.
  [[nodiscard]] foundation::Status bind_profile_sd_store(
      const api::storage::Path& profile_sd_journal_path) noexcept {
    api::storage::JournalStoreOptions prof_opts{};
    prof_opts.sync_on_every_mutation = false;
    const foundation::Status st =
        profile_store_.open_in_place(profile_sd_journal_path, prof_opts);
    if (st.is_ok()) {
      last_profile_sd_path_ = profile_sd_journal_path;
      has_last_profile_sd_path_ = true;
    }
    return st;
  }

  // Flushes, unlocks, and closes the `/sd` profile journal so microSD can be safely ejected or
  // the active security domain switched without holding open file descriptors.
  [[nodiscard]] foundation::Status detach_profile_sd_store() noexcept {
    if (!profile_store_.is_open()) {
      return foundation::Status::ok();
    }
    const foundation::Status sync_st = profile_store_.sync();
    const foundation::Status close_st = profile_store_.close();
    return close_st.is_ok() ? sync_st : close_st;
  }

  // Reopens the `/sd` profile store after microSD remount or profile activation.
  [[nodiscard]] foundation::Status reattach_profile_sd_store(
      const api::storage::Path& profile_sd_journal_path) noexcept {
    return bind_profile_sd_store(profile_sd_journal_path);
  }

  [[nodiscard]] foundation::Status reattach_profile_sd_store() noexcept {
    if (!has_last_profile_sd_path_) {
      return foundation::StatusCode::InvalidState;
    }
    return bind_profile_sd_store(last_profile_sd_path_);
  }

  // Classifies whether a hierarchical key (`"apps.gbx.telegram.font_scale"` vs `"radio.lora.region"`)
  // belongs to the `/flash/config` system store or the `/sd` profile store.
  [[nodiscard]] static constexpr SettingsBackingTier classify_key_tier(
      std::string_view key_path) noexcept {
    if (key_path.starts_with("apps.") || key_path.starts_with("apps/") ||
        key_path.starts_with("profile.") || key_path.starts_with("profile/")) {
      return SettingsBackingTier::ActiveUserProfileSd;
    }
    return SettingsBackingTier::SystemFlashConfig;
  }

  // Verifies whether a caller with `caller_app_id` and `caller_capabilities` may mutate `key_path`.
  [[nodiscard]] static bool authorize_write_access(
      std::string_view caller_app_id,
      api::application::ServiceCapabilityMask caller_capabilities,
      std::string_view key_path) noexcept {
    if (!api::application::is_valid_setting_key(key_path)) {
      return false;
    }
    if (caller_capabilities.has(api::application::ServiceCapability::SettingsWrite)) {
      return true;
    }
    if (!api::application::is_valid_app_identifier(caller_app_id)) {
      return false;
    }
    foundation::StaticString<96U> allowed_dot{};
    if (!allowed_dot.assign("apps.") || !allowed_dot.append(caller_app_id) ||
        !allowed_dot.append_char('.')) {
      return false;
    }
    if (allowed_dot.size() != (5U + caller_app_id.size() + 1U)) {
      return false;
    }
    if (key_path.starts_with(allowed_dot.view()) && key_path.size() > allowed_dot.size()) {
      return true;
    }
    foundation::StaticString<96U> allowed_slash{};
    if (!allowed_slash.assign("apps/") || !allowed_slash.append(caller_app_id) ||
        !allowed_slash.append_char('/')) {
      return false;
    }
    if (allowed_slash.size() != (5U + caller_app_id.size() + 1U)) {
      return false;
    }
    return key_path.starts_with(allowed_slash.view()) && key_path.size() > allowed_slash.size();
  }

  // Reads and decodes a typed `SettingValue` (`bool`, `int64_t`, or `SettingString`).
  [[nodiscard]] foundation::Expected<api::application::SettingValue> read_value(
      std::string_view key_path) const noexcept {
    if (!api::application::is_valid_setting_key(key_path)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    std::array<std::uint8_t, kMaxEncodedValueBytes> raw_buf{};
    const SettingsBackingTier tier = classify_key_tier(key_path);
    foundation::Expected<std::size_t> rd{std::size_t{0U}};
    if (tier == SettingsBackingTier::ActiveUserProfileSd) {
      if (!profile_store_.is_open()) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::DeviceOffline});
      }
      rd = profile_store_.get(key_path, raw_buf);
    } else {
      if (!system_store_.is_open()) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
      }
      rd = system_store_.get(key_path, raw_buf);
    }
    if (!rd.has_value()) {
      return foundation::unexpected(rd.error());
    }
    return decode_setting_value(std::span<const std::uint8_t>{raw_buf.data(), rd.value()});
  }

  // Validates authorization and key syntax across the entire batch upfront before applying
  // mutations, advancing the monotonic revision counter, and collecting emitted change events.
  [[nodiscard]] foundation::Expected<std::uint64_t> apply_mutation_batch(
      std::string_view caller_app_id,
      api::application::ServiceCapabilityMask caller_capabilities,
      const api::application::SettingsMutationBatch& batch,
      std::span<api::application::SettingChangeEvent> out_emitted_events = {},
      std::size_t* out_event_count = nullptr) noexcept {
    if (out_event_count != nullptr) {
      *out_event_count = 0U;
    }
    if (batch.empty()) {
      return commit_revision_;
    }

    // Pass 1: Pre-validate all keys, permissions, and backing store availability before mutating.
    for (const api::application::SettingsMutationEntry& entry : batch.entries()) {
      const std::string_view k = entry.key.view();
      if (!authorize_write_access(caller_app_id, caller_capabilities, k)) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::AccessDenied});
      }
      const SettingsBackingTier tier = classify_key_tier(k);
      if (tier == SettingsBackingTier::ActiveUserProfileSd && !profile_store_.is_open()) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::DeviceOffline});
      }
      if (tier == SettingsBackingTier::SystemFlashConfig && !system_store_.is_open()) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
      }
    }

    // Pass 2: Snapshot prior values into member rollback scratch and apply all mutations
    // transactionally; roll back in reverse order on any partial mid-batch failure.
    const std::uint64_t next_rev = commit_revision_ + 1ULL;
    std::size_t applied_count = 0U;
    std::size_t emitted = 0U;
    std::array<std::uint8_t, kMaxEncodedValueBytes> wire_val{};

    auto rollback_applied = [this](std::size_t count) noexcept {
      for (std::size_t rev_idx = count; rev_idx > 0U; --rev_idx) {
        const RollbackSnapshot& snap = rollback_scratch_[rev_idx - 1U];
        const std::string_view key_sv = snap.key.view();
        if (snap.existed_before) {
          const auto orig =
              std::span<const std::uint8_t>{snap.prior_raw_value.data(), snap.prior_length};
          if (snap.tier == SettingsBackingTier::ActiveUserProfileSd) {
            (void)profile_store_.put(key_sv, orig);
          } else {
            (void)system_store_.put(key_sv, orig);
          }
        } else {
          if (snap.tier == SettingsBackingTier::ActiveUserProfileSd) {
            (void)profile_store_.remove(key_sv);
          } else {
            (void)system_store_.remove(key_sv);
          }
        }
      }
      if (profile_store_.is_open()) {
        (void)profile_store_.sync();
      }
    };

    for (const api::application::SettingsMutationEntry& entry : batch.entries()) {
      const std::string_view k = entry.key.view();
      const SettingsBackingTier tier = classify_key_tier(k);

      RollbackSnapshot& snap = rollback_scratch_[applied_count];
      snap.key = entry.key;
      snap.tier = tier;
      snap.existed_before = false;
      snap.prior_length = 0U;

      const auto prior_res = (tier == SettingsBackingTier::ActiveUserProfileSd)
                                 ? profile_store_.get(k, snap.prior_raw_value)
                                 : system_store_.get(k, snap.prior_raw_value);
      if (prior_res.has_value()) {
        snap.existed_before = true;
        snap.prior_length = prior_res.value();
      } else if (prior_res.error().code() != foundation::StatusCode::NotFound) {
        rollback_applied(applied_count);
        return foundation::unexpected(prior_res.error());
      }

      if (entry.operation == api::application::SettingsMutationOp::Erase) {
        const foundation::Status rm_st = (tier == SettingsBackingTier::ActiveUserProfileSd)
                                             ? profile_store_.remove(k)
                                             : system_store_.remove(k);
        if (!rm_st.is_ok() && rm_st.code() != foundation::StatusCode::NotFound) {
          rollback_applied(applied_count);
          return foundation::unexpected(rm_st);
        }
      } else {
        const std::size_t encoded_len = encode_setting_value(entry.value, wire_val);
        const auto payload = std::span<const std::uint8_t>{wire_val.data(), encoded_len};
        const foundation::Status put_st = (tier == SettingsBackingTier::ActiveUserProfileSd)
                                              ? profile_store_.put(k, payload)
                                              : system_store_.put(k, payload);
        if (!put_st.is_ok()) {
          rollback_applied(applied_count);
          return foundation::unexpected(put_st);
        }
      }

      ++applied_count;

      api::application::SettingChangeEvent ev{};
      ev.key = entry.key;
      ev.was_erased = (entry.operation == api::application::SettingsMutationOp::Erase);
      ev.updated_value = entry.value;
      ev.commit_revision = next_rev;
      if (emitted < out_emitted_events.size()) {
        out_emitted_events[emitted] = ev;
      }
      ++emitted;
    }

    if (profile_store_.is_open()) {
      const foundation::Status sync_st = profile_store_.sync();
      if (!sync_st.is_ok()) {
        rollback_applied(applied_count);
        return foundation::unexpected(sync_st);
      }
    }
    commit_revision_ = next_rev;
    if (out_event_count != nullptr) {
      *out_event_count = emitted;
    }
    return commit_revision_;
  }

  // --- Live Prefix-Watch Subscription Table ---

  [[nodiscard]] foundation::Expected<std::uint64_t> register_prefix_watcher(
      api::system::ProcessId subscriber_pid,
      std::string_view subscriber_app_id,
      std::string_view watched_prefix,
      api::ipc::Channel server_side_stream = {}) noexcept {
    if (!api::application::is_valid_setting_prefix(watched_prefix)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    for (auto& slot : watchers_) {
      if (!slot.occupied) {
        const std::uint64_t id = next_watcher_id_++;
        slot.occupied = true;
        slot.watcher_id = id;
        slot.subscriber_pid = subscriber_pid;
        (void)slot.subscriber_app_id.assign(subscriber_app_id);
        (void)slot.key_prefix.assign(watched_prefix);
        slot.notification_stream = std::move(server_side_stream);
        return id;
      }
    }
    return foundation::unexpected(foundation::Status{foundation::StatusCode::QuotaExceeded});
  }

  void unregister_watchers_for_process(api::system::ProcessId exited_pid) noexcept {
    for (auto& slot : watchers_) {
      if (slot.occupied && slot.subscriber_pid == exited_pid) {
        (void)slot.notification_stream.release_handle().reset();
        slot = PrefixWatchSubscriptionSlot{};
      }
    }
  }

  // Strict hierarchical segment-boundary prefix matcher so watching `"radio.lora"` matches
  // `"radio.lora"` and `"radio.lora.region"` without falsely matching `"radio.lorawan.region"`.
  [[nodiscard]] static constexpr bool matches_watched_prefix(
      std::string_view watched_prefix, std::string_view changed_key) noexcept {
    if (watched_prefix.empty()) {
      return true;
    }
    if (changed_key == watched_prefix) {
      return true;
    }
    if (!changed_key.starts_with(watched_prefix)) {
      return false;
    }
    const char trailing = watched_prefix.back();
    if (trailing == '.' || trailing == '/') {
      return true;
    }
    const char boundary = changed_key[watched_prefix.size()];
    return boundary == '.' || boundary == '/';
  }

  [[nodiscard]] std::size_t count_matching_watchers(std::string_view changed_key) const noexcept {
    std::size_t matched = 0U;
    for (const auto& slot : watchers_) {
      if (slot.occupied && matches_watched_prefix(slot.key_prefix.view(), changed_key)) {
        ++matched;
      }
    }
    return matched;
  }

  // Collects watcher IDs matching `changed_key` on strict segment boundaries for fan-out delivery.
  std::size_t collect_matching_watcher_ids(std::string_view changed_key,
                                           std::span<std::uint64_t> out_watcher_ids) const noexcept {
    std::size_t written = 0U;
    for (const auto& slot : watchers_) {
      if (slot.occupied && matches_watched_prefix(slot.key_prefix.view(), changed_key)) {
        if (written < out_watcher_ids.size()) {
          out_watcher_ids[written] = slot.watcher_id;
        }
        ++written;
      }
    }
    return written;
  }

  // Wire codec helpers exposed for deterministic ASan/UBSan host unit tests.
  [[nodiscard]] static std::size_t encode_setting_value(
      const api::application::SettingValue& value,
      std::span<std::uint8_t, kMaxEncodedValueBytes> out_bytes) noexcept {
    if (const bool* b = value.get_if<bool>(); b != nullptr) {
      out_bytes[0] = 0U;
      out_bytes[1] = *b ? 1U : 0U;
      return 2U;
    }
    if (const std::int64_t* i = value.get_if<std::int64_t>(); i != nullptr) {
      out_bytes[0] = 1U;
      foundation::write_little_endian_u64(out_bytes.data() + 1U, static_cast<std::uint64_t>(*i));
      return 9U;
    }
    if (const auto* s = value.get_if<api::application::SettingString>(); s != nullptr) {
      out_bytes[0] = 2U;
      const std::size_t len = s->size();
      out_bytes[1] = static_cast<std::uint8_t>(len);
      if (len > 0U) {
        std::memcpy(out_bytes.data() + 2U, s->c_str(), len);
      }
      return 2U + len;
    }
    out_bytes[0] = 0U;
    out_bytes[1] = 0U;
    return 2U;
  }

  [[nodiscard]] static foundation::Expected<api::application::SettingValue> decode_setting_value(
      std::span<const std::uint8_t> raw_bytes) noexcept {
    if (raw_bytes.size() < 2U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const std::uint8_t tag = raw_bytes[0];
    if (tag == 0U) {
      return api::application::SettingValue{raw_bytes[1] != 0U};
    }
    if (tag == 1U) {
      if (raw_bytes.size() != 9U) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
      }
      const auto raw_u64 = foundation::read_little_endian_u64(raw_bytes.data() + 1U);
      return api::application::SettingValue{static_cast<std::int64_t>(raw_u64)};
    }
    if (tag == 2U) {
      const std::size_t str_len = raw_bytes[1];
      if (raw_bytes.size() != (2U + str_len) ||
          str_len > api::application::SettingString::capacity()) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
      }
      api::application::SettingString str{};
      if (str_len > 0U) {
        const std::string_view sv{reinterpret_cast<const char*>(raw_bytes.data() + 2U), str_len};
        (void)str.assign(sv);
      }
      return api::application::SettingValue{str};
    }
    return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
  }

  [[nodiscard]] coroutines::Task<foundation::Status> run_service_loop(
      api::ipc::ServiceDirectory& directory,
      api::ipc::EventBusClient& event_bus) noexcept;

 private:
  struct RollbackSnapshot {
    api::application::SettingKey key{};
    SettingsBackingTier tier{SettingsBackingTier::SystemFlashConfig};
    bool existed_before{false};
    std::size_t prior_length{0U};
    std::array<std::uint8_t, kMaxEncodedValueBytes> prior_raw_value{};
  };

  coroutines::CoroutineFramePool<128U, 32U, 256U, 16U, 512U, 8U> frame_pool_{};
  api::system::EventLoop event_loop_;

  SystemKvStore system_store_{};
  ProfileKvStore profile_store_{};
  api::storage::Path last_profile_sd_path_{};
  bool has_last_profile_sd_path_{false};
  std::uint64_t commit_revision_{1ULL};

  std::array<RollbackSnapshot, api::application::SettingsMutationBatch::kMaxMutations>
      rollback_scratch_{};
  std::array<PrefixWatchSubscriptionSlot, kMaxPrefixWatchers> watchers_{};
  std::uint64_t next_watcher_id_{1ULL};
};

static_assert(SettingsBrokerService::matches_watched_prefix("radio.lora", "radio.lora.region"));
static_assert(!SettingsBrokerService::matches_watched_prefix("radio.lora", "radio.lorawan.region"));
static_assert(SettingsBrokerService::matches_watched_prefix("radio.lora.", "radio.lora.region"));
static_assert(SettingsBrokerService::matches_watched_prefix("", "ui.theme"));

}  // namespace gbx::environment::settings_broker_service
