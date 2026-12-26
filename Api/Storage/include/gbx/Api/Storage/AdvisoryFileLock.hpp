/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiStorage
 * File:   AdvisoryFileLock.hpp
 *
 * Layer 2 VFS file, directory, path, locking, and key-value storage API header for advisory file lock.
 * Primary types: LockMode, FileLockRange, ScopedFileLock.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>
#include <limits>
#include <utility>

#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/EventLoop.hpp"
#include "gbx/Api/System/WaitSet.hpp"
#include "gbx/Api/System/WaitSignal.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::storage {

enum class LockMode : std::uint8_t {
  SharedRead = 1,
  ExclusiveWrite = 2,
};

// Byte-range advisory file lock specification (`length_bytes == 0` locks through end-of-file).
struct FileLockRange {
  std::uint64_t offset_bytes{0ULL};
  std::uint64_t length_bytes{0ULL};

  [[nodiscard]] static constexpr FileLockRange entire_file() noexcept {
    return FileLockRange{0ULL, 0ULL};
  }

  [[nodiscard]] constexpr bool covers_to_eof() const noexcept { return length_bytes == 0ULL; }

  [[nodiscard]] constexpr bool overlaps(const FileLockRange& other) const noexcept {
    const std::uint64_t lhs_end =
        covers_to_eof() || (std::numeric_limits<std::uint64_t>::max() - offset_bytes < length_bytes)
            ? std::numeric_limits<std::uint64_t>::max()
            : (offset_bytes + length_bytes);
    const std::uint64_t rhs_end =
        other.covers_to_eof() ||
                (std::numeric_limits<std::uint64_t>::max() - other.offset_bytes <
                 other.length_bytes)
            ? std::numeric_limits<std::uint64_t>::max()
            : (other.offset_bytes + other.length_bytes);
    if (lhs_end == offset_bytes || rhs_end == other.offset_bytes) {
      return false;
    }
    return (offset_bytes < rhs_end) && (other.offset_bytes < lhs_end);
  }

  [[nodiscard]] constexpr bool operator==(const FileLockRange&) const noexcept = default;
};

// Move-only RAII byte-range advisory file lock releasing automatically on destruction.
// Coordinates concurrent reader/writer processes accessing shared SQLite-less journals,
// PIM stores, and offline mail indices on `/sd` and `/flash`.
class ScopedFileLock {
 public:
  ScopedFileLock() noexcept = default;

  ScopedFileLock(system::BorrowedHandle target_file, LockMode active_mode,
                 FileLockRange locked_range) noexcept
      : file_handle_(target_file),
        mode_(active_mode),
        range_(locked_range),
        engaged_(target_file.is_valid()) {}

  ScopedFileLock(const ScopedFileLock&) = delete;
  ScopedFileLock& operator=(const ScopedFileLock&) = delete;

  ScopedFileLock(ScopedFileLock&& other) noexcept
      : file_handle_(std::exchange(other.file_handle_, system::BorrowedHandle::invalid())),
        mode_(other.mode_),
        range_(other.range_),
        engaged_(std::exchange(other.engaged_, false)) {}

  ScopedFileLock& operator=(ScopedFileLock&& other) noexcept {
    if (this != &other) {
      (void)unlock();
      file_handle_ = std::exchange(other.file_handle_, system::BorrowedHandle::invalid());
      mode_ = other.mode_;
      range_ = other.range_;
      engaged_ = std::exchange(other.engaged_, false);
    }
    return *this;
  }

  ~ScopedFileLock() noexcept { (void)unlock(); }

