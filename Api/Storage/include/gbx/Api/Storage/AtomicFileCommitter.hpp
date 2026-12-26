/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiStorage
 * File:   AtomicFileCommitter.hpp
 *
 * Layer 2 VFS file, directory, path, locking, and key-value storage API header for atomic file committer.
 * Primary types: AtomicCommitState, AtomicFileCommitter.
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

#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/FileAttributes.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/WaitSet.hpp"
#include "gbx/Api/System/WaitSignal.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/ScatterBuffer.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::storage {

enum class AtomicCommitState : std::uint8_t {
  Idle = 0,
  StagingTempFile = 1,
  Committed = 2,
  RolledBack = 3,
  Faulted = 4,
};

// Crash-safe transactional file replacement state machine:
//   `write_temp -> sync_data -> close_temp -> atomic_rename -> sync_parent_directory`
//
// Guarantees that sudden LiPo battery brownout, ESP32-S3 hard reset, or microSD card removal
// leaves either the previous complete file or the newly committed complete file — never a
// half-written or zero-byte truncated Notes, Mail, Settings, or Vault container!
class AtomicFileCommitter {
 public:
  AtomicFileCommitter() noexcept = default;

  AtomicFileCommitter(const AtomicFileCommitter&) = delete;
  AtomicFileCommitter& operator=(const AtomicFileCommitter&) = delete;

  AtomicFileCommitter(AtomicFileCommitter&& other) noexcept
      : staging_file_(std::move(other.staging_file_)),
        temporary_path_(other.temporary_path_),
        target_path_(other.target_path_),
        bytes_staged_(std::exchange(other.bytes_staged_, 0ULL)),
        state_(std::exchange(other.state_, AtomicCommitState::Idle)),
        sticky_error_(other.sticky_error_) {
    other.temporary_path_.clear();
    other.target_path_.clear();
  }

  AtomicFileCommitter& operator=(AtomicFileCommitter&& other) noexcept {
    if (this != &other) {
      (void)abort();
      staging_file_ = std::move(other.staging_file_);
      temporary_path_ = other.temporary_path_;
      target_path_ = other.target_path_;
      bytes_staged_ = std::exchange(other.bytes_staged_, 0ULL);
      state_ = std::exchange(other.state_, AtomicCommitState::Idle);
      sticky_error_ = other.sticky_error_;
      other.temporary_path_.clear();
      other.target_path_.clear();
    }
    return *this;
  }

  // Uncommitted staging files are automatically closed and unlinked on scope exit.
  ~AtomicFileCommitter() noexcept {
    if (state_ == AtomicCommitState::StagingTempFile || state_ == AtomicCommitState::Faulted) {
      (void)abort();
    }
  }

  // Opens an exclusive sibling temporary file next to `destination_path`.
  [[nodiscard]] static foundation::Expected<AtomicFileCommitter> begin(
      const Path& destination_path,
      PermissionMask permissions = PermissionMask::default_file()) noexcept {
    if (destination_path.empty() || !destination_path.is_absolute() ||
        destination_path.is_root()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    auto created = File::create_temp_atomic(destination_path, permissions);
    if (!created.has_value()) {
      return foundation::unexpected(created.error());
    }
    AtomicFileCommitter committer{};
    committer.staging_file_ = std::move(created.value().file);
    committer.temporary_path_ = created.value().temporary_path;
    committer.target_path_ = created.value().target_path;
    committer.state_ = AtomicCommitState::StagingTempFile;
    return committer;
  }

  // Convenience single-call atomic replacement of `destination_path` with `full_payload`.
  [[nodiscard]] static foundation::Status replace_all_bytes(
      const Path& destination_path,
      std::span<const std::uint8_t> full_payload,
      PermissionMask permissions = PermissionMask::default_file()) noexcept {
    auto tx = begin(destination_path, permissions);
    if (!tx.has_value()) {
      return tx.error();
    }
    const foundation::Status write_st = tx.value().write_chunk(full_payload);
    if (!write_st.is_ok()) {
      return write_st;
    }
    return tx.value().commit();
  }

  [[nodiscard]] static foundation::Status replace_all_text(
      const Path& destination_path,
      std::string_view utf8_text,
      PermissionMask permissions = PermissionMask::default_file()) noexcept {
    const auto as_bytes = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(utf8_text.data()), utf8_text.size()};
    return replace_all_bytes(destination_path, as_bytes, permissions);
  }

  // Non-blocking coroutine atomic file replacement yielding on `WaitSet` during writeback & commit.
  [[nodiscard]] static coroutines::Task<foundation::Status> async_replace_all_bytes(
      const Path& destination_path,
      std::span<const std::uint8_t> full_payload,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      PermissionMask permissions = PermissionMask::default_file()) noexcept {
    auto tx = begin(destination_path, permissions);
    if (!tx.has_value()) {
      co_return tx.error();
    }
    const foundation::Status write_st =
        co_await tx.value().async_write_chunk(full_payload, executor, deadline);
    if (!write_st.is_ok()) {
      co_return write_st;
    }
    co_return co_await tx.value().async_commit(executor, deadline);
  }

