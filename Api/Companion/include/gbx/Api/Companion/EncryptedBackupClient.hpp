/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiCompanion
 * File:   EncryptedBackupClient.hpp
 *
 * Layer 2 companion bridge protocol, sync, mail, RSS, and AI API header for encrypted backup client.
 * Primary types: BackupSnapshotIdTag, BackupDatasetBit, BackupKeyMode, BackupKeyCredentials.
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

#include "gbx/Api/Companion/BridgeEndpointConfig.hpp"
#include "gbx/Api/Ipc/EventBusClient.hpp"
#include "gbx/Api/Ipc/EventTopic.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/Security/HashDigest.hpp"
#include "gbx/Api/Security/KeyDerivation.hpp"
#include "gbx/Api/Security/KeyStoreClient.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Foundation/Uuid.hpp"

namespace gbx::api::companion {

struct BackupSnapshotIdTag {};
using BackupSnapshotId = foundation::StrongId<BackupSnapshotIdTag, std::uint64_t>;

enum class BackupDatasetBit : std::uint32_t {
  None = 0U,
  SystemFlashConfig = (1U << 0),  // /flash/config
  MarkdownNotes = (1U << 1),      // /sd/notes
  PimOrganizer = (1U << 2),       // /sd/pim (contacts, calendar, tasks, OPML)
  EncryptedVaults = (1U << 3),    // /sd/pim/*.kdbx, TOTP seeds
  MessagingCache = (1U << 4),     // /sd/sys/cache (Telegram, Mail, LoRa history)
  MediaBookmarks = (1U << 5),     // /sd/media/.bookmarks & .m3u8 playlists
};

using BackupDatasetMask = foundation::Flags<BackupDatasetBit>;

[[nodiscard]] constexpr BackupDatasetMask operator|(BackupDatasetBit lhs,
                                                    BackupDatasetBit rhs) noexcept {
  return BackupDatasetMask{lhs} | BackupDatasetMask{rhs};
}

// Cryptographic key-wrapping posture for client-side zero-knowledge backups:
//   - `DeviceKeyStoreSlot`: Hardware-bound `security::KeySlotId` (`KeyUsage::BackupMasterKey`).
//   - `RecoveryPassphraseArgon2id`: Cross-device portable master key derived via RFC 9106 Argon2id
//     from a user recovery passphrase so backups restore cleanly onto a replacement T-Deck Plus
//     even if the original hardware is lost, destroyed, or panic-wiped.
//   - `DualWrappedSlotPlusPassphrase`: Wraps the per-snapshot AES-256-GCM data encryption key (DEK)
//     under BOTH the local `security::KeySlotId` (for silent background backups) AND an Argon2id
//     recovery passphrase envelope stored in `SnapshotManifest` (for replacement hardware recovery).
enum class BackupKeyMode : std::uint8_t {
  DeviceKeyStoreSlot = 0,
  RecoveryPassphraseArgon2id = 1,
  DualWrappedSlotPlusPassphrase = 2,
};

// Move-only RAII zeroizing backup key / recovery passphrase credential envelope.
class BackupKeyCredentials {
 public:
  static constexpr std::size_t kMinRecoveryPassphraseBytes = 12U;
  static constexpr std::size_t kMaxRecoveryPassphraseBytes = 128U;

  BackupKeyCredentials() noexcept = default;
  BackupKeyCredentials(const BackupKeyCredentials&) = delete;
  BackupKeyCredentials& operator=(const BackupKeyCredentials&) = delete;
  BackupKeyCredentials(BackupKeyCredentials&&) noexcept = default;
  BackupKeyCredentials& operator=(BackupKeyCredentials&&) noexcept = default;
  ~BackupKeyCredentials() noexcept = default;

  [[nodiscard]] static BackupKeyCredentials from_device_slot(
      security::KeySlotId master_key_slot = security::KeySlotId{1U}) noexcept {
    BackupKeyCredentials creds{};
    creds.mode_ = BackupKeyMode::DeviceKeyStoreSlot;
    creds.device_key_slot_ = master_key_slot;
    return creds;
  }

