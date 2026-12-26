/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiStorage
 * File:   Directory.hpp
 *
 * Layer 2 VFS file, directory, path, locking, and key-value storage API header for directory.
 * Primary types: Directory, DirectoryIterator.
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

#include "gbx/Api/Storage/DirectoryEntry.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/FileAttributes.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/Storage/Path.hpp"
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

namespace gbx::api::storage {

// Move-only RAII directory reader with batched zero-heap range-for `DirectoryIterator`
// and VFS directory-tree management primitives (`create_directory`, `create_directories_recursive`,
// `remove_file`, `remove_empty_directory`, `rename`).
class Directory {
 public:
  static constexpr std::size_t kBatchPrefetchEntries = 8U;

  class DirectoryIterator {
   public:
    constexpr DirectoryIterator() noexcept = default;

    explicit DirectoryIterator(Directory* owner_dir) noexcept : dir_(owner_dir) {
      advance();
    }

    [[nodiscard]] const DirectoryEntry& operator*() const noexcept { return current_; }
    [[nodiscard]] const DirectoryEntry* operator->() const noexcept { return &current_; }

    DirectoryIterator& operator++() noexcept {
      advance();
      return *this;
    }

    [[nodiscard]] bool operator==(const DirectoryIterator& other) const noexcept {
      return dir_ == other.dir_;
    }

    [[nodiscard]] bool operator!=(const DirectoryIterator& other) const noexcept {
      return !(*this == other);
    }

   private:
    void advance() noexcept {
      if (dir_ == nullptr) {
        return;
      }
      auto next_res = dir_->read_next();
      if (!next_res.has_value()) {
        dir_->iteration_error_ = next_res.error();
        dir_ = nullptr;
        return;
      }
      if (!next_res.value().has_value()) {
        dir_ = nullptr;
        return;
      }
      current_ = next_res.value().value();
    }

    Directory* dir_{nullptr};
    DirectoryEntry current_{};
  };

  Directory() noexcept = default;

  Directory(system::DescriptorHandle dir_handle, const Path& opened_path) noexcept
      : handle_(std::move(dir_handle)), path_(opened_path) {}

  Directory(const Directory&) = delete;
  Directory& operator=(const Directory&) = delete;

  Directory(Directory&& other) noexcept
      : handle_(std::move(other.handle_)),
        path_(other.path_),
        batch_cache_(other.batch_cache_),
        batch_index_(std::exchange(other.batch_index_, 0U)),
        batch_count_(std::exchange(other.batch_count_, 0U)),
        resume_cookie_(std::exchange(other.resume_cookie_, 0ULL)),
        reached_end_(std::exchange(other.reached_end_, false)),
        iteration_error_(other.iteration_error_) {
    other.path_.clear();
  }

  Directory& operator=(Directory&& other) noexcept {
    if (this != &other) {
      (void)handle_.reset();
      handle_ = std::move(other.handle_);
      path_ = other.path_;
      batch_cache_ = other.batch_cache_;
      batch_index_ = std::exchange(other.batch_index_, 0U);
      batch_count_ = std::exchange(other.batch_count_, 0U);
      resume_cookie_ = std::exchange(other.resume_cookie_, 0ULL);
      reached_end_ = std::exchange(other.reached_end_, false);
      iteration_error_ = other.iteration_error_;
      other.path_.clear();
    }
    return *this;
  }

  ~Directory() noexcept = default;

  [[nodiscard]] static foundation::Expected<Directory> open(const Path& directory_path) noexcept;

  [[nodiscard]] static foundation::Expected<Directory> open(
      std::string_view raw_utf8_path) noexcept {
    const auto parsed = Path::parse_normalized(raw_utf8_path);
    if (!parsed.has_value()) {
      return foundation::unexpected(parsed.error());
    }
    return open(parsed.value());
  }

