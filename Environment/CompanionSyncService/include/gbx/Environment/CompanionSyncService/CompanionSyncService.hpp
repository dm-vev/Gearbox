/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   CompanionSyncService.hpp
 *
 * World1 companion bridge sync daemon orchestrating delta cursors, offline
 * outbox queuing, encrypted backups, and burst-window transport leases.
 *
 * Invariants:
 *   - Uses Layer 2 Api/ and Libraries/{Foundation,Coroutines} only.
 *   - Bounded retry queues and atomic checkpointed cursor persistence.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Companion/AiClient.hpp"
#include "gbx/Api/Companion/BridgeEndpointConfig.hpp"
#include "gbx/Api/Companion/BridgeFrameHeader.hpp"
#include "gbx/Api/Companion/BridgeSession.hpp"
#include "gbx/Api/Companion/EncryptedBackupClient.hpp"
#include "gbx/Api/Companion/MailClient.hpp"
#include "gbx/Api/Companion/OfflineOutboxQueue.hpp"
#include "gbx/Api/Companion/OfflineOutboxRecord.hpp"
#include "gbx/Api/Companion/RssClient.hpp"
#include "gbx/Api/Companion/SyncDeltaCursor.hpp"
#include "gbx/Api/Companion/TelegramClient.hpp"
#include "gbx/Api/Ipc/EventBusClient.hpp"
#include "gbx/Api/Ipc/RpcServer.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/Networking/WifiBurstLease.hpp"
#include "gbx/Api/Power/CommunicationProfile.hpp"
#include "gbx/Api/Power/DockStateObserver.hpp"
#include "gbx/Api/Storage/AtomicFileCommitter.hpp"
#include "gbx/Api/Storage/Directory.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/EventLoop.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::environment::companion_sync_service {

enum class SyncTriggerKind : std::uint8_t {
  ManualUserRefresh = 0U,
  ScheduledPeriodicWindow = 1U,
  DeskDockWallPowerAttached = 2U,
  OutboxHighWatermark = 3U,
};

enum class SyncDaemonState : std::uint8_t {
  IdleRadioOff = 0U,
  AcquiringWifiBurst = 1U,
  DrainingOfflineOutbox = 2U,
  PullingDomainDeltas = 3U,
  RunningEncryptedBackup = 4U,
  BlockedByProfile = 5U,
};

struct SyncCycleReport {
  std::uint64_t cycle_sequence{0ULL};
  SyncTriggerKind trigger{SyncTriggerKind::ScheduledPeriodicWindow};
  std::uint32_t outbox_items_delivered{0U};
  std::uint32_t outbox_items_failed_retryable{0U};
  std::uint32_t telegram_deltas_applied{0U};
  std::uint32_t mail_deltas_applied{0U};
  std::uint32_t rss_deltas_applied{0U};
  std::uint32_t pim_deltas_applied{0U};
  bool backup_snapshot_completed{false};
  api::companion::BackupSnapshotId latest_backup_id{};
  foundation::Duration burst_duration{};
  api::companion::SyncDeltaCursor committed_cursors{};
  foundation::Status final_status{foundation::Status::ok()};
};