  // Non-blocking lock attempt (`StatusCode::WouldBlock` if held incompatibly by another process).
  [[nodiscard]] static foundation::Expected<ScopedFileLock> try_acquire(
      system::BorrowedHandle open_file, LockMode requested_mode,
      FileLockRange byte_range = FileLockRange::entire_file()) noexcept {
    if (!open_file.is_valid()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    const foundation::Status st =
        apply_advisory_lock_raw(open_file, requested_mode, byte_range, true,
                                foundation::Deadline::immediate());
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return ScopedFileLock{open_file, requested_mode, byte_range};
  }

  // Blocking lock acquisition waiting up to `deadline` (for dedicated worker threads only).
  [[nodiscard]] static foundation::Expected<ScopedFileLock> acquire(
      system::BorrowedHandle open_file, LockMode requested_mode,
      FileLockRange byte_range = FileLockRange::entire_file(),
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    if (!open_file.is_valid()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    const foundation::Status st =
        apply_advisory_lock_raw(open_file, requested_mode, byte_range, false, deadline);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return ScopedFileLock{open_file, requested_mode, byte_range};
  }

  // Non-blocking EventLoop-friendly C++20 coroutine advisory lock acquisition.
  // Never invokes blocking `acquire()` on the cooperative executor thread: attempts non-blocking
  // `try_acquire()` and suspends via `WaitSet` readiness (`WaitSignal::User0 | Error | PeerClosed`)
  // bounded by adaptive min-heap timer slices (`1ms .. 16ms`, capped at `deadline`).
  [[nodiscard]] static coroutines::Task<foundation::Expected<ScopedFileLock>> async_acquire(
      system::BorrowedHandle open_file, LockMode requested_mode,
      FileLockRange byte_range = FileLockRange::entire_file(),
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      coroutines::IAsyncExecutor* executor = nullptr) noexcept {
    if (!open_file.is_valid()) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }

    std::int64_t backoff_ms = 1;
    static constexpr std::int64_t kMaxBackoffMs = 16;
    const system::SignalMask lock_release_signals =
        system::WaitSignal::User0 | system::WaitSignal::PeerClosed | system::WaitSignal::Error;

    for (;;) {
      auto attempt = try_acquire(open_file, requested_mode, byte_range);
      if (attempt.has_value()) {
        co_return std::move(attempt.value());
      }
      if (attempt.error().code() != foundation::StatusCode::WouldBlock &&
          attempt.error().code() != foundation::StatusCode::Busy) {
        co_return foundation::unexpected(attempt.error());
      }

      const foundation::MonotonicTime now = system::SystemClock::now_monotonic();
      if (deadline.is_expired(now)) {
        co_return foundation::unexpected(foundation::Status{foundation::StatusCode::TimedOut});
      }
      if (executor != nullptr && executor->is_stop_requested()) {
        co_return foundation::unexpected(foundation::Status{foundation::StatusCode::Canceled});
      }

      foundation::Deadline slice_deadline =
          system::SystemClock::deadline_after(foundation::Duration::from_milliseconds(backoff_ms));
      if (!deadline.is_infinite() && deadline < slice_deadline) {
        slice_deadline = deadline;
      }

      if (system::EventLoop* loop = system::EventLoop::resolve_from_executor(executor);
          loop != nullptr) {
        const auto wait_res = co_await system::async_wait_handle_once(
            *loop, open_file, lock_release_signals, slice_deadline);
        if (!wait_res.has_value() &&
            wait_res.error().code() != foundation::StatusCode::TimedOut &&
            wait_res.error().code() != foundation::StatusCode::NotSupported) {
          co_return foundation::unexpected(wait_res.error());
        }
        if (!wait_res.has_value() &&
            wait_res.error().code() == foundation::StatusCode::NotSupported) {
          const foundation::Status sleep_st = co_await loop->async_sleep_until(slice_deadline);
          if (!sleep_st.is_ok()) {
            co_return foundation::unexpected(sleep_st);
          }
        }
      } else if (executor != nullptr) {
        co_await executor->schedule();
      } else {
        const auto wait_res = co_await system::async_wait_handle_once(
            open_file, lock_release_signals, slice_deadline,
            static_cast<coroutines::IAsyncExecutor*>(nullptr));
        if (!wait_res.has_value() &&
            wait_res.error().code() != foundation::StatusCode::TimedOut) {
          co_return foundation::unexpected(wait_res.error());
        }
      }

      if (backoff_ms < kMaxBackoffMs) {
        backoff_ms *= 2;
      }
    }
  }

  [[nodiscard]] bool is_locked() const noexcept { return engaged_ && file_handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_locked(); }

  [[nodiscard]] LockMode mode() const noexcept { return mode_; }
  [[nodiscard]] FileLockRange range() const noexcept { return range_; }
  [[nodiscard]] system::BorrowedHandle file_handle() const noexcept { return file_handle_; }

  foundation::Status unlock() noexcept {
    if (!engaged_) {
      return foundation::Status::ok();
    }
    engaged_ = false;
    const system::BorrowedHandle target =
        std::exchange(file_handle_, system::BorrowedHandle::invalid());
    if (!target.is_valid()) {
      return foundation::Status::ok();
    }
    return release_advisory_lock_raw(target, range_);
  }

 private:
  [[nodiscard]] static foundation::Status apply_advisory_lock_raw(
      system::BorrowedHandle open_file, LockMode requested_mode, FileLockRange byte_range,
      bool non_blocking, foundation::Deadline deadline) noexcept;

  [[nodiscard]] static foundation::Status release_advisory_lock_raw(
      system::BorrowedHandle open_file, FileLockRange byte_range) noexcept;

  system::BorrowedHandle file_handle_{};
  LockMode mode_{LockMode::SharedRead};
  FileLockRange range_{};
  bool engaged_{false};
};

static_assert(FileLockRange{0, 64}.overlaps(FileLockRange{32, 64}));
static_assert(!FileLockRange{0, 32}.overlaps(FileLockRange{32, 64}));
static_assert(FileLockRange::entire_file().overlaps(FileLockRange{4096, 128}));

}  // namespace gbx::api::storage
