/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiStorage
 * File:   FileSystemWatcher.hpp
 *
 * Layer 2 VFS file, directory, path, locking, and key-value storage API header for file system watcher.
 * Primary types: WatchSubscriptionIdTag, WatchEventKind, WatchMaskFlag, WatchEventMask.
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

#include "gbx/Api/Storage/FileAttributes.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/WaitSet.hpp"
#include "gbx/Api/System/WaitSignal.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::storage {

struct WatchSubscriptionIdTag {};
using WatchSubscriptionId = foundation::StrongId<WatchSubscriptionIdTag, std::uint32_t>;

enum class WatchEventKind : std::uint16_t {
  None = 0,
  Created = 1,
  Modified = 2,
  Deleted = 3,
  Renamed = 4,
  Mounted = 5,
  Unmounted = 6,
  MediaSurpriseRemoved = 7,
};

enum class WatchMaskFlag : std::uint32_t {
  None = 0U,
  Created = (1U << 1),
  Modified = (1U << 2),
  Deleted = (1U << 3),
  Renamed = (1U << 4),
  Mounted = (1U << 5),
  Unmounted = (1U << 6),
  MediaSurpriseRemoved = (1U << 7),
};

class WatchEventMask : public foundation::Flags<WatchMaskFlag> {
 public:
  using Base = foundation::Flags<WatchMaskFlag>;
  using Base::Base;

  constexpr WatchEventMask() noexcept = default;
  constexpr WatchEventMask(Base base_flags) noexcept : Base(base_flags) {}

  static constexpr WatchMaskFlag None = WatchMaskFlag::None;
  static constexpr WatchMaskFlag Created = WatchMaskFlag::Created;
  static constexpr WatchMaskFlag Modified = WatchMaskFlag::Modified;
  static constexpr WatchMaskFlag Deleted = WatchMaskFlag::Deleted;
  static constexpr WatchMaskFlag Renamed = WatchMaskFlag::Renamed;
  static constexpr WatchMaskFlag Mounted = WatchMaskFlag::Mounted;
  static constexpr WatchMaskFlag Unmounted = WatchMaskFlag::Unmounted;
  static constexpr WatchMaskFlag MediaSurpriseRemoved = WatchMaskFlag::MediaSurpriseRemoved;

  [[nodiscard]] static constexpr WatchEventMask directory_mutations() noexcept {
    return WatchEventMask{WatchMaskFlag::Created} | WatchEventMask{WatchMaskFlag::Modified} |
           WatchEventMask{WatchMaskFlag::Deleted} | WatchEventMask{WatchMaskFlag::Renamed} |
           WatchEventMask{WatchMaskFlag::MediaSurpriseRemoved};
  }

  [[nodiscard]] static constexpr WatchEventMask mount_lifecycle() noexcept {
    return WatchEventMask{WatchMaskFlag::Mounted} | WatchEventMask{WatchMaskFlag::Unmounted} |
           WatchEventMask{WatchMaskFlag::MediaSurpriseRemoved};
  }

  [[nodiscard]] static constexpr WatchEventMask all_events() noexcept {
    return directory_mutations() | mount_lifecycle();
  }

  [[nodiscard]] constexpr WatchEventMask operator|(WatchEventMask rhs) const noexcept {
    return WatchEventMask{static_cast<Base>(*this) | static_cast<Base>(rhs)};
  }

  [[nodiscard]] constexpr WatchEventMask operator&(WatchEventMask rhs) const noexcept {
    return WatchEventMask{static_cast<Base>(*this) & static_cast<Base>(rhs)};
  }

  [[nodiscard]] constexpr bool operator==(const WatchEventMask&) const noexcept = default;
};

[[nodiscard]] constexpr WatchEventMask operator|(WatchMaskFlag lhs, WatchMaskFlag rhs) noexcept {
  return WatchEventMask{lhs} | WatchEventMask{rhs};
}

// Fixed-size zero-heap filesystem change or removable-media notification record.
struct FileSystemWatchEvent {
  static constexpr std::size_t kMaxRelativePathBytes = 127U;

