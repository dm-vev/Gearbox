/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiStorage
 * File:   OpenOptions.hpp
 *
 * Layer 2 VFS file, directory, path, locking, and key-value storage API header for open options.
 * Primary types: OpenFlag, OpenOptions.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>

#include "gbx/Api/Storage/FileAttributes.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::storage {

// Bitmask controlling file open access, creation, durability, and handle inheritance semantics.
enum class OpenFlag : std::uint32_t {
  None = 0U,
  Read = (1U << 0),
  Write = (1U << 1),
  Execute = (1U << 2),
  Create = (1U << 3),
  Exclusive = (1U << 4),
  Truncate = (1U << 5),
  Append = (1U << 6),
  DirectoryOnly = (1U << 7),
  NoFollowSymlinks = (1U << 8),
  NonBlocking = (1U << 9),
  SyncData = (1U << 10),
  CloseOnSpawn = (1U << 11),
  DirectIo = (1U << 12),
};

using OpenFlags = foundation::Flags<OpenFlag>;

[[nodiscard]] constexpr OpenFlags operator|(OpenFlag lhs, OpenFlag rhs) noexcept {
  return OpenFlags{lhs} | OpenFlags{rhs};
}

// Fluent `OpenOptions` builder configuring `File::open` with capability-safe defaults
// (`close_on_spawn(true)` by default so open descriptors never leak across child spawns).
class OpenOptions {
 public:
  constexpr OpenOptions() noexcept : open_flags_(OpenFlag::CloseOnSpawn) {}

  [[nodiscard]] static constexpr OpenOptions read_only() noexcept {
    OpenOptions opts{};
    opts.read(true);
    return opts;
  }

  [[nodiscard]] static constexpr OpenOptions write_create_truncate() noexcept {
    OpenOptions opts{};
    opts.write(true).create(true).truncate(true);
    return opts;
  }

  [[nodiscard]] static constexpr OpenOptions read_write_create() noexcept {
    OpenOptions opts{};
    opts.read(true).write(true).create(true);
    return opts;
  }

  [[nodiscard]] static constexpr OpenOptions append_create() noexcept {
    OpenOptions opts{};
    opts.write(true).create(true).append(true);
    return opts;
  }

  constexpr OpenOptions& read(bool enable = true) noexcept {
    return update_flag(OpenFlag::Read, enable);
  }

  constexpr OpenOptions& write(bool enable = true) noexcept {
    return update_flag(OpenFlag::Write, enable);
  }

  constexpr OpenOptions& execute(bool enable = true) noexcept {
    return update_flag(OpenFlag::Execute, enable);
  }

  constexpr OpenOptions& create(bool enable = true) noexcept {
    return update_flag(OpenFlag::Create, enable);
  }

  // Fails with `StatusCode::AlreadyExists` if the target path already exists (`Create | Exclusive`).
  constexpr OpenOptions& create_new(bool enable = true) noexcept {
    if (enable) {
      open_flags_.set(OpenFlag::Write);
      open_flags_.set(OpenFlag::Create);
      open_flags_.set(OpenFlag::Exclusive);
    } else {
      open_flags_.clear(OpenFlag::Exclusive);
    }
    return *this;
  }

  constexpr OpenOptions& truncate(bool enable = true) noexcept {
    return update_flag(OpenFlag::Truncate, enable);
  }

  constexpr OpenOptions& append(bool enable = true) noexcept {
    return update_flag(OpenFlag::Append, enable);
  }

  constexpr OpenOptions& sync_data(bool enable = true) noexcept {
    return update_flag(OpenFlag::SyncData, enable);
  }

  constexpr OpenOptions& direct_io(bool enable = true) noexcept {
    return update_flag(OpenFlag::DirectIo, enable);
  }

  constexpr OpenOptions& close_on_spawn(bool enable = true) noexcept {
    return update_flag(OpenFlag::CloseOnSpawn, enable);
  }

  constexpr OpenOptions& no_follow_symlinks(bool enable = true) noexcept {
    return update_flag(OpenFlag::NoFollowSymlinks, enable);
  }

  constexpr OpenOptions& non_blocking(bool enable = true) noexcept {
    return update_flag(OpenFlag::NonBlocking, enable);
  }

  constexpr OpenOptions& directory_only(bool enable = true) noexcept {
    return update_flag(OpenFlag::DirectoryOnly, enable);
  }

  constexpr OpenOptions& creation_permissions(PermissionMask mode) noexcept {
    creation_permissions_ = mode;
    return *this;
  }

  [[nodiscard]] constexpr OpenFlags flag_set() const noexcept { return open_flags_; }
  [[nodiscard]] constexpr PermissionMask creation_permissions() const noexcept {
    return creation_permissions_;
  }

  [[nodiscard]] constexpr bool has_read() const noexcept { return open_flags_.has(OpenFlag::Read); }
  [[nodiscard]] constexpr bool has_write() const noexcept {
    return open_flags_.has(OpenFlag::Write);
  }

  // Validates open flag combinations before crossing the VFS Call Gate.
  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    const bool any_access = open_flags_.has(OpenFlag::Read) || open_flags_.has(OpenFlag::Write) ||
                            open_flags_.has(OpenFlag::Execute) ||
                            open_flags_.has(OpenFlag::DirectoryOnly);
    if (!any_access) {
      return foundation::StatusCode::InvalidArgument;
    }
    if ((open_flags_.has(OpenFlag::Create) || open_flags_.has(OpenFlag::Truncate) ||
         open_flags_.has(OpenFlag::Append)) &&
        !open_flags_.has(OpenFlag::Write)) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (open_flags_.has(OpenFlag::Exclusive) && !open_flags_.has(OpenFlag::Create)) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (open_flags_.has(OpenFlag::Truncate) && open_flags_.has(OpenFlag::Append)) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (open_flags_.has(OpenFlag::DirectoryOnly) && open_flags_.has(OpenFlag::Write)) {
      return foundation::StatusCode::IsDirectory;
    }
    return foundation::Status::ok();
  }

 private:
  constexpr OpenOptions& update_flag(OpenFlag bit, bool enable) noexcept {
    if (enable) {
      open_flags_.set(bit);
    } else {
      open_flags_.clear(bit);
    }
    return *this;
  }

  OpenFlags open_flags_{};
  PermissionMask creation_permissions_{PermissionMask::default_file()};
};

static_assert(OpenOptions::read_only().validate().is_ok());
static_assert(OpenOptions::write_create_truncate().validate().is_ok());
static_assert(!OpenOptions{}.truncate(true).validate().is_ok());
static_assert(!OpenOptions{}.write(true).truncate(true).append(true).validate().is_ok());

}  // namespace gbx::api::storage