// World1 Coalesced Burst Wi-Fi Companion Bridge Synchronization & Incremental Encrypted Backup
// daemon hosting the companion IPC endpoints (`gbx.companion.sync_daemon`,
// `gbx.companion.telegram`, `gbx.companion.mail`, `gbx.companion.rss`,
// `gbx.companion.ai_assistant`, `gbx.companion.backup`, `gbx.companion.encrypted_backup`):
//   - Orchestrates time-bounded `BridgeSession` bursts to the user's self-hosted `gearbox-bridge`
//     (mTLS / SPKI-pinned) so Telegram, Email, RSS, offline AI prompts, and incremental backups
//     share ONE 2.4 GHz Wi-Fi wakeup window before powering the radio back down to 0 mA
//   - Respects Nokia `CommunicationProfile` rules (`Airplane` vetoes all bursts; `Eco` vetoes
//     background scheduled bursts while permitting explicit user-initiated `ManualUserRefresh`)
//   - Streams `/sd/sys/outbox/<uuid>.obx` + `.dat` payloads with bounded stack frames (< 2 KB),
//     awaits explicit `OutboxAck` frames before deleting items, and advances `SyncDeltaCursor`
//     watermarks strictly as delta frames are received and committed durably to `/sd`
class CompanionSyncService {
 public:
  static constexpr std::size_t kMaxOutboxBatchPerBurst = 32U;
  static constexpr std::size_t kOutboxStreamWindowRecords = 4U;
  static constexpr std::size_t kFrameScratchBytes = 512U;
  static constexpr std::size_t kMaxDeltaFramesPerDomain = 64U;
  static constexpr std::string_view kServiceName =
      api::companion::OfflineOutboxQueue::kSyncDaemonServiceName;
  static constexpr std::string_view kTelegramServiceName =
      api::companion::TelegramClient::kServiceName;
  static constexpr std::string_view kMailServiceName = api::companion::MailClient::kServiceName;
  static constexpr std::string_view kRssServiceName = api::companion::RssClient::kServiceName;
  static constexpr std::string_view kAiAssistantServiceName =
      api::companion::AiClient::kServiceName;
  static constexpr std::string_view kBackupServiceName =
      api::companion::EncryptedBackupClient::kServiceName;
  static constexpr std::string_view kBackupEndpointAlias = "gbx.companion.backup";
  static constexpr std::string_view kDefaultDeltaCacheRoot = "/sd/sys/cache";

  static constexpr std::array<std::string_view, 7U> kHostedServiceEndpoints = {
      kServiceName,
      kTelegramServiceName,
      kMailServiceName,
      kRssServiceName,
      kAiAssistantServiceName,
      kBackupServiceName,
      kBackupEndpointAlias,
  };

  CompanionSyncService() noexcept : event_loop_(frame_pool_) {}

  CompanionSyncService(const CompanionSyncService&) = delete;
  CompanionSyncService& operator=(const CompanionSyncService&) = delete;
  ~CompanionSyncService() noexcept = default;

  [[nodiscard]] api::system::EventLoop& event_loop() noexcept { return event_loop_; }
  [[nodiscard]] SyncDaemonState state() const noexcept { return state_; }
  [[nodiscard]] const api::companion::SyncDeltaCursor& local_cursors() const noexcept {
    return cursors_;
  }
  [[nodiscard]] const SyncCycleReport& last_cycle_report() const noexcept { return last_report_; }
  [[nodiscard]] bool has_bridge_endpoint() const noexcept { return endpoint_configured_; }

  // Registers all hosted companion IPC domain endpoints (`sync_daemon`, `telegram`, `mail`,
  // `rss`, `ai_assistant`, `encrypted_backup`, `backup`) in `ServiceDirectory`.
  [[nodiscard]] foundation::Status register_hosted_ipc_endpoints(
      api::ipc::ServiceDirectory& directory,
      api::system::BorrowedHandle server_endpoint_handle,
      api::ipc::ServiceVersion version = api::ipc::ServiceVersion{1U, 0U}) noexcept {
    if (!directory.is_connected() || !server_endpoint_handle.is_valid()) {
      return foundation::StatusCode::InvalidHandle;
    }
    for (std::size_t idx = 0U; idx < kHostedServiceEndpoints.size(); ++idx) {
      const api::ipc::ServiceRegistrationConfig reg_cfg{kHostedServiceEndpoints[idx], {}, version};
      auto lease = directory.register_service(reg_cfg, server_endpoint_handle);
      if (!lease.has_value()) {
        unregister_hosted_ipc_endpoints();
        return lease.error();
      }
      hosted_service_leases_[idx] = std::move(lease.value());
    }
    return foundation::Status::ok();
  }

  void unregister_hosted_ipc_endpoints() noexcept {
    for (auto& lease : hosted_service_leases_) {
      (void)lease.unregister();
    }
  }

  [[nodiscard]] bool is_hosted_endpoint_active(std::string_view endpoint_name) const noexcept {
    for (std::size_t idx = 0U; idx < kHostedServiceEndpoints.size(); ++idx) {
      if (kHostedServiceEndpoints[idx] == endpoint_name) {
        return hosted_service_leases_[idx].is_active();
      }
    }
    return false;
  }