  WatchSubscriptionId subscription_id{};
  WatchEventKind kind{WatchEventKind::None};
  NodeKind node_kind{NodeKind::Unknown};
  FileSystemDeviceId device_id{};
  MediaGeneration media_generation{};
  std::uint32_t rename_cookie{0U};
  VirtualNodeId node_id{};
  foundation::MonotonicTime timestamp{};
  foundation::StaticString<kMaxRelativePathBytes> relative_path{};

  [[nodiscard]] std::string_view relative_path_view() const noexcept {
    return relative_path.view();
  }

  [[nodiscard]] constexpr bool is_media_removal() const noexcept {
    return kind == WatchEventKind::MediaSurpriseRemoved || kind == WatchEventKind::Unmounted;
  }
};

// Move-only RAII kernel VFS change observer multiplexed natively with `WaitSet` / `EventLoop`.
class FileSystemWatcher {
 public:
  FileSystemWatcher() noexcept = default;
  explicit FileSystemWatcher(system::DescriptorHandle watch_handle) noexcept
      : handle_(std::move(watch_handle)) {}

  FileSystemWatcher(const FileSystemWatcher&) = delete;
  FileSystemWatcher& operator=(const FileSystemWatcher&) = delete;
  FileSystemWatcher(FileSystemWatcher&&) noexcept = default;
  FileSystemWatcher& operator=(FileSystemWatcher&&) noexcept = default;
  ~FileSystemWatcher() noexcept = default;

  [[nodiscard]] static foundation::Expected<FileSystemWatcher> create() noexcept;

  [[nodiscard]] bool is_valid() const noexcept { return handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_valid(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return handle_.borrow(); }

  // Subscribes to changes inside `directory_path` matching `event_mask`.
  [[nodiscard]] foundation::Expected<WatchSubscriptionId> watch_directory(
      const Path& directory_path,
      WatchEventMask event_mask = WatchEventMask::all_events()) const noexcept;

  [[nodiscard]] foundation::Status unwatch(WatchSubscriptionId subscription_id) const noexcept;

  // Reads up to `out_events.size()` queued notifications up to `deadline`.
  [[nodiscard]] foundation::Expected<std::size_t> read_events(
      std::span<FileSystemWatchEvent> out_events,
      foundation::Deadline deadline = foundation::Deadline::immediate()) const noexcept;

  [[nodiscard]] foundation::Expected<foundation::Optional<FileSystemWatchEvent>> try_next_event()
      const noexcept {
    FileSystemWatchEvent single{};
    const auto count_res = read_events(std::span<FileSystemWatchEvent>{&single, 1U},
                                       foundation::Deadline::immediate());
    if (!count_res.has_value()) {
      if (count_res.error().code() == foundation::StatusCode::TimedOut ||
          count_res.error().code() == foundation::StatusCode::QueueEmpty ||
          count_res.error().code() == foundation::StatusCode::WouldBlock) {
        return foundation::Optional<FileSystemWatchEvent>{foundation::kNullOpt};
      }
      return foundation::unexpected(count_res.error());
    }
    if (count_res.value() == 0U) {
      return foundation::Optional<FileSystemWatchEvent>{foundation::kNullOpt};
    }
    return foundation::Optional<FileSystemWatchEvent>{single};
  }

  // C++20 coroutine awaiting the next filesystem or microSD hot-unplug watch event.
  [[nodiscard]] coroutines::Task<foundation::Expected<FileSystemWatchEvent>> async_next_event(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_valid()) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }

    for (;;) {
      const auto immediate = try_next_event();
      if (!immediate.has_value()) {
        co_return foundation::unexpected(immediate.error());
      }
      if (immediate.value().has_value()) {
        co_return immediate.value().value();
      }

      const auto ready = co_await system::async_wait_handle_once(
          handle_.borrow(), system::SignalMask::channel_readable_or_closed(), deadline, executor);
      if (!ready.has_value()) {
        co_return foundation::unexpected(ready.error());
      }
    }
  }

 private:
  system::DescriptorHandle handle_{};
};

}  // namespace gbx::api::storage