  [[nodiscard]] static foundation::Expected<BackupKeyCredentials> from_recovery_passphrase(
      std::string_view utf8_recovery_passphrase,
      security::Argon2idParameters kdf_params =
          security::Argon2idParameters::tdeck_high_security_vault()) noexcept {
    if (utf8_recovery_passphrase.size() < kMinRecoveryPassphraseBytes) {
      return foundation::unexpected(
          make_companion_error(CompanionError::RecoveryPassphraseInvalid));
    }
    const foundation::Status kdf_st = kdf_params.validate();
    if (!kdf_st.is_ok()) {
      return foundation::unexpected(kdf_st);
    }
    BackupKeyCredentials creds{};
    creds.mode_ = BackupKeyMode::RecoveryPassphraseArgon2id;
    creds.argon2id_params_ = kdf_params;
    const foundation::Status assign_st =
        creds.recovery_passphrase_.assign_text(utf8_recovery_passphrase);
    if (!assign_st.is_ok()) {
      return foundation::unexpected(assign_st);
    }
    return creds;
  }

  [[nodiscard]] static foundation::Expected<BackupKeyCredentials> dual_slot_with_passphrase(
      security::KeySlotId master_key_slot,
      std::string_view utf8_recovery_passphrase,
      security::Argon2idParameters kdf_params =
          security::Argon2idParameters::tdeck_high_security_vault()) noexcept {
    if (!master_key_slot.is_valid()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::KeyNotFound});
    }
    if (utf8_recovery_passphrase.size() < kMinRecoveryPassphraseBytes) {
      return foundation::unexpected(
          make_companion_error(CompanionError::RecoveryPassphraseInvalid));
    }
    const foundation::Status kdf_st = kdf_params.validate();
    if (!kdf_st.is_ok()) {
      return foundation::unexpected(kdf_st);
    }
    BackupKeyCredentials creds{};
    creds.mode_ = BackupKeyMode::DualWrappedSlotPlusPassphrase;
    creds.device_key_slot_ = master_key_slot;
    creds.argon2id_params_ = kdf_params;
    const foundation::Status assign_st =
        creds.recovery_passphrase_.assign_text(utf8_recovery_passphrase);
    if (!assign_st.is_ok()) {
      return foundation::unexpected(assign_st);
    }
    return creds;
  }

  [[nodiscard]] BackupKeyMode mode() const noexcept { return mode_; }
  [[nodiscard]] security::KeySlotId device_key_slot() const noexcept { return device_key_slot_; }
  [[nodiscard]] const security::Argon2idParameters& argon2id_parameters() const noexcept {
    return argon2id_params_;
  }
  [[nodiscard]] std::span<const std::uint8_t> recovery_passphrase_bytes() const noexcept {
    return recovery_passphrase_.bytes();
  }
  [[nodiscard]] bool has_recovery_passphrase() const noexcept {
    return !recovery_passphrase_.empty();
  }

  [[nodiscard]] foundation::Status validate() const noexcept {
    switch (mode_) {
      case BackupKeyMode::DeviceKeyStoreSlot:
        return device_key_slot_.is_valid()
                   ? foundation::Status::ok()
                   : foundation::Status{foundation::StatusCode::KeyNotFound};
      case BackupKeyMode::RecoveryPassphraseArgon2id:
        if (recovery_passphrase_.size() < kMinRecoveryPassphraseBytes) {
          return make_companion_error(CompanionError::RecoveryPassphraseInvalid);
        }
        return argon2id_params_.validate();
      case BackupKeyMode::DualWrappedSlotPlusPassphrase:
        if (!device_key_slot_.is_valid()) {
          return foundation::StatusCode::KeyNotFound;
        }
        if (recovery_passphrase_.size() < kMinRecoveryPassphraseBytes) {
          return make_companion_error(CompanionError::RecoveryPassphraseInvalid);
        }
        return argon2id_params_.validate();
    }
    return foundation::StatusCode::InvalidArgument;
  }

  [[nodiscard]] BackupKeyCredentials clone() const noexcept {
    BackupKeyCredentials copy{};
    copy.mode_ = mode_;
    copy.device_key_slot_ = device_key_slot_;
    copy.argon2id_params_ = argon2id_params_;
    copy.recovery_passphrase_ = recovery_passphrase_.clone();
    return copy;
  }

  void zeroize() noexcept { recovery_passphrase_.zeroize(); }

 private:
  BackupKeyMode mode_{BackupKeyMode::DeviceKeyStoreSlot};
  security::KeySlotId device_key_slot_{1U};
  security::Argon2idParameters argon2id_params_{
      security::Argon2idParameters::tdeck_high_security_vault()};
  security::SecureBuffer<kMaxRecoveryPassphraseBytes> recovery_passphrase_{};
};