  [[nodiscard]] foundation::Status configure_bridge_endpoint(
      const api::companion::BridgeEndpointConfig& endpoint_cfg) noexcept {
    const foundation::Status st = endpoint_cfg.validate();
    if (!st.is_ok()) {
      return st;
    }
    endpoint_config_ = endpoint_cfg;
    endpoint_configured_ = true;
    return foundation::Status::ok();
  }

  void set_outbox_directory(const api::storage::Path& custom_outbox_dir) noexcept {
    outbox_ = api::companion::OfflineOutboxQueue{custom_outbox_dir};
  }

  void set_cursor_file_path(std::string_view sd_cursor_path) noexcept {
    (void)cursor_sd_path_.assign(sd_cursor_path);
  }

  [[nodiscard]] foundation::Status load_persisted_cursors_from_sd() noexcept {
    const std::string_view path_sv =
        !cursor_sd_path_.empty() ? cursor_sd_path_.view()
                                 : api::companion::SyncDeltaCursor::kDefaultSdCursorPath;
    auto loaded = api::companion::SyncDeltaCursor::load_or_default_from_sd(path_sv);
    if (!loaded.has_value()) {
      return loaded.error();
    }
    cursors_ = loaded.value();
    return foundation::Status::ok();
  }

  void update_power_context(api::power::CommunicationProfile active_profile,
                            api::power::DockPosture dock_posture) noexcept {
    active_profile_ = active_profile;
    dock_posture_ = dock_posture;
    if (active_profile_ == api::power::CommunicationProfile::Airplane) {
      state_ = SyncDaemonState::BlockedByProfile;
    } else if (state_ == SyncDaemonState::BlockedByProfile) {
      state_ = SyncDaemonState::IdleRadioOff;
    }
  }

  // Evaluates whether a burst Wi-Fi sync of `trigger` is permitted under the active Nokia profile.
  [[nodiscard]] foundation::Status check_burst_eligibility(
      SyncTriggerKind trigger) const noexcept {
    if (!endpoint_configured_) {
      return foundation::StatusCode::InvalidState;
    }
    if (active_profile_ == api::power::CommunicationProfile::Airplane) {
      return foundation::StatusCode::DeviceOffline;
    }
    if (active_profile_ == api::power::CommunicationProfile::Eco &&
        trigger != SyncTriggerKind::ManualUserRefresh &&
        dock_posture_ == api::power::DockPosture::HandheldBattery) {
      return foundation::StatusCode::DeviceOffline;
    }
    return foundation::Status::ok();
  }

  // Computes exponential retry backoff delay (`5s, 10s, 20s, 40s ... capped at 900s`) for a
  // transiently failed `OfflineOutboxRecord`.
  [[nodiscard]] static constexpr foundation::Duration compute_outbox_retry_backoff(
      std::uint16_t retry_count) noexcept {
    const std::uint32_t shift = (retry_count < 8U) ? retry_count : 8U;
    const std::uint64_t raw_sec = 5ULL << shift;
    const std::uint64_t clamped_sec = (raw_sec > 900ULL) ? 900ULL : raw_sec;
    return foundation::Duration::from_seconds(static_cast<std::int64_t>(clamped_sec));
  }

  // Advances a domain watermark monotonically and persists `/sd/sys/sync_cursors.bin` atomically.
  [[nodiscard]] foundation::Status commit_domain_watermark(
      api::companion::SyncWatermarkDomain domain,
      std::uint64_t new_watermark,
      bool persist_immediately_to_sd = true) noexcept {
    const foundation::Status adv_st = cursors_.advance_monotonic(domain, new_watermark);
    if (!adv_st.is_ok()) {
      return adv_st;
    }
    if (!persist_immediately_to_sd) {
      return foundation::Status::ok();
    }
    const std::string_view path_sv =
        !cursor_sd_path_.empty() ? cursor_sd_path_.view()
                                 : api::companion::SyncDeltaCursor::kDefaultSdCursorPath;
    return cursors_.save_atomic_to_sd(path_sv);
  }

