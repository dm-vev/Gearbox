/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Process Management)
 * Module: GbxKernelProcess
 * File:   CheckpointManager.hpp
 *
 * Orchestrates deterministic World1 process suspend-to-storage checkpoints,
 * CRC/ABI/hash resume validation, and Stage 2/3 OOM reclamation. Decouples
 * storage I/O through ICheckpointStorageBackend with zero heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Kernel/Abi/Core/Status.h"
#include "gbx/Kernel/Abi/MemoryManagement/MemoryTypes.h"
#include "gbx/Kernel/Abi/ProcessManagement/Checkpoint.h"
#include "gbx/Kernel/Abi/ProcessManagement/ProcessLifecycle.h"
#include "gbx/Kernel/Abi/ProcessManagement/ProcessTypes.h"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/CheckedMath.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/PathView.hpp"
#include "gbx/Foundation/ScatterBuffer.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Kernel/Architecture/ArchitectureClock.hpp"
#include "gbx/Kernel/MemoryManagement/MemoryManager.hpp"
#include "gbx/Kernel/ProcessManagement/Job.hpp"
#include "gbx/Kernel/ProcessManagement/Process.hpp"
#include "gbx/Kernel/ProcessManagement/Scheduler.hpp"

namespace gbx::kernel::process {

/// Abstract atomic persistence port for process checkpoint containers.
/// Decouples CheckpointManager from concrete filesystem VFS backends.
class ICheckpointStorageBackend {
 public:
  virtual ~ICheckpointStorageBackend() = default;

  // Atomically writes `segments` (via temporary staging file + rename) to `canonical_path`.
  [[nodiscard]] virtual foundation::Status write_checkpoint_atomic(
      std::string_view canonical_path,
      std::span<const foundation::ConstScatterBuffer> segments) noexcept = 0;

  // Reads up to `destination.size()` bytes starting at `file_offset_bytes` from `canonical_path`.
  [[nodiscard]] virtual foundation::Expected<std::size_t> read_checkpoint_range(
      std::string_view canonical_path, std::size_t file_offset_bytes,
      std::span<std::uint8_t> destination) const noexcept = 0;

  [[nodiscard]] virtual bool checkpoint_exists(
      std::string_view canonical_path) const noexcept = 0;

  [[nodiscard]] virtual foundation::Status remove_checkpoint(
      std::string_view canonical_path) noexcept = 0;
};

/// Lifecycle phase of a tracked checkpoint suspend or resume session slot.
enum class CheckpointSessionPhase : std::uint8_t {
  Unused = 0,
  AwaitingProcessCommit = 1,
  PersistingToStorage = 2,
  SuspendedOnStorage = 3,
  ResumingFromStorage = 4,
};

/// Cumulative telemetry counters for checkpoint suspend, resume, and reclaim.
struct CheckpointTelemetry {
  std::uint64_t suspend_requests{0};
  std::uint64_t successful_checkpoints{0};
  std::uint64_t failed_checkpoints{0};
  std::uint64_t timed_out_suspends{0};
  std::uint64_t successful_resumes{0};
  std::uint64_t rejected_stale_or_corrupt_resumes{0};
  std::uint64_t total_psram_bytes_reclaimed{0};
};

/// Orchestrates deterministic World1 Process suspend-to-storage checkpoints,
/// CRC-32/ABI resume validation, and Stage 2 + Stage 3 OOM memory reclamation.
class CheckpointManager final : public memory::IOomReclamationDelegate {
 public:
  static constexpr std::size_t kMaxTrackedSessions = 16;
  static constexpr std::size_t kCanonicalPathCapacity = 95;
  static constexpr std::int64_t kDefaultCommitGraceMilliseconds = 250;

  CheckpointManager(Job& user_applications_job, Scheduler& scheduler,
                    memory::MemoryManager& memory_manager,
                    ICheckpointStorageBackend& storage_backend,
                    const architecture::IArchitectureClock& clock,
                    GbxAbiVersion running_kernel_abi = GbxAbiVersion{
                        GBX_ABI_VERSION_MAJOR, GBX_ABI_VERSION_MINOR, GBX_ABI_VERSION_PATCH, 0})
      noexcept
      : user_applications_job_(user_applications_job),
        scheduler_(scheduler),
        memory_manager_(memory_manager),
        storage_backend_(storage_backend),
        clock_(clock),
        running_kernel_abi_(running_kernel_abi) {}

  CheckpointManager(const CheckpointManager&) = delete;
  CheckpointManager& operator=(const CheckpointManager&) = delete;

  /// Builds and lexically validates `<checkpoint_dir>/<app_id>.chk` (rejects '/', '\', '.', '..',
  /// control characters, or empty identifiers).
  [[nodiscard]] static foundation::Status build_checkpoint_path(
      std::string_view app_id,
      foundation::StaticString<kCanonicalPathCapacity>& out_canonical_path) noexcept {
    out_canonical_path.clear();
    if (app_id.empty() || app_id.size() >= sizeof(GbxCheckpointHeader{}.app_id)) {
      return foundation::StatusCode::InvalidArgument;
    }
    foundation::StaticString<47> file_component{};
    if (!file_component.assign(app_id) ||
        !file_component.append(GBX_CHECKPOINT_FILE_EXTENSION)) {
      return foundation::StatusCode::PathTooLong;
    }
    return foundation::join_single_path_component(GBX_CHECKPOINT_DIRECTORY_PATH,
                                                  file_component.view(), out_canonical_path);
  }