  [[nodiscard]] AtomicCommitState state() const noexcept { return state_; }
  [[nodiscard]] bool is_staging() const noexcept {
    return state_ == AtomicCommitState::StagingTempFile && sticky_error_.is_ok();
  }
  [[nodiscard]] std::uint64_t bytes_staged() const noexcept { return bytes_staged_; }
  [[nodiscard]] const Path& temporary_path() const noexcept { return temporary_path_; }
  [[nodiscard]] const Path& target_path() const noexcept { return target_path_; }
  [[nodiscard]] const File& staging_file() const noexcept { return staging_file_; }

  [[nodiscard]] foundation::Status write_chunk(std::span<const std::uint8_t> chunk) noexcept {
    if (state_ != AtomicCommitState::StagingTempFile) {
      return foundation::StatusCode::InvalidState;
    }
    if (!sticky_error_.is_ok()) {
      return sticky_error_;
    }
    if (chunk.empty()) {
      return foundation::Status::ok();
    }
    const foundation::Status st = staging_file_.write_all(chunk);
    if (!st.is_ok()) {
      sticky_error_ = st;
      state_ = AtomicCommitState::Faulted;
      return st;
    }
    bytes_staged_ += chunk.size();
    return foundation::Status::ok();
  }

  [[nodiscard]] coroutines::Task<foundation::Status> async_write_chunk(
      std::span<const std::uint8_t> chunk,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    if (state_ != AtomicCommitState::StagingTempFile) {
      co_return foundation::Status{foundation::StatusCode::InvalidState};
    }
    if (!sticky_error_.is_ok()) {
      co_return sticky_error_;
    }
    if (chunk.empty()) {
      co_return foundation::Status::ok();
    }
    const foundation::Status st = co_await staging_file_.async_write_all(chunk, executor, deadline);
    if (!st.is_ok()) {
      sticky_error_ = st;
      state_ = AtomicCommitState::Faulted;
      co_return st;
    }
    bytes_staged_ += chunk.size();
    co_return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status write_text(std::string_view utf8_text) noexcept {
    const auto as_bytes = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(utf8_text.data()), utf8_text.size()};
    return write_chunk(as_bytes);
  }

  [[nodiscard]] foundation::Status write_vectored(
      std::span<const foundation::ConstScatterBuffer> segments) noexcept {
    for (const auto& seg : segments) {
      if (seg.data != nullptr && seg.length > 0U) {
        const foundation::Status st =
            write_chunk(std::span<const std::uint8_t>{seg.data, seg.length});
        if (!st.is_ok()) {
          return st;
        }
      }
    }
    return foundation::Status::ok();
  }

  // Executes the durable 4-phase commit barrier:
  //   1. `staging_file_.sync_all()` flushes dirty data + size metadata to physical flash/SD blocks.
  //   2. `staging_file_.close()` releases the temporary file handle before directory replacement.
  //   3. `atomic_rename_raw(temporary_path_, target_path_)` atomically swaps directory entry.
  //   4. `sync_parent_directory_raw(target_path_.parent())` commits the FAT/LittleFS directory sector.
  [[nodiscard]] foundation::Status commit() noexcept {
    if (state_ != AtomicCommitState::StagingTempFile) {
      return !sticky_error_.is_ok() ? sticky_error_
                                    : foundation::Status{foundation::StatusCode::InvalidState};
    }

    const foundation::Status fsync_st = staging_file_.sync_all();
    if (!fsync_st.is_ok()) {
      sticky_error_ = fsync_st;
      state_ = AtomicCommitState::Faulted;
      (void)abort();
      return fsync_st;
    }

    const foundation::Status close_st = staging_file_.close();
    if (!close_st.is_ok()) {
      sticky_error_ = close_st;
      state_ = AtomicCommitState::Faulted;
      (void)unlink_temp_file_raw(temporary_path_);
      temporary_path_.clear();
      return close_st;
    }

    const foundation::Status rename_st = atomic_rename_raw(temporary_path_, target_path_);
    if (!rename_st.is_ok()) {
      sticky_error_ = rename_st;
      state_ = AtomicCommitState::Faulted;
      (void)unlink_temp_file_raw(temporary_path_);
      temporary_path_.clear();
      return rename_st;
    }

    temporary_path_.clear();
    const Path parent_dir = target_path_.parent();
    if (!parent_dir.empty()) {
      const foundation::Status dir_sync_st = sync_parent_directory_raw(parent_dir);
      if (!dir_sync_st.is_ok()) {
        sticky_error_ = dir_sync_st;
        state_ = AtomicCommitState::Committed;
        return dir_sync_st;
      }
    }

    state_ = AtomicCommitState::Committed;
    return foundation::Status::ok();
  }