  // Records receipt of an `OutboxAck` or transient transport failure on `outbox_`.
  [[nodiscard]] foundation::Status record_outbox_delivery_outcome(
      api::companion::OutboxItemId item_id, bool delivered_ok) noexcept {
    if (delivered_ok) {
      const foundation::Status st =
          outbox_.update_state(item_id, api::companion::OutboxState::Delivered, false);
      if (!st.is_ok()) {
        return st;
      }
      return outbox_.remove_completed(item_id);
    }
    return outbox_.update_state(item_id, api::companion::OutboxState::PendingOnSd, true);
  }

  // Returns true if `record` is eligible to attempt delivery at `now_utc` after honoring
  // `compute_outbox_retry_backoff(record.retry_count)`.
  [[nodiscard]] static bool is_outbox_retry_due(
      const api::companion::OfflineOutboxRecord& record,
      api::system::UtcTimestamp now_utc) noexcept {
    if (!record.can_attempt_sync()) {
      return false;
    }
    if (record.retry_count == 0U || record.last_attempt_utc.unix_seconds <= 0) {
      return true;
    }
    const foundation::Duration backoff = compute_outbox_retry_backoff(record.retry_count);
    const std::int64_t next_allowed_sec =
        record.last_attempt_utc.unix_seconds + (backoff.milliseconds() / 1000LL);
    return now_utc.unix_seconds >= next_allowed_sec;
  }