  [[nodiscard]] bool is_open() const noexcept { return handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_open(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return handle_.borrow(); }
  [[nodiscard]] const Path& path() const noexcept { return path_; }
  [[nodiscard]] foundation::Status iteration_status() const noexcept { return iteration_error_; }

  // Resets enumeration cursor back to the beginning of the directory.
  foundation::Status rewind() noexcept {
    if (!is_open()) {
      return foundation::StatusCode::InvalidHandle;
    }
    batch_index_ = 0U;
    batch_count_ = 0U;
    resume_cookie_ = 0ULL;
    reached_end_ = false;
    iteration_error_ = foundation::Status::ok();
    return foundation::Status::ok();
  }

  // Reads a batch of entries starting at `resume_cookie_` into `out_entries`.
  [[nodiscard]] foundation::Expected<std::size_t> read_batch(
      std::span<DirectoryEntry> out_entries) noexcept {
    if (!is_open()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    if (out_entries.empty() || reached_end_) {
      return std::size_t{0U};
    }
    std::uint64_t next_cookie = resume_cookie_;
    bool eof_flag = false;
    const auto count_res =
        read_directory_batch_raw(handle_.borrow(), resume_cookie_, out_entries, next_cookie,
                                 eof_flag);
    if (!count_res.has_value()) {
      return foundation::unexpected(count_res.error());
    }
    resume_cookie_ = next_cookie;
    if (eof_flag || count_res.value() == 0U) {
      reached_end_ = true;
    }
    return count_res.value();
  }

  // Reads the next non-dot (`.` / `..` filtered) `DirectoryEntry` using an 8-entry prefetch cache.
  [[nodiscard]] foundation::Expected<foundation::Optional<DirectoryEntry>> read_next() noexcept {
    if (!is_open()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }

    for (;;) {
      while (batch_index_ < batch_count_) {
        const DirectoryEntry& candidate = batch_cache_[batch_index_++];
        const std::string_view entry_name = candidate.name();
        if (entry_name == "." || entry_name == "..") {
          continue;
        }
        return foundation::Optional<DirectoryEntry>{candidate};
      }

      if (reached_end_) {
        return foundation::Optional<DirectoryEntry>{foundation::kNullOpt};
      }

      batch_index_ = 0U;
      batch_count_ = 0U;
      const auto fetched = read_batch(batch_cache_);
      if (!fetched.has_value()) {
        return foundation::unexpected(fetched.error());
      }
      batch_count_ = fetched.value();
      if (batch_count_ == 0U) {
        reached_end_ = true;
        return foundation::Optional<DirectoryEntry>{foundation::kNullOpt};
      }
    }
  }

  // Non-blocking WaitSet-driven C++20 coroutine directory batch reader.
  // Attempts non-blocking `try_read_directory_batch_nonblocking_raw` and suspends via
  // `system::async_wait_handle_once` whenever SD BlockBufferCache prefetch or a mounted
  // `/srv/*` `ResourceServer` returns `StatusCode::WouldBlock`, never stalling `EventLoop`.
  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_read_batch(
      std::span<DirectoryEntry> out_entries,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    if (!is_open()) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    if (out_entries.empty() || reached_end_) {
      co_return std::size_t{0U};
    }

    for (;;) {
      std::uint64_t next_cookie = resume_cookie_;
      bool eof_flag = false;
      const auto count_res = try_read_directory_batch_nonblocking_raw(
          handle_.borrow(), resume_cookie_, out_entries, next_cookie, eof_flag);
      if (count_res.has_value()) {
        resume_cookie_ = next_cookie;
        if (eof_flag || count_res.value() == 0U) {
          reached_end_ = true;
        }
        co_return count_res.value();
      }
      if (count_res.error().code() == foundation::StatusCode::Interrupted) {
        continue;
      }
      if (count_res.error().code() != foundation::StatusCode::WouldBlock &&
          count_res.error().code() != foundation::StatusCode::Busy) {
        co_return foundation::unexpected(count_res.error());
      }

      const auto ready = co_await system::async_wait_handle_once(
          handle_.borrow(), system::SignalMask::channel_readable_or_closed(), deadline, executor);
      if (!ready.has_value()) {
        co_return foundation::unexpected(ready.error());
      }
    }
  }

  [[nodiscard]] DirectoryIterator begin() noexcept {
    iteration_error_ = foundation::Status::ok();
    return DirectoryIterator{is_open() ? this : nullptr};
  }

  [[nodiscard]] DirectoryIterator end() noexcept { return DirectoryIterator{}; }

  // --- Static directory & namespace mutation operations ---

  [[nodiscard]] static foundation::Status create_directory(
      const Path& directory_path,
      PermissionMask permissions = PermissionMask::default_directory()) noexcept;

  // Iteratively creates all missing ancestor directories along an absolute normalized `Path`.
  [[nodiscard]] static foundation::Status create_directories_recursive(
      const Path& directory_path,
      PermissionMask permissions = PermissionMask::default_directory()) noexcept {
    const auto normalized_res = directory_path.normalize();
    if (!normalized_res.has_value()) {
      return normalized_res.error();
    }
    const Path& norm = normalized_res.value();
    if (!norm.is_absolute()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (norm.is_root()) {
      return foundation::Status::ok();
    }

    foundation::StaticString<Path::kMaxPathBytes> prefix{};
    for (std::string_view segment : norm) {
      if (!prefix.append_char('/') || !prefix.append(segment)) {
        return foundation::StatusCode::PathTooLong;
      }
      const auto step_path = Path::parse(prefix.view());
      if (!step_path.has_value()) {
        return step_path.error();
      }
      const foundation::Status st = create_directory(step_path.value(), permissions);
      if (!st.is_ok() && st.code() != foundation::StatusCode::AlreadyExists) {
        const auto existing_attr = File::stat_path(step_path.value());
        if (!existing_attr.has_value() || !existing_attr.value().is_directory()) {
          return st;
        }
      }
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] static foundation::Expected<bool> exists(const Path& target_path) noexcept {
    const auto attr = File::stat_path(target_path, true);
    if (attr.has_value()) {
      return true;
    }
    if (attr.error().code() == foundation::StatusCode::NotFound) {
      return false;
    }
    return foundation::unexpected(attr.error());
  }

  [[nodiscard]] static foundation::Status remove_file(const Path& file_path) noexcept;

  [[nodiscard]] static foundation::Status remove_empty_directory(
      const Path& directory_path) noexcept;

  [[nodiscard]] static foundation::Status rename(const Path& source_path,
                                                 const Path& destination_path) noexcept;

  [[nodiscard]] static foundation::Status sync_directory(const Path& directory_path) noexcept;

 private:
  [[nodiscard]] static foundation::Expected<std::size_t> read_directory_batch_raw(
      system::BorrowedHandle dir_handle, std::uint64_t resume_cookie,
      std::span<DirectoryEntry> out_entries, std::uint64_t& out_next_cookie,
      bool& out_reached_end) noexcept;

  [[nodiscard]] static foundation::Expected<std::size_t> try_read_directory_batch_nonblocking_raw(
      system::BorrowedHandle dir_handle, std::uint64_t resume_cookie,
      std::span<DirectoryEntry> out_entries, std::uint64_t& out_next_cookie,
      bool& out_reached_end) noexcept;

  system::DescriptorHandle handle_{};
  Path path_{};
  std::array<DirectoryEntry, kBatchPrefetchEntries> batch_cache_{};
  std::size_t batch_index_{0U};
  std::size_t batch_count_{0U};
  std::uint64_t resume_cookie_{0ULL};
  bool reached_end_{false};
  foundation::Status iteration_error_{foundation::Status::ok()};
};

}  // namespace gbx::api::storage
