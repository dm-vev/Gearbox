/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiStorage
 * File:   DirectoryEntry.hpp
 *
 * Layer 2 VFS file, directory, path, locking, and key-value storage API header for directory entry.
 * Primary types: DirectoryEntryFlag, DirectoryEntry.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Api/Storage/FileAttributes.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/StaticString.hpp"

namespace gbx::api::storage {

enum class DirectoryEntryFlag : std::uint32_t {
  None = 0U,
  MountPoint = (1U << 0),
  UnionShadowed = (1U << 1),
  Hidden = (1U << 2),
};

using DirectoryEntryFlags = foundation::Flags<DirectoryEntryFlag>;

[[nodiscard]] constexpr DirectoryEntryFlags operator|(DirectoryEntryFlag lhs,
                                                      DirectoryEntryFlag rhs) noexcept {
  return DirectoryEntryFlags{lhs} | DirectoryEntryFlags{rhs};
}

// Single UTF-8 directory entry record returned during `Directory` enumeration.
class DirectoryEntry {
 public:
  static constexpr std::size_t kMaxEntryNameBytes = 63U;

  DirectoryEntry() noexcept = default;

  DirectoryEntry(std::string_view basename, NodeKind entry_kind, std::uint64_t byte_size = 0ULL,
                 std::uint64_t modified_wall_nanoseconds = 0ULL,
                 DirectoryEntryFlags entry_flags = {},
                 FileSystemDeviceId dev_id = {}, VirtualNodeId vnode_id = {},
                 std::uint64_t next_resume_cookie = 0ULL) noexcept
      : device_id_(dev_id),
        node_id_(vnode_id),
        resume_cookie_(next_resume_cookie),
        size_bytes_(byte_size),
        modified_utc_ns_(modified_wall_nanoseconds),
        kind_(entry_kind),
        flags_(entry_flags) {
    (void)name_.assign(basename);
  }

  [[nodiscard]] std::string_view name() const noexcept { return name_.view(); }
  [[nodiscard]] const char* c_str() const noexcept { return name_.c_str(); }
  [[nodiscard]] NodeKind kind() const noexcept { return kind_; }
  [[nodiscard]] std::uint64_t size_bytes() const noexcept { return size_bytes_; }
  [[nodiscard]] std::uint64_t modified_utc_ns() const noexcept { return modified_utc_ns_; }

  [[nodiscard]] system::UtcTimestamp modified_utc() const noexcept {
    constexpr std::uint64_t kNsPerSec = 1'000'000'000ULL;
    const auto secs = static_cast<std::int64_t>(modified_utc_ns_ / kNsPerSec);
    const auto rem_ns = static_cast<std::int64_t>(modified_utc_ns_ % kNsPerSec);
    return system::UtcTimestamp::from_components_normalized(secs, rem_ns);
  }

  [[nodiscard]] FileSystemDeviceId device_id() const noexcept { return device_id_; }
  [[nodiscard]] VirtualNodeId node_id() const noexcept { return node_id_; }
  [[nodiscard]] std::uint64_t resume_cookie() const noexcept { return resume_cookie_; }
  [[nodiscard]] DirectoryEntryFlags entry_flags() const noexcept { return flags_; }

  [[nodiscard]] bool is_hidden() const noexcept {
    const std::string_view sv = name_.view();
    return flags_.has(DirectoryEntryFlag::Hidden) || (!sv.empty() && sv.front() == '.');
  }

  [[nodiscard]] bool is_mount_point() const noexcept {
    return flags_.has(DirectoryEntryFlag::MountPoint);
  }

  [[nodiscard]] bool is_union_shadowed() const noexcept {
    return flags_.has(DirectoryEntryFlag::UnionShadowed);
  }

  [[nodiscard]] bool is_regular_file() const noexcept { return kind_ == NodeKind::RegularFile; }
  [[nodiscard]] bool is_directory() const noexcept { return kind_ == NodeKind::Directory; }
  [[nodiscard]] bool is_symbolic_link() const noexcept { return kind_ == NodeKind::SymbolicLink; }
  [[nodiscard]] bool is_service_node() const noexcept { return kind_ == NodeKind::ServiceNode; }

  // Joins this entry's basename onto `parent_directory` (rejecting any `.`, `..`, or `/` injection).
  [[nodiscard]] foundation::Expected<Path> full_path_under(
      const Path& parent_directory) const noexcept {
    return parent_directory.join_single_component(name_.view());
  }

 private:
  FileSystemDeviceId device_id_{};
  VirtualNodeId node_id_{};
  std::uint64_t resume_cookie_{0ULL};
  std::uint64_t size_bytes_{0ULL};
  std::uint64_t modified_utc_ns_{0ULL};
  NodeKind kind_{NodeKind::Unknown};
  DirectoryEntryFlags flags_{};
  foundation::StaticString<kMaxEntryNameBytes> name_{};
};

}  // namespace gbx::api::storage
