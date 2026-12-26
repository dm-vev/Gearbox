/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiStorage
 * File:   VolumeManager.hpp
 *
 * Layer 2 VFS file, directory, path, locking, and key-value storage API header for volume manager.
 * Primary types: MountIdTag, VolumeHealth, MountBindMode, MountFlag.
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
#include "gbx/Api/Storage/FileSystemWatcher.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/Storage/SystemDirectories.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/Process.hpp"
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

struct MountIdTag {};
using MountId = foundation::StrongId<MountIdTag, std::uint32_t>;

enum class VolumeHealth : std::uint8_t {
  Unmounted = 0,
  Healthy = 1,
  ReadOnlyDegraded = 2,
  DirtyNeedsCheck = 3,
  SafeEjectReady = 4,
  UsbMassStorageExported = 5,
  SurpriseRemoved = 6,
  HardwareIoFault = 7,
};

// Per-process namespace and Plan 9-style union directory binding modes matching `GbxMountBindMode`.
enum class MountBindMode : std::uint8_t {
  Replace = 0,
  UnionBefore = 1,
  UnionAfter = 2,
  UnionCreateHere = 3,
};

enum class MountFlag : std::uint32_t {
  None = 0U,
  ReadOnly = (1U << 0),
  NoExecute = (1U << 1),
  NoDevices = (1U << 2),
  Synchronous = (1U << 3),
  DomainIsolated = (1U << 4),
  UnionCreateEligible = (1U << 5),
  RemovableMedia = (1U << 6),
};

using MountFlags = foundation::Flags<MountFlag>;

[[nodiscard]] constexpr MountFlags operator|(MountFlag lhs, MountFlag rhs) noexcept {
  return MountFlags{lhs} | MountFlags{rhs};
}

// Unmount behavior flags matching frozen `GbxUnmountFlags` (`Mount.h:39-42`).
enum class UnmountFlag : std::uint32_t {
  Graceful = 0U,
  DetachLazy = (1U << 0),
  ForceSurpriseRemoval = (1U << 1),
};

using UnmountFlags = foundation::Flags<UnmountFlag>;

[[nodiscard]] constexpr UnmountFlags operator|(UnmountFlag lhs, UnmountFlag rhs) noexcept {
  return UnmountFlags{lhs} | UnmountFlags{rhs};
}

// Capacity, cluster geometry, media generation, and filesystem driver snapshot for a mounted volume.
struct FileSystemUsageStats {
  static constexpr std::size_t kMaxFsTypeNameBytes = 23U;

  FileSystemDeviceId device_id{};
  std::uint64_t total_bytes{0ULL};
  std::uint64_t free_bytes{0ULL};
  std::uint64_t available_bytes{0ULL};
  std::uint64_t total_nodes{0ULL};
  std::uint64_t free_nodes{0ULL};
  std::uint32_t block_size_bytes{512U};
  std::uint32_t cluster_size_bytes{4096U};
  MountFlags mount_flags{};
  MediaGeneration media_generation{};
  std::uint32_t max_name_bytes{63U};
  VolumeHealth health{VolumeHealth::Unmounted};
  foundation::StaticString<kMaxFsTypeNameBytes> fs_type{};

  [[nodiscard]] constexpr std::uint64_t used_bytes() const noexcept {
    return (total_bytes >= free_bytes) ? (total_bytes - free_bytes) : 0ULL;
  }

  [[nodiscard]] constexpr std::uint32_t used_permille() const noexcept {
    if (total_bytes == 0ULL) {
      return 0U;
    }
    const std::uint64_t used = used_bytes();
    if (used >= total_bytes) {
      return 1000U;
    }
    return static_cast<std::uint32_t>((used * 1000ULL) / total_bytes);
  }

  [[nodiscard]] constexpr bool is_read_only() const noexcept {
    return mount_flags.has(MountFlag::ReadOnly) || health == VolumeHealth::ReadOnlyDegraded;
  }

  [[nodiscard]] constexpr bool is_removable() const noexcept {
    return mount_flags.has(MountFlag::RemovableMedia);
  }
};

