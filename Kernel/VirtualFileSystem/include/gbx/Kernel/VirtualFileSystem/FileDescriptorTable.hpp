/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Virtual File System)
 * Module: GbxKernelVfs
 * File:   FileDescriptorTable.hpp
 *
 * Per-process file descriptor table mapping compact integer indices to shared
 * OpenFileDescription kernel objects with CloseOnSpawn inheritance control and
 * automatic lock release on descriptor teardown.
 */

#pragma once

#include <array>
#include <cstddef>
#include <utility>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/ReferenceCounted.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/VfsTypes.h"
#include "gbx/Kernel/VirtualFileSystem/OpenFileDescription.hpp"

namespace gbx::kernel::virtual_file_system {

/// Per-Process file descriptor table mapping compact integers [0 .. kMaxDescriptors - 1] to
/// shared OpenFileDescription objects with per-descriptor CloseOnSpawn inheritance control.
class FileDescriptorTable {
 public:
  static constexpr std::size_t kMaxDescriptors = 64;

  constexpr FileDescriptorTable() noexcept = default;
  FileDescriptorTable(const FileDescriptorTable&) = delete;
  FileDescriptorTable& operator=(const FileDescriptorTable&) = delete;

  [[nodiscard]] foundation::Expected<GbxFileDescriptor> allocate(
      foundation::ReferencePointer<OpenFileDescription> description, bool close_on_spawn = false,
      GbxFileDescriptor minimum_fd = 0) noexcept {
    if (!description || minimum_fd < 0 ||
        static_cast<std::size_t>(minimum_fd) >= kMaxDescriptors) {
      return foundation::Status{foundation::StatusCode::InvalidArgument};
    }

    foundation::ScopedLock guard(lock_);
    return allocate_from_locked(std::move(description), close_on_spawn,
                                static_cast<std::size_t>(minimum_fd));
  }