  /// Checks ABI major/minor compatibility and package content hash match on a loaded header.
  [[nodiscard]] bool verify_header_compatibility(
      const GbxCheckpointHeader& header, std::string_view expected_app_id,
      std::uint64_t current_package_hash64,
      foundation::Status& out_failure_reason) const noexcept {
    if (header.magic != GBX_CHECKPOINT_MAGIC) {
      out_failure_reason = foundation::StatusCode::CheckpointCorrupt;
      return false;
    }
    if (header.version != GBX_CHECKPOINT_VERSION ||
        header.section_count > GBX_CHECKPOINT_MAX_SECTIONS ||
        header.total_payload_bytes > GBX_CHECKPOINT_MAX_TOTAL_PAYLOAD_BYTES) {
      out_failure_reason = foundation::StatusCode::CheckpointVersionMismatch;
      return false;
    }
    if (header.kernel_abi.major != running_kernel_abi_.major ||
        header.kernel_abi.minor > running_kernel_abi_.minor) {
      out_failure_reason = foundation::StatusCode::AbiVersionMismatch;
      return false;
    }
    if (header.package_content_hash64 != current_package_hash64) {
      out_failure_reason = foundation::StatusCode::PackageHashMismatch;
      return false;
    }
    std::size_t stored_len = 0;
    while (stored_len < sizeof(header.app_id) && header.app_id[stored_len] != '\0') {
      ++stored_len;
    }
    const std::string_view stored_app_id{header.app_id, stored_len};
    if (stored_app_id != expected_app_id) {
      out_failure_reason = foundation::StatusCode::CheckpointCorrupt;
      return false;
    }
    out_failure_reason = foundation::Status::ok();
    return true;
  }

  /// Step 1 of Suspend: transitions eligible Process to GBX_PROCESS_SUSPENDING and delivers
  /// GBX_LIFECYCLE_REQUEST_SUSPEND_CHECKPOINT with a strict monotonic deadline.
  [[nodiscard]] foundation::Status begin_process_suspend(
      Process& target_process, foundation::MonotonicTime now,
      foundation::Duration grace_timeout =
          foundation::Duration::from_milliseconds(kDefaultCommitGraceMilliseconds)) noexcept;

  /// Step 2 of Suspend: verifies section bounds and CRC-32 checksums, atomically writes the
  /// checkpoint, parks threads, releases external RAM, and transitions to suspended state.
  [[nodiscard]] foundation::Expected<std::size_t> commit_process_checkpoint(
      Process& caller_process, std::span<const GbxCheckpointSectionHeader> sections,
      std::span<const foundation::ConstScatterBuffer> section_payloads,
      foundation::MonotonicTime now) noexcept;

  /// Reclaims hung processes that exceeded their GBX_PROCESS_SUSPENDING deadline during OOM.
  [[nodiscard]] std::size_t enforce_suspend_deadlines(foundation::MonotonicTime now) noexcept;

  /// Resume pre-flight: validates header, ABI version, package hash, section bounds, and CRC-32s.
  [[nodiscard]] foundation::Expected<GbxCheckpointValidationResult> validate_checkpoint_for_resume(
      std::string_view app_id, std::uint64_t current_package_hash64) const noexcept;

  [[nodiscard]] bool has_resumable_checkpoint(
      std::string_view app_id, std::uint64_t current_package_hash64) const noexcept;

  // Transitions Process into GBX_PROCESS_RESUMING after validating `/sd/sys/state/<app_id>.chk`.
  [[nodiscard]] foundation::Expected<GbxCheckpointValidationResult> begin_process_resume(
      Process& target_process, std::uint64_t current_package_hash64,
      foundation::MonotonicTime now) noexcept;

  // Reads and CRC-verifies a specific GbxCheckpointSectionKind payload for the resuming Process.
  [[nodiscard]] foundation::Expected<std::size_t> read_checkpoint_section(
      std::string_view app_id, GbxCheckpointSectionKind section_kind,
      std::span<std::uint8_t> out_payload) const noexcept;

  // Finalizes resumption into FOREGROUND or BACKGROUND and optionally removes the consumed `.chk`.
  [[nodiscard]] foundation::Status complete_process_resume(
      Process& target_process, bool enter_foreground, bool discard_consumed_file,
      foundation::MonotonicTime now) noexcept;

  [[nodiscard]] foundation::Status discard_checkpoint(std::string_view app_id) noexcept;

  // memory::IOomReclamationDelegate implementation (Stages 2 & 3 of OOM reclamation):
  [[nodiscard]] std::size_t broadcast_cache_trim_signal(
      GbxMemoryPressureLevel level, std::size_t target_reclaim_bytes) noexcept override;

  [[nodiscard]] foundation::Expected<std::size_t> checkpoint_lru_process_to_sd(
      std::size_t target_reclaim_bytes) noexcept override;

  [[nodiscard]] CheckpointTelemetry telemetry() const noexcept {
    foundation::ScopedLock guard(lock_);
    return telemetry_;
  }

 private:
  struct SessionSlot {
    GbxProcessId process_id{0};
    CheckpointSessionPhase phase{CheckpointSessionPhase::Unused};
    foundation::Deadline commit_deadline{foundation::Deadline::infinite()};
    std::uint64_t package_hash64{0};
    foundation::StaticString<31> app_id{};
  };

  mutable foundation::SpinLock lock_{};
  Job& user_applications_job_;
  Scheduler& scheduler_;
  memory::MemoryManager& memory_manager_;
  ICheckpointStorageBackend& storage_backend_;
  const architecture::IArchitectureClock& clock_;
  GbxAbiVersion running_kernel_abi_{};
  std::array<SessionSlot, kMaxTrackedSessions> sessions_{};
  CheckpointTelemetry telemetry_{};
};

}  // namespace gbx::kernel::process