// Active mount-table entry snapshot mirroring `GbxMountEntryInfo` (`Mount.h:65-78`).
struct MountEntrySnapshot {
  MountId mount_id{};
  FileSystemDeviceId device_id{};
  MediaGeneration media_generation{};
  MountBindMode bind_mode{MountBindMode::Replace};
  std::uint16_t union_order_index{0U};
  system::SecurityDomainId security_domain_id{};
  MountFlags mount_flags{};
  foundation::StaticString<FileSystemUsageStats::kMaxFsTypeNameBytes> fs_type{};
  Path source_root_path{};
  Path target_mount_path{};

  [[nodiscard]] constexpr bool is_read_only() const noexcept {
    return mount_flags.has(MountFlag::ReadOnly);
  }

  [[nodiscard]] constexpr bool is_removable() const noexcept {
    return mount_flags.has(MountFlag::RemovableMedia);
  }

  [[nodiscard]] constexpr bool is_union_layer() const noexcept {
    return bind_mode != MountBindMode::Replace;
  }
};

// State snapshot of `/sd` exclusive USB-C Mass Storage (MSC) block handoff.
struct UsbMassStorageStatus {
  bool exported_to_usb_host{false};
  bool usb_host_configured{false};
  bool host_modified_blocks{false};
  MediaGeneration fenced_generation{};
  VolumeHealth sd_health{VolumeHealth::Unmounted};
};

struct VolumeMediaEvent {
  VolumeHealth health{VolumeHealth::Unmounted};
  MediaGeneration media_generation{};
  FileSystemDeviceId device_id{};
  foundation::MonotonicTime timestamp{};
  Path mount_point{};
};

// Move-only RAII subscription delivering microSD insertion, safe-eject, USB MSC handoff,
// and surprise-removal transitions.
class MediaEventSubscription {
 public:
  MediaEventSubscription() noexcept : watched_root_(default_sd_mount_path()) {}

  explicit MediaEventSubscription(FileSystemWatcher underlying_watcher) noexcept
      : watcher_(std::move(underlying_watcher)), watched_root_(default_sd_mount_path()) {}

  MediaEventSubscription(FileSystemWatcher underlying_watcher,
                         const Path& watched_root_directory) noexcept
      : watcher_(std::move(underlying_watcher)),
        watched_root_(
            (!watched_root_directory.empty() && watched_root_directory.is_absolute())
                ? watched_root_directory
                : default_sd_mount_path()) {}

  MediaEventSubscription(const MediaEventSubscription&) = delete;
  MediaEventSubscription& operator=(const MediaEventSubscription&) = delete;
  MediaEventSubscription(MediaEventSubscription&&) noexcept = default;
  MediaEventSubscription& operator=(MediaEventSubscription&&) noexcept = default;
  ~MediaEventSubscription() noexcept = default;