// Signed, content-addressed client-side AES-256-GCM encrypted backup snapshot manifest.
// `gearbox-bridge` stores only opaque ciphertext chunks keyed by HMAC-SHA256 content hashes and
// never holds the user's device master key (`wrapping_key_slot`) or Argon2id recovery passphrase.
struct SnapshotManifest {
  static constexpr std::size_t kMaxLabelBytes = 63U;
  static constexpr std::size_t kArgon2idSaltBytes = 16U;

  BackupSnapshotId snapshot_id{};
  system::UtcTimestamp created_utc{};
  BackupDatasetMask included_datasets{};
  BackupKeyMode key_mode{BackupKeyMode::DeviceKeyStoreSlot};
  bool recoverable_with_passphrase{false};
  security::KeySlotId wrapping_key_slot{};
  security::Argon2idParameters argon2id_params{
      security::Argon2idParameters::tdeck_high_security_vault()};
  std::array<std::uint8_t, kArgon2idSaltBytes> argon2id_salt{};
  security::Sha256DigestValue manifest_merkle_root{};
  foundation::StaticString<kMaxLabelBytes> snapshot_label{};
  std::uint32_t total_files{0U};
  std::uint32_t total_chunks{0U};
  std::uint32_t newly_uploaded_chunks{0U};
  std::uint64_t logical_plaintext_bytes{0ULL};
  std::uint64_t uploaded_ciphertext_bytes{0ULL};

  [[nodiscard]] static constexpr BackupDatasetMask default_user_datasets() noexcept {
    return BackupDatasetBit::SystemFlashConfig | BackupDatasetBit::MarkdownNotes |
           BackupDatasetBit::PimOrganizer | BackupDatasetBit::EncryptedVaults |
           BackupDatasetBit::MediaBookmarks;
  }

  [[nodiscard]] constexpr bool supports_cross_device_passphrase_recovery() const noexcept {
    return recoverable_with_passphrase ||
           key_mode == BackupKeyMode::RecoveryPassphraseArgon2id ||
           key_mode == BackupKeyMode::DualWrappedSlotPlusPassphrase;
  }

  [[nodiscard]] constexpr std::uint16_t deduplication_savings_permille() const noexcept {
    if (logical_plaintext_bytes == 0ULL || uploaded_ciphertext_bytes >= logical_plaintext_bytes) {
      return 0U;
    }
    const std::uint64_t saved = logical_plaintext_bytes - uploaded_ciphertext_bytes;
    return static_cast<std::uint16_t>((saved * 1000ULL) / logical_plaintext_bytes);
  }
};

struct BackupIntegrityReport {
  BackupSnapshotId snapshot_id{};
  bool manifest_signature_valid{false};
  bool merkle_root_valid{false};
  bool all_aes_gcm_tags_valid{false};
  std::uint32_t verified_chunk_count{0U};
  std::uint32_t corrupt_or_missing_chunks{0U};

  [[nodiscard]] constexpr bool is_healthy() const noexcept {
    return manifest_signature_valid && merkle_root_valid && all_aes_gcm_tags_valid &&
           corrupt_or_missing_chunks == 0U;
  }
};

struct BackupPruneReport {
  std::uint32_t snapshots_deleted{0U};
  std::uint32_t snapshots_retained{0U};
  std::uint32_t unreferenced_chunks_reclaimed{0U};
  std::uint64_t reclaimed_ciphertext_bytes{0ULL};
};