  // Executes one complete coalesced Wi-Fi burst synchronization cycle with `gearbox-bridge`:
  //   1. Checks Nokia profile eligibility
  //   2. Connects authenticated `BridgeSession` (waking 2.4 GHz Wi-Fi via RAII burst)
  //   3. Streams pending `/sd/sys/outbox` `.obx` + `.dat` payloads using bounded member scratch
  //      (< 2 KB stack) and awaits explicit `OutboxAck` frames before deleting each item
  //   4. Pulls real domain delta frames and advances `SyncDeltaCursor` watermarks strictly as
  //      deltas are received, verified, and committed durably to `/sd`
  //   5. Executes incremental encrypted backup via `StreamDomain::EncryptedBackup` + `CursorCommitAck`
  //   6. Immediately closes `BridgeSession` to drop Wi-Fi back to `0 mA`
  [[nodiscard]] coroutines::Task<foundation::Expected<SyncCycleReport>>
  async_execute_coalesced_sync_cycle(
      SyncTriggerKind trigger,
      bool include_incremental_backup = false,
      api::companion::BackupDatasetMask backup_datasets =
          api::companion::SnapshotManifest::default_user_datasets()) noexcept {
    const foundation::Status elig_st = check_burst_eligibility(trigger);
    if (!elig_st.is_ok()) {
      co_return foundation::unexpected(elig_st);
    }

    const foundation::MonotonicTime started_at = api::system::SystemClock::now_monotonic();
    const api::system::UtcTimestamp cycle_utc =
        api::system::SystemClock::now_utc().value_or(api::system::UtcTimestamp{});
    SyncCycleReport report{};
    report.cycle_sequence = ++cycle_counter_;
    report.trigger = trigger;

    state_ = SyncDaemonState::AcquiringWifiBurst;
    auto session_res = co_await api::companion::BridgeSession::async_connect_with_wifi_burst(
        endpoint_config_, cursors_, &event_loop_);
    if (!session_res.has_value()) {
      state_ = SyncDaemonState::IdleRadioOff;
      report.final_status = session_res.error();
      last_report_ = report;
      co_return foundation::unexpected(session_res.error());
    }
    api::companion::BridgeSession session = std::move(session_res.value());

    // Step 1: Stream queued offline outbox items + `.dat` payloads using bounded member scratch
    // (no multi-KB stack arrays) and delete ONLY after explicit `FrameOpcode::OutboxAck`.
    state_ = SyncDaemonState::DrainingOfflineOutbox;
    std::size_t attempted_total = 0U;
    auto ctrl_stream = co_await session.async_open_domain_stream(
        api::companion::StreamDomain::Control, 0ULL, &event_loop_);
    if (ctrl_stream.has_value()) {
      while (attempted_total < kMaxOutboxBatchPerBurst) {
        const auto listed = outbox_.list_pending(outbox_window_scratch_);
        if (!listed.has_value() || listed.value() == 0U) {
          break;
        }
        bool made_progress = false;
        for (std::size_t i = 0U; i < listed.value() && attempted_total < kMaxOutboxBatchPerBurst;
             ++i) {
          const api::companion::OfflineOutboxRecord& rec = outbox_window_scratch_[i];
          if (!is_outbox_retry_due(rec, cycle_utc)) {
            continue;
          }
          made_progress = true;
          ++attempted_total;
          const foundation::Status push_st =
              co_await async_push_single_outbox_record(ctrl_stream.value(), rec);
          if (push_st.is_ok()) {
            (void)record_outbox_delivery_outcome(rec.item_id, true);
            ++report.outbox_items_delivered;
          } else {
            (void)record_outbox_delivery_outcome(rec.item_id, false);
            ++report.outbox_items_failed_retryable;
          }
        }
        if (!made_progress) {
          break;
        }
      }
      (void)ctrl_stream.value().close();
    }

    // Step 2: Pull actual domain delta frames and advance/persist `SyncDeltaCursor` ONLY as each
    // delta frame is received, verified, and committed to `/sd`.
    state_ = SyncDaemonState::PullingDomainDeltas;
    const api::companion::SyncDeltaCursor& remote_heads =
        session.capabilities().remote_head_cursors;
    report.telegram_deltas_applied = co_await async_pull_domain_deltas(
        session, api::companion::StreamDomain::Telegram,
        api::companion::SyncWatermarkDomain::Telegram, remote_heads.telegram_cursor, "telegram");
    report.mail_deltas_applied = co_await async_pull_domain_deltas(
        session, api::companion::StreamDomain::Mail, api::companion::SyncWatermarkDomain::Mail,
        remote_heads.mail_cursor, "mail");
    report.rss_deltas_applied = co_await async_pull_domain_deltas(
        session, api::companion::StreamDomain::Rss, api::companion::SyncWatermarkDomain::Rss,
        remote_heads.rss_cursor, "rss");
    report.pim_deltas_applied = co_await async_pull_domain_deltas(
        session, api::companion::StreamDomain::Pim, api::companion::SyncWatermarkDomain::Pim,
        remote_heads.pim_cursor, "pim");

    // Step 3: Run incremental encrypted backup over `StreamDomain::EncryptedBackup` and advance
    // `backup_cursor` strictly upon verified `CursorCommitAck`.
    if (include_incremental_backup && !backup_datasets.empty() &&
        session.capabilities().enabled_features.has(
            api::companion::BridgeFeatureBit::ContentAddressedBackupVault)) {
      state_ = SyncDaemonState::RunningEncryptedBackup;
      const auto committed_snap =
          co_await async_run_encrypted_backup_phase(session, backup_datasets);
      if (committed_snap.has_value()) {
        report.backup_snapshot_completed = true;
        report.latest_backup_id = committed_snap.value();
      }
    }

    // Step 4: Release Wi-Fi burst lease immediately so 2.4 GHz radio returns to 0 mA.
    (void)session.close_and_release_wifi_burst();
    state_ = SyncDaemonState::IdleRadioOff;

    const foundation::MonotonicTime finished_at = api::system::SystemClock::now_monotonic();
    if (finished_at > started_at) {
      report.burst_duration = finished_at - started_at;
    }
    report.committed_cursors = cursors_;
    last_report_ = report;
    co_return report;
  }

  [[nodiscard]] coroutines::Task<foundation::Status> run_service_loop(
      api::ipc::ServiceDirectory& directory,
      api::ipc::EventBusClient& event_bus) noexcept;