  [[nodiscard]] foundation::Expected<foundation::ReferencePointer<OpenFileDescription>> resolve(
      GbxFileDescriptor fd) const noexcept {
    if (fd < 0 || static_cast<std::size_t>(fd) >= kMaxDescriptors) {
      return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    foundation::ScopedLock guard(lock_);
    const DescriptorEntry& slot = slots_[static_cast<std::size_t>(fd)];
    if (!slot.occupied || !slot.description) {
      return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    return slot.description;
  }

  [[nodiscard]] foundation::Expected<GbxFileDescriptor> duplicate(
      GbxFileDescriptor source_fd, bool close_on_spawn = false,
      GbxFileDescriptor minimum_fd = 0) noexcept {
    if (source_fd < 0 || static_cast<std::size_t>(source_fd) >= kMaxDescriptors ||
        minimum_fd < 0 || static_cast<std::size_t>(minimum_fd) >= kMaxDescriptors) {
      return foundation::Status{foundation::StatusCode::InvalidArgument};
    }

    foundation::ScopedLock guard(lock_);
    const DescriptorEntry& src = slots_[static_cast<std::size_t>(source_fd)];
    if (!src.occupied || !src.description) {
      return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    foundation::ReferencePointer<OpenFileDescription> retained = src.description;
    return allocate_from_locked(std::move(retained), close_on_spawn,
                                static_cast<std::size_t>(minimum_fd));
  }

  [[nodiscard]] foundation::Expected<GbxFileDescriptor> duplicate_to(
      GbxFileDescriptor source_fd, GbxFileDescriptor target_fd, bool close_on_spawn = false,
      GbxProcessId owner_process_id = 0) noexcept {
    if (source_fd < 0 || static_cast<std::size_t>(source_fd) >= kMaxDescriptors ||
        target_fd < 0 || static_cast<std::size_t>(target_fd) >= kMaxDescriptors) {
      return foundation::Status{foundation::StatusCode::InvalidArgument};
    }

    foundation::ReferencePointer<OpenFileDescription> displaced{};
    {
      foundation::ScopedLock guard(lock_);
      const DescriptorEntry& src = slots_[static_cast<std::size_t>(source_fd)];
      if (!src.occupied || !src.description) {
        return foundation::Status{foundation::StatusCode::InvalidHandle};
      }
      if (source_fd == target_fd) {
        slots_[static_cast<std::size_t>(target_fd)].close_on_spawn = close_on_spawn;
        return target_fd;
      }

      DescriptorEntry& dst = slots_[static_cast<std::size_t>(target_fd)];
      if (dst.occupied) {
        displaced = std::move(dst.description);
      } else {
        ++active_count_;
      }
      dst.description = src.description;
      dst.close_on_spawn = close_on_spawn;
      dst.occupied = true;
    }

    if (displaced && owner_process_id != 0U) {
      displaced->release_process_locks_on_descriptor_close(owner_process_id);
    }
    return target_fd;
  }

  [[nodiscard]] foundation::Status set_close_on_spawn(GbxFileDescriptor fd,
                                                      bool close_on_spawn) noexcept {
    if (fd < 0 || static_cast<std::size_t>(fd) >= kMaxDescriptors) {
      return foundation::StatusCode::InvalidHandle;
    }
    foundation::ScopedLock guard(lock_);
    DescriptorEntry& slot = slots_[static_cast<std::size_t>(fd)];
    if (!slot.occupied) {
      return foundation::StatusCode::InvalidHandle;
    }
    slot.close_on_spawn = close_on_spawn;
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Expected<bool> is_close_on_spawn(GbxFileDescriptor fd) const noexcept {
    if (fd < 0 || static_cast<std::size_t>(fd) >= kMaxDescriptors) {
      return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    foundation::ScopedLock guard(lock_);
    const DescriptorEntry& slot = slots_[static_cast<std::size_t>(fd)];
    if (!slot.occupied) {
      return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    return slot.close_on_spawn;
  }

  [[nodiscard]] foundation::Status close(GbxFileDescriptor fd,
                                         GbxProcessId owner_process_id = 0) noexcept {
    if (fd < 0 || static_cast<std::size_t>(fd) >= kMaxDescriptors) {
      return foundation::StatusCode::InvalidHandle;
    }

    foundation::ReferencePointer<OpenFileDescription> closing{};
    {
      foundation::ScopedLock guard(lock_);
      DescriptorEntry& slot = slots_[static_cast<std::size_t>(fd)];
      if (!slot.occupied) {
        return foundation::StatusCode::InvalidHandle;
      }
      closing = std::move(slot.description);
      slot.occupied = false;
      slot.close_on_spawn = false;
      if (active_count_ > 0) {
        --active_count_;
      }
    }

    if (closing && owner_process_id != 0U) {
      closing->release_process_locks_on_descriptor_close(owner_process_id);
    }
    return foundation::Status::ok();
  }

  std::size_t close_on_spawn_cleanup(GbxProcessId owner_process_id = 0) noexcept {
    std::array<foundation::ReferencePointer<OpenFileDescription>, kMaxDescriptors> reaped{};
    std::size_t reaped_count = 0;

    {
      foundation::ScopedLock guard(lock_);
      for (std::size_t i = 0; i < kMaxDescriptors; ++i) {
        DescriptorEntry& slot = slots_[i];
        if (slot.occupied && slot.close_on_spawn) {
          reaped[reaped_count++] = std::move(slot.description);
          slot.occupied = false;
          slot.close_on_spawn = false;
          if (active_count_ > 0) {
            --active_count_;
          }
        }
      }
    }

    for (std::size_t i = 0; i < reaped_count; ++i) {
      if (reaped[i] && owner_process_id != 0U) {
        reaped[i]->release_process_locks_on_descriptor_close(owner_process_id);
      }
    }
    return reaped_count;
  }

  void clone_inheritable_for_spawn(FileDescriptorTable& child_table) const noexcept {
    child_table.close_all();
    foundation::ScopedLock src_guard(lock_);
    foundation::ScopedLock dst_guard(child_table.lock_);
    for (std::size_t i = 0; i < kMaxDescriptors; ++i) {
      const DescriptorEntry& src = slots_[i];
      if (src.occupied && !src.close_on_spawn && src.description) {
        child_table.slots_[i].description = src.description;
        child_table.slots_[i].close_on_spawn = false;
        child_table.slots_[i].occupied = true;
        ++child_table.active_count_;
      }
    }
  }

  void close_all(GbxProcessId owner_process_id = 0) noexcept {
    std::array<foundation::ReferencePointer<OpenFileDescription>, kMaxDescriptors> reaped{};
    std::size_t reaped_count = 0;
    {
      foundation::ScopedLock guard(lock_);
      for (std::size_t i = 0; i < kMaxDescriptors; ++i) {
        if (slots_[i].occupied) {
          reaped[reaped_count++] = std::move(slots_[i].description);
          slots_[i].occupied = false;
          slots_[i].close_on_spawn = false;
        }
      }
      active_count_ = 0;
    }

    for (std::size_t i = 0; i < reaped_count; ++i) {
      if (reaped[i] && owner_process_id != 0U) {
        reaped[i]->release_process_locks_on_descriptor_close(owner_process_id);
      }
    }
  }

  [[nodiscard]] std::size_t active_count() const noexcept {
    foundation::ScopedLock guard(lock_);
    return active_count_;
  }

 private:
  struct DescriptorEntry {
    foundation::ReferencePointer<OpenFileDescription> description{};
    bool close_on_spawn{false};
    bool occupied{false};
  };

  [[nodiscard]] foundation::Expected<GbxFileDescriptor> allocate_from_locked(
      foundation::ReferencePointer<OpenFileDescription> description, bool close_on_spawn,
      std::size_t start_index) noexcept {
    for (std::size_t i = start_index; i < kMaxDescriptors; ++i) {
      if (!slots_[i].occupied) {
        slots_[i].description = std::move(description);
        slots_[i].close_on_spawn = close_on_spawn;
        slots_[i].occupied = true;
        ++active_count_;
        return static_cast<GbxFileDescriptor>(i);
      }
    }
    return foundation::Status{foundation::StatusCode::HandleTableExhausted};
  }

  mutable foundation::SpinLock lock_{};
  std::array<DescriptorEntry, kMaxDescriptors> slots_{};
  std::size_t active_count_{0};
};

}  // namespace gbx::kernel::virtual_file_system