enum class BackupTransferPhase : std::uint8_t {
  Idle = 0,
  DerivingArgon2idKey = 1,
  ScanningLocalFiles = 2,
  UploadingEncryptedChunks = 3,
  DownloadingEncryptedChunks = 4,
  VerifyingMerkleIntegrity = 5,
  PruningSnapshots = 6,
  Completed = 7,
  Failed = 8,
};

struct BackupTransferProgress {
  BackupSnapshotId snapshot_id{};
  BackupTransferPhase phase{BackupTransferPhase::Idle};
  std::uint32_t processed_files{0U};
  std::uint32_t total_files{0U};
  std::uint32_t processed_chunks{0U};
  std::uint32_t total_chunks{0U};
  std::uint64_t transferred_bytes{0ULL};
  std::uint64_t total_bytes{0ULL};
  foundation::MonotonicTime timestamp{};

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    if (const auto st = writer.write_u64(snapshot_id.raw()); !st.is_ok()) return st;
    if (const auto st = writer.write_u8(static_cast<std::uint8_t>(phase)); !st.is_ok()) return st;
    if (const auto st = writer.write_u32(processed_files); !st.is_ok()) return st;
    if (const auto st = writer.write_u32(total_files); !st.is_ok()) return st;
    if (const auto st = writer.write_u32(processed_chunks); !st.is_ok()) return st;
    if (const auto st = writer.write_u32(total_chunks); !st.is_ok()) return st;
    if (const auto st = writer.write_u64(transferred_bytes); !st.is_ok()) return st;
    if (const auto st = writer.write_u64(total_bytes); !st.is_ok()) return st;
    return writer.write_monotonic_time(timestamp);
  }

  [[nodiscard]] static foundation::Expected<BackupTransferProgress> decode(
      ipc::MessageReader& reader) noexcept {
    const auto sid = reader.read_u64();
    const auto ph = reader.read_u8();
    const auto pf = reader.read_u32();
    const auto tf = reader.read_u32();
    const auto pc = reader.read_u32();
    const auto tc = reader.read_u32();
    const auto tb = reader.read_u64();
    const auto totb = reader.read_u64();
    const auto ts = reader.read_monotonic_time();
    if (!sid.has_value()) return foundation::unexpected(sid.error());
    if (!ph.has_value()) return foundation::unexpected(ph.error());
    if (!pf.has_value()) return foundation::unexpected(pf.error());
    if (!tf.has_value()) return foundation::unexpected(tf.error());
    if (!pc.has_value()) return foundation::unexpected(pc.error());
    if (!tc.has_value()) return foundation::unexpected(tc.error());
    if (!tb.has_value()) return foundation::unexpected(tb.error());
    if (!totb.has_value()) return foundation::unexpected(totb.error());
    if (!ts.has_value()) return foundation::unexpected(ts.error());

    BackupTransferProgress prog{};
    prog.snapshot_id = BackupSnapshotId{sid.value()};
    prog.phase = static_cast<BackupTransferPhase>(ph.value());
    prog.processed_files = pf.value();
    prog.total_files = tf.value();
    prog.processed_chunks = pc.value();
    prog.total_chunks = tc.value();
    prog.transferred_bytes = tb.value();
    prog.total_bytes = totb.value();
    prog.timestamp = ts.value();
    return prog;
  }

  [[nodiscard]] constexpr std::uint16_t completion_permille() const noexcept {
    if (phase == BackupTransferPhase::Completed) {
      return 1000U;
    }
    if (total_bytes > 0ULL) {
      const std::uint64_t bounded =
          (transferred_bytes <= total_bytes) ? transferred_bytes : total_bytes;
      return static_cast<std::uint16_t>((bounded * 1000ULL) / total_bytes);
    }
    if (total_chunks > 0U) {
      const std::uint32_t bounded =
          (processed_chunks <= total_chunks) ? processed_chunks : total_chunks;
      return static_cast<std::uint16_t>(
          (static_cast<std::uint64_t>(bounded) * 1000ULL) / total_chunks);
    }
    return 0U;
  }
};