 private:
  [[nodiscard]] coroutines::Task<foundation::Status> async_push_single_outbox_record(
      api::companion::BridgeDomainStream& ctrl_stream,
      const api::companion::OfflineOutboxRecord& rec) noexcept {
    (void)outbox_.update_state(rec.item_id, api::companion::OutboxState::Syncing, false);

    // Encode 192-byte fixed outbox metadata header + 8-byte payload length prefix into member
    // scratch and stream the `.dat` payload file from SD in bounded 512-byte frames.
    std::uint64_t payload_total_bytes = 0ULL;
    api::storage::File payload_file{};
    if (!rec.payload_sd_path.empty()) {
      auto opened =
          api::storage::File::open(rec.payload_sd_path, api::storage::OpenOptions::read_only());
      if (!opened.has_value()) {
        co_return opened.error();
      }
      const auto attr = opened.value().attributes();
      if (!attr.has_value()) {
        co_return attr.error();
      }
      payload_total_bytes = attr.value().size_bytes;
      payload_file = std::move(opened.value());
    }

    constexpr std::size_t kPushEnvelopeBytes =
        api::companion::OfflineOutboxRecord::kHeaderWireBytes + 8U;
    static_assert(kPushEnvelopeBytes <= kFrameScratchBytes);
    rec.encode_fixed_header(
        std::span<std::uint8_t, api::companion::OfflineOutboxRecord::kHeaderWireBytes>{
            frame_io_scratch_.data(), api::companion::OfflineOutboxRecord::kHeaderWireBytes});
    foundation::write_little_endian_u64(
        frame_io_scratch_.data() + api::companion::OfflineOutboxRecord::kHeaderWireBytes,
        payload_total_bytes);

    const api::companion::CompressionFlags hdr_flags =
        (payload_total_bytes == 0ULL)
            ? api::companion::CompressionFlags{api::companion::CompressionFlag::FinalRecordBoundary}
            : api::companion::CompressionFlags{};
    const foundation::Status hdr_send_st = co_await ctrl_stream.async_send_frame(
        api::companion::FrameOpcode::OutboxPush,
        std::span<const std::uint8_t>{frame_io_scratch_.data(), kPushEnvelopeBytes}, hdr_flags,
        &event_loop_);
    if (!hdr_send_st.is_ok()) {
      co_return hdr_send_st;
    }

    std::uint64_t streamed = 0ULL;
    while (streamed < payload_total_bytes && payload_file.is_open()) {
      const std::uint64_t remaining = payload_total_bytes - streamed;
      const std::size_t step = (remaining < kFrameScratchBytes)
                                   ? static_cast<std::size_t>(remaining)
                                   : kFrameScratchBytes;
      const auto rd_res =
          payload_file.read(std::span<std::uint8_t>{frame_io_scratch_.data(), step});
      if (!rd_res.has_value()) {
        co_return rd_res.error();
      }
      if (rd_res.value() == 0U) {
        co_return foundation::Status{foundation::StatusCode::InputOutputError};
      }
      streamed += rd_res.value();
      const api::companion::CompressionFlags chunk_flags =
          (streamed >= payload_total_bytes)
              ? api::companion::CompressionFlags{
                    api::companion::CompressionFlag::FinalRecordBoundary}
              : api::companion::CompressionFlags{};
      const foundation::Status chunk_st = co_await ctrl_stream.async_send_frame(
          api::companion::FrameOpcode::DataPayload,
          std::span<const std::uint8_t>{frame_io_scratch_.data(), rd_res.value()}, chunk_flags,
          &event_loop_);
      if (!chunk_st.is_ok()) {
        co_return chunk_st;
      }
    }

    // Await explicit `FrameOpcode::OutboxAck` matching `(item_id.high, item_id.low, ack_status)`.
    const auto ack_res = co_await ctrl_stream.async_receive_frame(frame_io_scratch_, &event_loop_);
    if (!ack_res.has_value()) {
      co_return ack_res.error();
    }
    const api::companion::BridgeFrameHeader& ack_hdr = ack_res.value();
    if (ack_hdr.opcode != api::companion::FrameOpcode::OutboxAck ||
        ack_hdr.payload_length < 17U || ack_hdr.payload_length > frame_io_scratch_.size()) {
      co_return foundation::Status{foundation::StatusCode::MalformedPayload};
    }
    const foundation::Status verify_st = ack_hdr.verify_payload(
        std::span<const std::uint8_t>{frame_io_scratch_.data(), ack_hdr.payload_length});
    if (!verify_st.is_ok()) {
      co_return verify_st;
    }
    const std::uint64_t ack_hi = foundation::read_little_endian_u64(frame_io_scratch_.data() + 0U);
    const std::uint64_t ack_lo = foundation::read_little_endian_u64(frame_io_scratch_.data() + 8U);
    const std::uint8_t ack_code = frame_io_scratch_[16];
    if (ack_hi != rec.item_id.high || ack_lo != rec.item_id.low) {
      co_return foundation::Status{foundation::StatusCode::ProtocolError};
    }
    co_return (ack_code == 0U) ? foundation::Status::ok()
                               : foundation::Status{foundation::StatusCode::Busy};
  }

