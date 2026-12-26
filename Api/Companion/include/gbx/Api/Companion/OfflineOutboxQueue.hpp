/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiCompanion
 * File:   OfflineOutboxQueue.hpp
 *
 * Layer 2 companion bridge protocol, sync, mail, RSS, and AI API header for offline outbox queue.
 * Primary types: OutboxQueueCounters, OfflineOutboxQueue, RecordSelection.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Companion/OfflineOutboxRecord.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Storage/AtomicFileCommitter.hpp"
#include "gbx/Api/Storage/Directory.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::companion {

struct OutboxQueueCounters {
  std::uint32_t pending_telegram{0U};
  std::uint32_t pending_mail{0U};
  std::uint32_t pending_ai_prompts{0U};
  std::uint32_t currently_syncing{0U};
  std::uint32_t permanent_errors{0U};

  [[nodiscard]] constexpr std::uint32_t total_pending() const noexcept {
    return pending_telegram + pending_mail + pending_ai_prompts;
  }
};

// Persistent crash-safe microSD outbound action queue (`/sd/sys/outbox/`) enabling full offline
// composition of Telegram replies, Emails, and AI prompts when out of Wi-Fi range, flushing
// automatically in deterministic monotonic FIFO order on the next scheduled or manual Wi-Fi burst.
class OfflineOutboxQueue {
 public:
  static constexpr std::string_view kDefaultOutboxDirectory = "/sd/sys/outbox";
  static constexpr std::string_view kSequenceStateFilename = "outbox_seq.bin";
  static constexpr std::string_view kSyncDaemonServiceName = "gbx.companion.sync_daemon";
  static constexpr std::uint32_t kSequenceMagic = 0x51534247U;  // "GBSQ" little-endian
  static constexpr std::size_t kSequenceWireBytes = 16U;

  OfflineOutboxQueue() noexcept {
    if (const auto p = storage::Path::parse_normalized(kDefaultOutboxDirectory); p.has_value()) {
      outbox_dir_ = p.value();
    }
  }

  explicit OfflineOutboxQueue(const storage::Path& custom_outbox_dir,
                              ipc::RpcClient sync_daemon_rpc = {}) noexcept
      : outbox_dir_(custom_outbox_dir), sync_rpc_(std::move(sync_daemon_rpc)) {}

  OfflineOutboxQueue(const OfflineOutboxQueue&) = delete;
  OfflineOutboxQueue& operator=(const OfflineOutboxQueue&) = delete;

  OfflineOutboxQueue(OfflineOutboxQueue&& other) noexcept
      : outbox_dir_(other.outbox_dir_),
        sync_rpc_(std::move(other.sync_rpc_)),
        sequence_floor_(other.sequence_floor_.load(std::memory_order_relaxed)) {
    other.outbox_dir_.clear();
    other.sequence_floor_.store(0ULL, std::memory_order_relaxed);
  }

  OfflineOutboxQueue& operator=(OfflineOutboxQueue&& other) noexcept {
    if (this != &other) {
      outbox_dir_ = other.outbox_dir_;
      sync_rpc_ = std::move(other.sync_rpc_);
      sequence_floor_.store(other.sequence_floor_.load(std::memory_order_relaxed),
                            std::memory_order_relaxed);
      other.outbox_dir_.clear();
      other.sequence_floor_.store(0ULL, std::memory_order_relaxed);
    }
    return *this;
  }

  ~OfflineOutboxQueue() noexcept = default;

  [[nodiscard]] static foundation::Expected<OfflineOutboxQueue> open_default(
      bool connect_sync_daemon = true,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] const storage::Path& directory_path() const noexcept { return outbox_dir_; }