inline constexpr std::string_view kBackupProgressTopicName = "gbx.companion.backup.progress";
inline constexpr auto kBackupProgressTopic =
    ipc::TypedEventTopic<BackupTransferProgress, 1U, ipc::DeliveryQos::DropOldest,
                         ipc::RetainedStatePolicy::RetainLatestPerTopic>::from_name(
        kBackupProgressTopicName);

// Client-side zero-knowledge AES-256-GCM content-addressed incremental microSD backup & restore
// client streaming deduplicated encrypted chunks to `gearbox-bridge` with Argon2id cross-device
// recovery passphrase support, snapshot pruning, and live progress telemetry.
class EncryptedBackupClient {
 public:
  static constexpr std::string_view kServiceName = "gbx.companion.encrypted_backup";

  EncryptedBackupClient() noexcept = default;
  explicit EncryptedBackupClient(ipc::RpcClient rpc_connection) noexcept
      : rpc_(std::move(rpc_connection)) {}

  EncryptedBackupClient(const EncryptedBackupClient&) = delete;
  EncryptedBackupClient& operator=(const EncryptedBackupClient&) = delete;
  EncryptedBackupClient(EncryptedBackupClient&&) noexcept = default;
  EncryptedBackupClient& operator=(EncryptedBackupClient&&) noexcept = default;
  ~EncryptedBackupClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<EncryptedBackupClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<EncryptedBackupClient>> async_connect(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<EncryptedBackupClient>> async_connect(
      const ipc::ServiceDirectory& directory,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto ep = co_await directory.async_connect_service(
        kServiceName, ipc::ServiceVersion{1U, 0U}, deadline, executor);
    if (!ep.has_value()) {
      co_return foundation::unexpected(ep.error());
    }
    co_return EncryptedBackupClient{
        ipc::RpcClient{std::move(ep.value()), ipc::protocol_id_from_name(kServiceName)}};
  }

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return rpc_.handle(); }