  // Non-blocking WaitSet-driven 4-phase transactional commit coroutine.
  // Suspends on `File::async_sync_all` / parent-directory `async_sync_data` and non-blocking
  // `try_atomic_rename_nonblocking_raw` rather than blocking the single-threaded `EventLoop`
  // across multi-millisecond SPI microSD / LittleFS flash erases.
  [[nodiscard]] coroutines::Task<foundation::Status> async_commit(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    if (state_ != AtomicCommitState::StagingTempFile) {
      co_return !sticky_error_.is_ok()
          ? sticky_error_
          : foundation::Status{foundation::StatusCode::InvalidState};
    }

    const foundation::Status fsync_st = co_await staging_file_.async_sync_all(executor, deadline);
    if (!fsync_st.is_ok()) {
      sticky_error_ = fsync_st;
      state_ = AtomicCommitState::Faulted;
      (void)abort();
      co_return fsync_st;
    }

    const foundation::Status close_st = staging_file_.close();
    if (!close_st.is_ok()) {
      sticky_error_ = close_st;
      state_ = AtomicCommitState::Faulted;
      (void)unlink_temp_file_raw(temporary_path_);
      temporary_path_.clear();
      co_return close_st;
    }

    const Path parent_dir = target_path_.parent();
    OpenOptions dir_opts{};
    dir_opts.directory_only(true).non_blocking(true);
    auto opened_parent =
        !parent_dir.empty()
            ? File::open(parent_dir, dir_opts)
            : foundation::Expected<File>{
                  foundation::unexpected(foundation::Status{foundation::StatusCode::NotFound})};

    for (;;) {
      const foundation::Status rename_st =
          try_atomic_rename_nonblocking_raw(temporary_path_, target_path_);
      if (rename_st.is_ok()) {
        break;
      }
      if (rename_st.code() == foundation::StatusCode::Interrupted) {
        continue;
      }
      if ((rename_st.code() == foundation::StatusCode::WouldBlock ||
           rename_st.code() == foundation::StatusCode::Busy) &&
          opened_parent.has_value()) {
        const system::SignalMask dir_mask =
            system::WaitSignal::Writable | system::WaitSignal::User0 | system::WaitSignal::Error;
        const auto wait_res = co_await system::async_wait_handle_once(
            opened_parent.value().handle(), dir_mask, deadline, executor);
        if (!wait_res.has_value()) {
          sticky_error_ = wait_res.error();
          state_ = AtomicCommitState::Faulted;
          (void)unlink_temp_file_raw(temporary_path_);
          temporary_path_.clear();
          co_return wait_res.error();
        }
        continue;
      }
      sticky_error_ = rename_st;
      state_ = AtomicCommitState::Faulted;
      (void)unlink_temp_file_raw(temporary_path_);
      temporary_path_.clear();
      co_return rename_st;
    }

    temporary_path_.clear();
    if (opened_parent.has_value()) {
      const foundation::Status dir_sync_st =
          co_await opened_parent.value().async_sync_data(executor, deadline);
      if (!dir_sync_st.is_ok()) {
        sticky_error_ = dir_sync_st;
        state_ = AtomicCommitState::Committed;
        co_return dir_sync_st;
      }
    } else if (!parent_dir.empty()) {
      const foundation::Status dir_sync_st = try_sync_parent_directory_nonblocking_raw(parent_dir);
      if (!dir_sync_st.is_ok() && dir_sync_st.code() != foundation::StatusCode::NotSupported) {
        sticky_error_ = dir_sync_st;
        state_ = AtomicCommitState::Committed;
        co_return dir_sync_st;
      }
    }

    state_ = AtomicCommitState::Committed;
    co_return foundation::Status::ok();
  }

  // Explicitly rolls back the transaction and deletes the staging file without touching target.
  foundation::Status abort() noexcept {
    if (state_ == AtomicCommitState::Idle || state_ == AtomicCommitState::Committed ||
        state_ == AtomicCommitState::RolledBack) {
      return foundation::Status::ok();
    }
    (void)staging_file_.close();
    foundation::Status unlink_st = foundation::Status::ok();
    if (!temporary_path_.empty()) {
      unlink_st = unlink_temp_file_raw(temporary_path_);
      temporary_path_.clear();
    }
    state_ = AtomicCommitState::RolledBack;
    return unlink_st;
  }

 private:
  [[nodiscard]] static foundation::Status atomic_rename_raw(
      const Path& temp_source, const Path& final_target) noexcept;

  [[nodiscard]] static foundation::Status try_atomic_rename_nonblocking_raw(
      const Path& temp_source, const Path& final_target) noexcept;

  [[nodiscard]] static foundation::Status unlink_temp_file_raw(const Path& temp_source) noexcept;

  [[nodiscard]] static foundation::Status sync_parent_directory_raw(
      const Path& parent_directory) noexcept;

  [[nodiscard]] static foundation::Status try_sync_parent_directory_nonblocking_raw(
      const Path& parent_directory) noexcept;

  File staging_file_{};
  Path temporary_path_{};
  Path target_path_{};
  std::uint64_t bytes_staged_{0ULL};
  AtomicCommitState state_{AtomicCommitState::Idle};
  foundation::Status sticky_error_{foundation::Status::ok()};
};

}  // namespace gbx::api::storage