  // Atomically stages `payload_bytes` + `.obx` v2 metadata envelope (including a crash-safe
  // monotonic FIFO `enqueue_sequence` and optional `diagnostic_note`) onto `/sd/sys/outbox/`
  // so power loss mid-enqueue can never leave an orphaned or out-of-order outbound message.
  [[nodiscard]] foundation::Expected<OfflineOutboxRecord> enqueue_payload(
      OutboxItemId idempotency_id, OutboxDomain domain, std::int64_t target_entity_id,
      std::span<const std::uint8_t> payload_bytes,
      std::string_view diagnostic_note = {}) const noexcept {
    if (idempotency_id.is_nil() || outbox_dir_.empty()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const foundation::Status mkdir_st =
        storage::Directory::create_directories_recursive(outbox_dir_);
    if (!mkdir_st.is_ok()) {
      return foundation::unexpected(mkdir_st);
    }

    const auto seq_res = allocate_next_sequence();
    if (!seq_res.has_value()) {
      return foundation::unexpected(seq_res.error());
    }

    OfflineOutboxRecord rec{};
    rec.item_id = idempotency_id;
    rec.domain = domain;
    rec.state = OutboxState::PendingOnSd;
    rec.enqueue_sequence = seq_res.value();
    rec.target_entity_id = target_entity_id;
    if (const auto now = system::SystemClock::now_utc(); now.has_value()) {
      rec.created_utc = now.value();
    }
    if (!diagnostic_note.empty()) {
      (void)rec.diagnostic_note.assign(diagnostic_note);
    }

    const auto payload_path = payload_path_for(idempotency_id);
    if (!payload_path.has_value()) {
      return foundation::unexpected(payload_path.error());
    }
    if (const auto wr_st =
            storage::AtomicFileCommitter::replace_all_bytes(payload_path.value(), payload_bytes);
        !wr_st.is_ok()) {
      return foundation::unexpected(wr_st);
    }
    rec.payload_sd_path = payload_path.value();

    const auto meta_path = metadata_path_for(idempotency_id);
    if (!meta_path.has_value()) {
      (void)storage::Directory::remove_file(payload_path.value());
      return foundation::unexpected(meta_path.error());
    }
    std::array<std::uint8_t, OfflineOutboxRecord::kHeaderWireBytes> hdr_buf{};
    rec.encode_fixed_header(
        std::span<std::uint8_t, OfflineOutboxRecord::kHeaderWireBytes>{hdr_buf});
    if (const auto meta_st =
            storage::AtomicFileCommitter::replace_all_bytes(meta_path.value(), hdr_buf);
        !meta_st.is_ok()) {
      (void)storage::Directory::remove_file(payload_path.value());
      return foundation::unexpected(meta_st);
    }
    return rec;
  }

  [[nodiscard]] foundation::Expected<OfflineOutboxRecord> inspect_item(
      OutboxItemId item_id) const noexcept {
    const auto meta_path = metadata_path_for(item_id);
    if (!meta_path.has_value()) {
      return foundation::unexpected(meta_path.error());
    }
    return read_record_from_path(meta_path.value());
  }

  // Enumerates pending/retryable `.obx` items stored on `/sd/sys/outbox/`, scanning ALL directory
  // entries and maintaining an in-place top-K sorted window ordered strictly by
  // `(enqueue_sequence, created_utc, item_id)` FIFO order regardless of FAT32 directory slot order.
  [[nodiscard]] foundation::Expected<std::size_t> list_pending(
      std::span<OfflineOutboxRecord> out_records,
      foundation::Optional<OutboxDomain> domain_filter = foundation::kNullOpt) const noexcept {
    return collect_sorted_records(out_records, domain_filter, RecordSelection::NonTerminalOnly);
  }

  // Enumerates `OutboxState::PermanentError` records in deterministic FIFO order for UI inspection,
  // manual retry, or selective purge.
  [[nodiscard]] foundation::Expected<std::size_t> list_permanent_errors(
      std::span<OfflineOutboxRecord> out_records,
      foundation::Optional<OutboxDomain> domain_filter = foundation::kNullOpt) const noexcept {
    return collect_sorted_records(out_records, domain_filter, RecordSelection::PermanentErrorsOnly);
  }

  [[nodiscard]] foundation::Status update_state(
      OutboxItemId item_id, OutboxState new_state, bool increment_retry = false,
      foundation::Optional<std::string_view> diagnostic_note = foundation::kNullOpt)
      const noexcept {
    auto current = inspect_item(item_id);
    if (!current.has_value()) {
      return current.error();
    }
    current.value().state = new_state;
    if (increment_retry) {
      ++current.value().retry_count;
      if (current.value().retry_count >= current.value().max_retries &&
          new_state != OutboxState::Delivered) {
        current.value().state = OutboxState::PermanentError;
      }
    }
    if (diagnostic_note.has_value()) {
      current.value().diagnostic_note.clear();
      (void)current.value().diagnostic_note.assign(diagnostic_note.value());
    }
    if (const auto now = system::SystemClock::now_utc(); now.has_value()) {
      current.value().last_attempt_utc = now.value();
    }
    return write_record_metadata(current.value());
  }

  // Re-arms a `PermanentError` record back into `PendingOnSd` with `extra_retries` additional
  // delivery attempts while preserving its original `enqueue_sequence` and payload file.
  [[nodiscard]] foundation::Status retry_permanent_error(
      OutboxItemId item_id, std::uint16_t extra_retries = 4U) const noexcept {
    if (extra_retries == 0U) {
      return foundation::StatusCode::InvalidArgument;
    }
    auto current = inspect_item(item_id);
    if (!current.has_value()) {
      return current.error();
    }
    if (current.value().state != OutboxState::PermanentError) {
      return foundation::StatusCode::InvalidState;
    }
    current.value().state = OutboxState::PendingOnSd;
    const std::uint32_t target_budget =
        static_cast<std::uint32_t>(current.value().retry_count) +
        static_cast<std::uint32_t>(extra_retries);
    if (target_budget <= 0xFFFFU) {
      if (current.value().max_retries < static_cast<std::uint16_t>(target_budget)) {
        current.value().max_retries = static_cast<std::uint16_t>(target_budget);
      }
    } else {
      current.value().retry_count = 0U;
      current.value().max_retries = extra_retries;
    }
    return write_record_metadata(current.value());
  }

  // Re-arms all `PermanentError` records (optionally filtered by domain) and returns the count.
  [[nodiscard]] foundation::Expected<std::size_t> retry_all_permanent_errors(
      foundation::Optional<OutboxDomain> domain_filter = foundation::kNullOpt,
      std::uint16_t extra_retries = 4U) const noexcept {
    if (extra_retries == 0U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    auto dir = storage::Directory::open(outbox_dir_);
    if (!dir.has_value()) {
      if (dir.error().code() == foundation::StatusCode::NotFound) {
        return std::size_t{0U};
      }
      return foundation::unexpected(dir.error());
    }
    std::size_t retried = 0U;
    for (const storage::DirectoryEntry& entry : dir.value()) {
      if (!entry.is_regular_file() || !entry.name().ends_with(".obx")) {
        continue;
      }
      const auto full = entry.full_path_under(outbox_dir_);
      if (!full.has_value()) {
        continue;
      }
      auto rec = read_record_from_path(full.value());
      if (!rec.has_value() || rec.value().state != OutboxState::PermanentError) {
        continue;
      }
      if (domain_filter.has_value() && rec.value().domain != domain_filter.value()) {
        continue;
      }
      if (retry_permanent_error(rec.value().item_id, extra_retries).is_ok()) {
        ++retried;
      }
    }
    return retried;
  }

  // Permanently deletes a single `OutboxState::PermanentError` record and its `.dat` payload.
  // Rejects active `PendingOnSd` / `Syncing` items with `StatusCode::InvalidState`.
  [[nodiscard]] foundation::Status purge_permanent_error(OutboxItemId item_id) const noexcept {
    const auto current = inspect_item(item_id);
    if (!current.has_value()) {
      return current.error();
    }
    if (current.value().state != OutboxState::PermanentError) {
      return foundation::StatusCode::InvalidState;
    }
    return remove_record_files(item_id);
  }

  // Purges all `OutboxState::PermanentError` records (optionally filtered by domain).
  [[nodiscard]] foundation::Expected<std::size_t> purge_permanent_errors(
      foundation::Optional<OutboxDomain> domain_filter = foundation::kNullOpt) const noexcept {
    auto dir = storage::Directory::open(outbox_dir_);
    if (!dir.has_value()) {
      if (dir.error().code() == foundation::StatusCode::NotFound) {
        return std::size_t{0U};
      }
      return foundation::unexpected(dir.error());
    }
    std::size_t purged = 0U;
    for (const storage::DirectoryEntry& entry : dir.value()) {
      if (!entry.is_regular_file() || !entry.name().ends_with(".obx")) {
        continue;
      }
      const auto full = entry.full_path_under(outbox_dir_);
      if (!full.has_value()) {
        continue;
      }
      const auto rec = read_record_from_path(full.value());
      if (!rec.has_value() || rec.value().state != OutboxState::PermanentError) {
        continue;
      }
      if (domain_filter.has_value() && rec.value().domain != domain_filter.value()) {
        continue;
      }
      if (remove_record_files(rec.value().item_id).is_ok()) {
        ++purged;
      }
    }
    return purged;
  }

  // Cancels an unsent `OutboxState::PendingOnSd` draft before synchronization starts.
  // Fails with `StatusCode::Busy` if the item is currently in flight (`OutboxState::Syncing`).
  [[nodiscard]] foundation::Status cancel_pending(OutboxItemId item_id) const noexcept {
    const auto current = inspect_item(item_id);
    if (!current.has_value()) {
      return current.error();
    }
    if (current.value().state == OutboxState::Syncing) {
      return foundation::StatusCode::Busy;
    }
    if (current.value().state != OutboxState::PendingOnSd) {
      return foundation::StatusCode::InvalidState;
    }
    return remove_record_files(item_id);
  }

  // Atomically replaces the staged `.dat` payload (and optional `diagnostic_note`) of an unsent
  // `OutboxState::PendingOnSd` draft while keeping its original `item_id` and FIFO `enqueue_sequence`.
  [[nodiscard]] foundation::Expected<OfflineOutboxRecord> edit_pending_payload(
      OutboxItemId item_id, std::span<const std::uint8_t> replacement_payload_bytes,
      foundation::Optional<std::string_view> updated_diagnostic_note =
          foundation::kNullOpt) const noexcept {
    auto current = inspect_item(item_id);
    if (!current.has_value()) {
      return foundation::unexpected(current.error());
    }
    if (current.value().state == OutboxState::Syncing) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::Busy});
    }
    if (current.value().state != OutboxState::PendingOnSd) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }

    const auto payload_path = payload_path_for(item_id);
    if (!payload_path.has_value()) {
      return foundation::unexpected(payload_path.error());
    }
    const foundation::Status wr_st = storage::AtomicFileCommitter::replace_all_bytes(
        payload_path.value(), replacement_payload_bytes);
    if (!wr_st.is_ok()) {
      return foundation::unexpected(wr_st);
    }
    current.value().payload_sd_path = payload_path.value();
    if (updated_diagnostic_note.has_value()) {
      current.value().diagnostic_note.clear();
      (void)current.value().diagnostic_note.assign(updated_diagnostic_note.value());
    }
    const foundation::Status meta_st = write_record_metadata(current.value());
    if (!meta_st.is_ok()) {
      return foundation::unexpected(meta_st);
    }
    return current.value();
  }

  [[nodiscard]] foundation::Status remove_completed(OutboxItemId item_id) const noexcept {
    return remove_record_files(item_id);
  }

  [[nodiscard]] foundation::Expected<OutboxQueueCounters> query_counters() const noexcept;

  // Requests an immediate Wi-Fi burst flush of all `PendingOnSd` items via the background SyncService.
  [[nodiscard]] foundation::Expected<std::size_t> flush_now_via_wifi_burst(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Non-blocking WaitSet-backed C++20 coroutine awaiting completion of the SyncService RPC flush
  // over IPC handle readiness without blocking the caller's coroutine executor.
  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_flush_now_via_wifi_burst(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

 private:
  enum class RecordSelection : std::uint8_t {
    NonTerminalOnly = 0,
    PermanentErrorsOnly = 1,
  };

  [[nodiscard]] foundation::Expected<storage::Path> metadata_path_for(
      OutboxItemId item_id) const noexcept {
    OfflineOutboxRecord tmp{};
    tmp.item_id = item_id;
    foundation::StaticString<47> meta_name{};
    (void)meta_name.assign(tmp.filename_stem_hex().view());
    (void)meta_name.append(".obx");
    return outbox_dir_.join_single_component(meta_name.view());
  }

  [[nodiscard]] foundation::Expected<storage::Path> payload_path_for(
      OutboxItemId item_id) const noexcept {
    OfflineOutboxRecord tmp{};
    tmp.item_id = item_id;
    foundation::StaticString<47> payload_name{};
    (void)payload_name.assign(tmp.filename_stem_hex().view());
    (void)payload_name.append(".dat");
    return outbox_dir_.join_single_component(payload_name.view());
  }

  [[nodiscard]] foundation::Status write_record_metadata(
      const OfflineOutboxRecord& rec) const noexcept {
    const auto meta_path = metadata_path_for(rec.item_id);
    if (!meta_path.has_value()) {
      return meta_path.error();
    }
    std::array<std::uint8_t, OfflineOutboxRecord::kHeaderWireBytes> hdr_buf{};
    rec.encode_fixed_header(
        std::span<std::uint8_t, OfflineOutboxRecord::kHeaderWireBytes>{hdr_buf});
    return storage::AtomicFileCommitter::replace_all_bytes(meta_path.value(), hdr_buf);
  }

  [[nodiscard]] foundation::Status remove_record_files(OutboxItemId item_id) const noexcept {
    const auto meta_path = metadata_path_for(item_id);
    if (!meta_path.has_value()) {
      return meta_path.error();
    }
    if (const auto p = payload_path_for(item_id); p.has_value()) {
      (void)storage::Directory::remove_file(p.value());
    }
    return storage::Directory::remove_file(meta_path.value());
  }

  [[nodiscard]] foundation::Expected<OfflineOutboxRecord> read_record_from_path(
      const storage::Path& meta_path) const noexcept {
    const auto file = storage::File::open(meta_path, storage::OpenOptions::read_only());
    if (!file.has_value()) {
      return foundation::unexpected(file.error());
    }
    std::array<std::uint8_t, OfflineOutboxRecord::kHeaderWireBytes> hdr_buf{};
    const auto n = file.value().read(hdr_buf);
    if (!n.has_value()) {
      return foundation::unexpected(n.error());
    }
    auto rec = OfflineOutboxRecord::decode_fixed_header(
        std::span<const std::uint8_t>{hdr_buf.data(), n.value()});
    if (!rec.has_value()) {
      return rec;
    }
    if (const auto p = payload_path_for(rec.value().item_id); p.has_value()) {
      rec.value().payload_sd_path = p.value();
    }
    return rec;
  }

  [[nodiscard]] foundation::Expected<std::size_t> collect_sorted_records(
      std::span<OfflineOutboxRecord> out_records,
      foundation::Optional<OutboxDomain> domain_filter,
      RecordSelection selection) const noexcept {
    auto dir = storage::Directory::open(outbox_dir_);
    if (!dir.has_value()) {
      if (dir.error().code() == foundation::StatusCode::NotFound) {
        return std::size_t{0U};
      }
      return foundation::unexpected(dir.error());
    }
    if (out_records.empty()) {
      return std::size_t{0U};
    }

    std::size_t written = 0U;
    for (const storage::DirectoryEntry& entry : dir.value()) {
      if (!entry.is_regular_file() || !entry.name().ends_with(".obx")) {
        continue;
      }
      const auto full = entry.full_path_under(outbox_dir_);
      if (!full.has_value()) {
        continue;
      }
      auto decoded = read_record_from_path(full.value());
      if (!decoded.has_value()) {
        continue;
      }
      const OfflineOutboxRecord& candidate = decoded.value();
      if (domain_filter.has_value() && candidate.domain != domain_filter.value()) {
        continue;
      }
      if (selection == RecordSelection::NonTerminalOnly && candidate.is_terminal()) {
        continue;
      }
      if (selection == RecordSelection::PermanentErrorsOnly &&
          candidate.state != OutboxState::PermanentError) {
        continue;
      }

      // Bounded top-K FIFO insertion sort over ALL matching `.obx` files on `/sd`.
      if (written < out_records.size()) {
        std::size_t insert_at = written;
        while (insert_at > 0U &&
               candidate.fifo_order_compare(out_records[insert_at - 1U]) < 0) {
          out_records[insert_at] = out_records[insert_at - 1U];
          --insert_at;
        }
        out_records[insert_at] = candidate;
        ++written;
      } else if (candidate.fifo_order_compare(out_records[written - 1U]) < 0) {
        std::size_t insert_at = written - 1U;
        while (insert_at > 0U &&
               candidate.fifo_order_compare(out_records[insert_at - 1U]) < 0) {
          out_records[insert_at] = out_records[insert_at - 1U];
          --insert_at;
        }
        out_records[insert_at] = candidate;
      }
    }
    return written;
  }

  [[nodiscard]] foundation::Expected<std::uint64_t> allocate_next_sequence() const noexcept {
    const auto seq_path = outbox_dir_.join_single_component(kSequenceStateFilename);
    if (!seq_path.has_value()) {
      return foundation::unexpected(seq_path.error());
    }

    std::uint64_t persisted_seq = 0ULL;
    if (const auto seq_file =
            storage::File::open(seq_path.value(), storage::OpenOptions::read_only());
        seq_file.has_value()) {
      std::array<std::uint8_t, kSequenceWireBytes> raw{};
      if (const auto n = seq_file.value().read(raw);
          n.has_value() && n.value() == kSequenceWireBytes) {
        if (foundation::read_little_endian_u32(raw.data()) == kSequenceMagic &&
            foundation::crc32_ieee(raw.data(), 12U) ==
                foundation::read_little_endian_u32(raw.data() + 12U)) {
          persisted_seq = foundation::read_little_endian_u64(raw.data() + 4U);
        }
      }
    } else if (sequence_floor_.load(std::memory_order_acquire) == 0ULL) {
      // Recover maximum existing sequence on SD if `outbox_seq.bin` was missing.
      if (auto dir = storage::Directory::open(outbox_dir_); dir.has_value()) {
        for (const storage::DirectoryEntry& entry : dir.value()) {
          if (!entry.is_regular_file() || !entry.name().ends_with(".obx")) {
            continue;
          }
          if (const auto full = entry.full_path_under(outbox_dir_); full.has_value()) {
            if (const auto rec = read_record_from_path(full.value());
                rec.has_value() && rec.value().enqueue_sequence > persisted_seq) {
              persisted_seq = rec.value().enqueue_sequence;
            }
          }
        }
      }
    }

    std::uint64_t observed = sequence_floor_.load(std::memory_order_acquire);
    std::uint64_t next_seq = 0ULL;
    do {
      const std::uint64_t base = (observed > persisted_seq) ? observed : persisted_seq;
      next_seq = base + 1ULL;
    } while (!sequence_floor_.compare_exchange_weak(
        observed, next_seq, std::memory_order_acq_rel, std::memory_order_acquire));

    std::array<std::uint8_t, kSequenceWireBytes> wire{};
    foundation::write_little_endian_u32(wire.data() + 0U, kSequenceMagic);
    foundation::write_little_endian_u64(wire.data() + 4U, next_seq);
    const std::uint32_t crc = foundation::crc32_ieee(wire.data(), 12U);
    foundation::write_little_endian_u32(wire.data() + 12U, crc);
    const foundation::Status commit_st =
        storage::AtomicFileCommitter::replace_all_bytes(seq_path.value(), wire);
    if (!commit_st.is_ok()) {
      return foundation::unexpected(commit_st);
    }
    return next_seq;
  }

  storage::Path outbox_dir_{};
  ipc::RpcClient sync_rpc_{};
  mutable std::atomic<std::uint64_t> sequence_floor_{0ULL};
};

}  // namespace gbx::api::companion