  // Runs an incremental content-addressed AES-256-GCM backup using `BackupKeyCredentials`
  // (supporting `DeviceKeyStoreSlot`, portable `RecoveryPassphraseArgon2id`, or
  // `DualWrappedSlotPlusPassphrase` disaster-recovery wrapping).
  [[nodiscard]] foundation::Expected<SnapshotManifest> run_incremental_backup(
      BackupDatasetMask datasets,
      const BackupKeyCredentials& credentials,
      std::string_view snapshot_label = "",
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<SnapshotManifest>>
  async_run_incremental_backup(
      BackupDatasetMask datasets,
      BackupKeyCredentials credentials,
      std::string_view snapshot_label = "",
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Convenience overload wrapping under a local hardware `security::KeySlotId`.
  [[nodiscard]] foundation::Expected<SnapshotManifest> run_incremental_backup(
      BackupDatasetMask datasets = SnapshotManifest::default_user_datasets(),
      security::KeySlotId master_key_slot = security::KeySlotId{1U},
      std::string_view snapshot_label = "",
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    const BackupKeyCredentials creds = BackupKeyCredentials::from_device_slot(master_key_slot);
    return run_incremental_backup(datasets, creds, snapshot_label, deadline);
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<SnapshotManifest>>
  async_run_incremental_backup(
      BackupDatasetMask datasets = SnapshotManifest::default_user_datasets(),
      security::KeySlotId master_key_slot = security::KeySlotId{1U},
      std::string_view snapshot_label = "",
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    return async_run_incremental_backup(
        datasets, BackupKeyCredentials::from_device_slot(master_key_slot), snapshot_label,
        executor, deadline);
  }

  [[nodiscard]] foundation::Expected<std::size_t> list_remote_snapshots(
      std::span<SnapshotManifest> out_snapshots,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Restores either an entire snapshot (`subtree_filter == kNullOpt`) or a single directory/file
  // subtree (e.g. `/sd/notes`) using either a hardware `KeySlotId` or an Argon2id recovery
  // passphrase on a replacement T-Deck Plus.
  [[nodiscard]] foundation::Status restore_directory_or_snapshot(
      BackupSnapshotId snapshot_id,
      const BackupKeyCredentials& credentials,
      foundation::Optional<storage::Path> subtree_filter = foundation::kNullOpt,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_restore_directory_or_snapshot(
      BackupSnapshotId snapshot_id,
      BackupKeyCredentials credentials,
      foundation::Optional<storage::Path> subtree_filter = foundation::kNullOpt,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status restore_directory_or_snapshot(
      BackupSnapshotId snapshot_id,
      foundation::Optional<storage::Path> subtree_filter = foundation::kNullOpt,
      security::KeySlotId master_key_slot = security::KeySlotId{1U},
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    const BackupKeyCredentials creds = BackupKeyCredentials::from_device_slot(master_key_slot);
    return restore_directory_or_snapshot(snapshot_id, creds, subtree_filter, deadline);
  }

  [[nodiscard]] coroutines::Task<foundation::Status> async_restore_directory_or_snapshot(
      BackupSnapshotId snapshot_id,
      foundation::Optional<storage::Path> subtree_filter = foundation::kNullOpt,
      security::KeySlotId master_key_slot = security::KeySlotId{1U},
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    return async_restore_directory_or_snapshot(
        snapshot_id, BackupKeyCredentials::from_device_slot(master_key_slot), subtree_filter,
        executor, deadline);
  }

  [[nodiscard]] foundation::Expected<BackupIntegrityReport> verify_backup_integrity(
      BackupSnapshotId snapshot_id,
      const BackupKeyCredentials& credentials,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<BackupIntegrityReport>>
  async_verify_backup_integrity(
      BackupSnapshotId snapshot_id,
      BackupKeyCredentials credentials,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<BackupIntegrityReport> verify_backup_integrity(
      BackupSnapshotId snapshot_id,
      security::KeySlotId master_key_slot = security::KeySlotId{1U},
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    const BackupKeyCredentials creds = BackupKeyCredentials::from_device_slot(master_key_slot);
    return verify_backup_integrity(snapshot_id, creds, deadline);
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<BackupIntegrityReport>>
  async_verify_backup_integrity(
      BackupSnapshotId snapshot_id,
      security::KeySlotId master_key_slot = security::KeySlotId{1U},
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    return async_verify_backup_integrity(
        snapshot_id, BackupKeyCredentials::from_device_slot(master_key_slot), executor, deadline);
  }

  // Deletes a specific remote snapshot manifest on `gearbox-bridge` and optionally garbage-collects
  // ciphertext chunks no longer referenced by any remaining snapshot.
  [[nodiscard]] foundation::Expected<BackupPruneReport> delete_remote_snapshot(
      BackupSnapshotId snapshot_id,
      bool reclaim_unreferenced_chunks = true,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<BackupPruneReport>>
  async_delete_remote_snapshot(
      BackupSnapshotId snapshot_id,
      bool reclaim_unreferenced_chunks = true,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Retention policy pruning: retains the `keep_latest_count` newest snapshots (`>= 1`) and
  // deletes older manifests + unreferenced content-addressed ciphertext chunks.
  [[nodiscard]] foundation::Expected<BackupPruneReport> prune_snapshots_keep_latest(
      std::uint32_t keep_latest_count,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<BackupPruneReport>>
  async_prune_snapshots_keep_latest(
      std::uint32_t keep_latest_count,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Queries current backup/restore/verify chunk transfer progress and subscribes to live updates.
  [[nodiscard]] foundation::Expected<BackupTransferProgress> query_transfer_progress(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<ipc::TopicSubscription> subscribe_transfer_progress(
      const ipc::EventBusClient& event_bus, std::uint16_t queue_depth = 16U,
      bool receive_retained = true) const noexcept {
    return event_bus.subscribe_typed(kBackupProgressTopic, queue_depth, receive_retained);
  }

 private:
  ipc::RpcClient rpc_{};
};

}  // namespace gbx::api::companion