  [[nodiscard]] coroutines::Task<std::uint32_t> async_pull_domain_deltas(
      api::companion::BridgeSession& session,
      api::companion::StreamDomain stream_domain,
      api::companion::SyncWatermarkDomain cursor_domain,
      std::uint64_t remote_head,
      std::string_view cache_subdir) noexcept {
    const std::uint64_t local_start = cursors_.watermark_for(cursor_domain);
    if (remote_head <= local_start) {
      co_return 0U;
    }
    auto stream_res =
        co_await session.async_open_domain_stream(stream_domain, local_start, &event_loop_);
    if (!stream_res.has_value()) {
      co_return 0U;
    }

    std::uint32_t applied_count = 0U;
    for (std::size_t step = 0U; step < kMaxDeltaFramesPerDomain; ++step) {
      const auto rx =
          co_await stream_res.value().async_receive_frame(frame_io_scratch_, &event_loop_);
      if (!rx.has_value()) {
        break;
      }
      const api::companion::BridgeFrameHeader& hdr = rx.value();
      if (hdr.opcode == api::companion::FrameOpcode::EndOfStream ||
          hdr.opcode == api::companion::FrameOpcode::ResetStream) {
        break;
      }
      if (hdr.opcode != api::companion::FrameOpcode::DataPayload || hdr.payload_length < 8U ||
          hdr.payload_length > frame_io_scratch_.size()) {
        break;
      }
      const auto frame_bytes =
          std::span<const std::uint8_t>{frame_io_scratch_.data(), hdr.payload_length};
      if (!hdr.verify_payload(frame_bytes).is_ok()) {
        break;
      }

      const std::uint64_t delta_watermark =
          foundation::read_little_endian_u64(frame_bytes.data());
      if (delta_watermark <= cursors_.watermark_for(cursor_domain)) {
        continue;
      }

      // Persist received delta payload durably to `/sd/sys/cache/<domain>/delta_<wm>.bin` BEFORE
      // advancing and atomically persisting `sync_cursors.bin`.
      const foundation::Status stage_st = persist_delta_frame_to_sd(
          cache_subdir, delta_watermark, frame_bytes.subspan(8U));
      if (!stage_st.is_ok()) {
        break;
      }
      const foundation::Status commit_st =
          commit_domain_watermark(cursor_domain, delta_watermark, /*persist_immediately_to_sd=*/true);
      if (!commit_st.is_ok()) {
        break;
      }

      std::array<std::uint8_t, 8U> ack_wm{};
      foundation::write_little_endian_u64(ack_wm.data(), delta_watermark);
      (void)co_await stream_res.value().async_send_frame(
          api::companion::FrameOpcode::CursorCommitAck, ack_wm, {}, &event_loop_);
      ++applied_count;
      if (delta_watermark >= remote_head) {
        break;
      }
    }
    (void)stream_res.value().close();
    co_return applied_count;
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<api::companion::BackupSnapshotId>>
  async_run_encrypted_backup_phase(
      api::companion::BridgeSession& session,
      api::companion::BackupDatasetMask backup_datasets) noexcept {
    auto bkp_stream = co_await session.async_open_domain_stream(
        api::companion::StreamDomain::EncryptedBackup, cursors_.backup_cursor, &event_loop_);
    if (!bkp_stream.has_value()) {
      co_return foundation::unexpected(bkp_stream.error());
    }
    std::array<std::uint8_t, 12U> req_payload{};
    foundation::write_little_endian_u64(req_payload.data() + 0U, cursors_.backup_cursor);
    foundation::write_little_endian_u32(req_payload.data() + 8U, backup_datasets.bits());
    const foundation::Status req_st = co_await bkp_stream.value().async_send_frame(
        api::companion::FrameOpcode::DataPayload, req_payload,
        api::companion::CompressionFlags{api::companion::CompressionFlag::FinalRecordBoundary},
        &event_loop_);
    if (!req_st.is_ok()) {
      (void)bkp_stream.value().close();
      co_return foundation::unexpected(req_st);
    }

    const auto ack_res =
        co_await bkp_stream.value().async_receive_frame(frame_io_scratch_, &event_loop_);
    (void)bkp_stream.value().close();
    if (!ack_res.has_value()) {
      co_return foundation::unexpected(ack_res.error());
    }
    const api::companion::BridgeFrameHeader& hdr = ack_res.value();
    if (hdr.opcode != api::companion::FrameOpcode::CursorCommitAck || hdr.payload_length < 8U ||
        hdr.payload_length > frame_io_scratch_.size()) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const auto ack_span =
        std::span<const std::uint8_t>{frame_io_scratch_.data(), hdr.payload_length};
    const foundation::Status verify_st = hdr.verify_payload(ack_span);
    if (!verify_st.is_ok()) {
      co_return foundation::unexpected(verify_st);
    }
    const std::uint64_t committed_snapshot = foundation::read_little_endian_u64(ack_span.data());
    if (committed_snapshot <= cursors_.backup_cursor) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::ProtocolError});
    }
    const foundation::Status cursor_st = commit_domain_watermark(
        api::companion::SyncWatermarkDomain::Backup, committed_snapshot, true);
    if (!cursor_st.is_ok()) {
      co_return foundation::unexpected(cursor_st);
    }
    co_return api::companion::BackupSnapshotId{committed_snapshot};
  }

  [[nodiscard]] static foundation::Status persist_delta_frame_to_sd(
      std::string_view cache_subdir,
      std::uint64_t watermark,
      std::span<const std::uint8_t> delta_payload) noexcept {
    foundation::StaticString<95U> dir_str{};
    if (!dir_str.assign(kDefaultDeltaCacheRoot) || !dir_str.append_char('/') ||
        !dir_str.append(cache_subdir)) {
      return foundation::StatusCode::PathTooLong;
    }
    const auto dir_path = api::storage::Path::parse_normalized(dir_str.view());
    if (!dir_path.has_value()) {
      return dir_path.error();
    }
    const foundation::Status mkdir_st =
        api::storage::Directory::create_directories_recursive(dir_path.value());
    if (!mkdir_st.is_ok()) {
      return mkdir_st;
    }
    foundation::StaticString<47U> fname{};
    (void)fname.assign("delta_");
    (void)fname.append_unsigned(watermark);
    (void)fname.append(".bin");
    const auto file_path = dir_path.value().join_single_component(fname.view());
    if (!file_path.has_value()) {
      return file_path.error();
    }
    return api::storage::AtomicFileCommitter::replace_all_bytes(file_path.value(), delta_payload);
  }

  coroutines::CoroutineFramePool<128U, 32U, 256U, 16U, 512U, 8U> frame_pool_{};
  api::system::EventLoop event_loop_;

  std::array<api::ipc::ServiceRegistrationLease, kHostedServiceEndpoints.size()>
      hosted_service_leases_{};

  SyncDaemonState state_{SyncDaemonState::IdleRadioOff};
  api::power::CommunicationProfile active_profile_{api::power::CommunicationProfile::Normal};
  api::power::DockPosture dock_posture_{api::power::DockPosture::HandheldBattery};

  bool endpoint_configured_{false};
  api::companion::BridgeEndpointConfig endpoint_config_{};
  api::companion::OfflineOutboxQueue outbox_{};
  api::companion::SyncDeltaCursor cursors_{};
  foundation::StaticString<127U> cursor_sd_path_{};

  std::array<api::companion::OfflineOutboxRecord, kOutboxStreamWindowRecords>
      outbox_window_scratch_{};
  std::array<std::uint8_t, kFrameScratchBytes> frame_io_scratch_{};

  std::uint64_t cycle_counter_{0ULL};
  SyncCycleReport last_report_{};
};

}  // namespace gbx::environment::companion_sync_service