  [[nodiscard]] bool is_valid() const noexcept { return watcher_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_valid(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return watcher_.handle(); }
  [[nodiscard]] const Path& watched_root() const noexcept { return watched_root_; }

  [[nodiscard]] foundation::Expected<foundation::Optional<VolumeMediaEvent>> try_next_event()
      const noexcept {
    const auto raw = watcher_.try_next_event();
    if (!raw.has_value()) {
      return foundation::unexpected(raw.error());
    }
    if (!raw.value().has_value()) {
      return foundation::Optional<VolumeMediaEvent>{foundation::kNullOpt};
    }
    return foundation::Optional<VolumeMediaEvent>{translate_watch_event(raw.value().value())};
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<VolumeMediaEvent>> async_next_event(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    const auto raw = co_await watcher_.async_next_event(executor, deadline);
    if (!raw.has_value()) {
      co_return foundation::unexpected(raw.error());
    }
    co_return translate_watch_event(raw.value());
  }

 private:
  [[nodiscard]] static Path default_sd_mount_path() noexcept {
    const auto parsed = Path::parse_normalized(SystemDirectories::kSdRoot);
    return parsed.has_value() ? parsed.value() : Path{};
  }

  [[nodiscard]] Path resolve_event_mount_point(const FileSystemWatchEvent& ev) const noexcept {
    const Path base_root =
        (!watched_root_.empty() && watched_root_.is_absolute()) ? watched_root_
                                                                : default_sd_mount_path();
    const std::string_view rel = ev.relative_path_view();
    if (rel.empty() || rel == ".") {
      return (base_root.view() == "/") ? default_sd_mount_path() : base_root;
    }
    if (rel.front() == '/') {
      const auto abs = Path::parse_normalized(rel);
      if (abs.has_value() && abs.value().is_absolute()) {
        return abs.value();
      }
      return (base_root.view() == "/") ? default_sd_mount_path() : base_root;
    }

    const bool is_mount_lifecycle = (ev.kind == WatchEventKind::Mounted) ||
                                    (ev.kind == WatchEventKind::Unmounted) ||
                                    (ev.kind == WatchEventKind::MediaSurpriseRemoved);
    if (is_mount_lifecycle) {
      // When watching `/` (or a parent mount directory), `relative_path` names the mounted child
      // volume relative to `watched_root_` (e.g. `"sd"` -> `"/sd"`). Resolve it against `base_root`
      // instead of parsing a relative segment directly as a standalone `mount_point`.
      if (base_root.view() == "/" || ev.kind != WatchEventKind::MediaSurpriseRemoved) {
        const auto joined = base_root.join(rel);
        if (joined.has_value() && joined.value().is_absolute() &&
            joined.value().has_prefix(base_root)) {
          return joined.value();
        }
      }
    }
    return (base_root.view() == "/") ? default_sd_mount_path() : base_root;
  }

  [[nodiscard]] VolumeMediaEvent translate_watch_event(
      const FileSystemWatchEvent& ev) const noexcept {
    VolumeMediaEvent out{};
    out.media_generation = ev.media_generation;
    out.device_id = ev.device_id;
    out.timestamp = ev.timestamp;
    out.mount_point = resolve_event_mount_point(ev);
    switch (ev.kind) {
      case WatchEventKind::Mounted:
        out.health = VolumeHealth::Healthy;
        break;
      case WatchEventKind::Unmounted:
        out.health = VolumeHealth::SafeEjectReady;
        break;
      case WatchEventKind::MediaSurpriseRemoved:
        out.health = VolumeHealth::SurpriseRemoved;
        break;
      case WatchEventKind::None:
      case WatchEventKind::Created:
      case WatchEventKind::Modified:
      case WatchEventKind::Deleted:
      case WatchEventKind::Renamed:
        out.health = VolumeHealth::Healthy;
        break;
    }
    return out;
  }

  FileSystemWatcher watcher_{};
  Path watched_root_{};
};

// Client interface querying mounted filesystem statistics, managing namespace bind/union mounts,
// enumerating active mounts, and coordinating safe microSD eject/remount and USB Mass Storage
// exclusive handoff.
class VolumeManager {
 public:
  VolumeManager() = delete;

  [[nodiscard]] static foundation::Expected<FileSystemUsageStats> query_usage(
      const Path& path_on_volume) noexcept;

  [[nodiscard]] static foundation::Expected<FileSystemUsageStats> query_sd_usage() noexcept {
    const auto sd_path = Path::parse_normalized(SystemDirectories::kSdRoot);
    if (!sd_path.has_value()) {
      return foundation::unexpected(sd_path.error());
    }
    return query_usage(sd_path.value());
  }

  // Queries the internal LittleFS flash volume at `/flash` (`StandardDirectory::FlashRoot`),
  // falling back to `/flash/config` only when `/flash` itself is not mounted separately.
  [[nodiscard]] static foundation::Expected<FileSystemUsageStats> query_flash_usage() noexcept {
    const auto flash_root = Path::parse_normalized(SystemDirectories::kFlashRoot);
    if (!flash_root.has_value()) {
      return foundation::unexpected(flash_root.error());
    }
    const auto root_stats = query_usage(flash_root.value());
    if (root_stats.has_value() || root_stats.error().code() != foundation::StatusCode::NotFound) {
      return root_stats;
    }
    const auto config_root = Path::parse_normalized(SystemDirectories::kFlashConfigRoot);
    if (!config_root.has_value()) {
      return foundation::unexpected(config_root.error());
    }
    return query_usage(config_root.value());
  }

  [[nodiscard]] static foundation::Expected<VolumeHealth> query_sd_health() noexcept;

  // Binds an existing VFS directory subtree `source_path` at `target_mount_path` using `bind_mode`
  // (`Replace`, `UnionBefore`, `UnionAfter`, or `UnionCreateHere`) and `mount_flags`
  // (`GbxBindMountRequest`).
  [[nodiscard]] static foundation::Expected<MountId> bind_mount(
      const Path& source_path, const Path& target_mount_path,
      MountBindMode bind_mode = MountBindMode::Replace,
      MountFlags mount_flags = {}) noexcept;

  // Unmounts `target_mount_path` (`UnmountFlag::Graceful`, `DetachLazy`, or `ForceSurpriseRemoval`).
  [[nodiscard]] static foundation::Status unmount(
      const Path& target_mount_path, UnmountFlags flags = {}) noexcept;

  // Enumerates active mount-table entries visible in the caller's `MountNamespace` into
  // `out_entries`, returning the number of populated `MountEntrySnapshot` records.
  [[nodiscard]] static foundation::Expected<std::size_t> enumerate_mounts(
      std::span<MountEntrySnapshot> out_entries) noexcept;

  // Flushes all dirty BlockBufferCache sectors, fences stale `MediaGeneration` handles, and
  // cleanly unmounts `/sd` so the user can pull the microSD card or export it over USB-C MSC
  // with zero FAT/exFAT corruption risk.
  [[nodiscard]] static foundation::Status prepare_safe_sd_eject(
      foundation::Deadline drain_deadline = foundation::Deadline::infinite()) noexcept;

  // Probes `/dev/sd0`, increments `MediaGeneration`, and mounts `/sd` (`mount_read_only` optional).
  [[nodiscard]] static foundation::Expected<MediaGeneration> remount_sd(
      bool mount_read_only = false) noexcept;

  // Flushes dirty buffers, drains active volume pins up to `drain_deadline`, unmounts `/sd`, and
  // hands exclusive block-level ownership of `/dev/sd0` to the USB-C Mass Storage gadget
  // (`VolumeHealth::UsbMassStorageExported`).
  [[nodiscard]] static foundation::Status export_sd_over_usb_mass_storage(
      foundation::Deadline drain_deadline = foundation::Deadline::infinite()) noexcept;

  // Revokes USB-C Mass Storage host block access, invalidates stale block caches, increments
  // `MediaGeneration`, and remounts `/sd` back into the Gearbox6 VFS.
  [[nodiscard]] static foundation::Expected<MediaGeneration> reclaim_sd_from_usb_mass_storage(
      bool mount_read_only = false) noexcept;

  [[nodiscard]] static foundation::Expected<UsbMassStorageStatus>
  query_usb_mass_storage_status() noexcept;

  [[nodiscard]] static foundation::Expected<MediaEventSubscription>
  subscribe_media_events() noexcept;
};

static_assert(static_cast<std::uint8_t>(MountBindMode::Replace) == 0U);
static_assert(static_cast<std::uint8_t>(MountBindMode::UnionBefore) == 1U);
static_assert(static_cast<std::uint8_t>(MountBindMode::UnionAfter) == 2U);
static_assert(static_cast<std::uint8_t>(MountBindMode::UnionCreateHere) == 3U);
static_assert(static_cast<std::uint32_t>(UnmountFlag::DetachLazy) == (1U << 0));
static_assert(static_cast<std::uint32_t>(UnmountFlag::ForceSurpriseRemoval) == (1U << 1));

}  // namespace gbx::api::storage
