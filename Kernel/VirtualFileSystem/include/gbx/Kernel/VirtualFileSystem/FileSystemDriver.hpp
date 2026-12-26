/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Virtual File System)
 * Module: GbxKernelVfs
 * File:   FileSystemDriver.hpp
 *
 * Filesystem driver factory interface and zero-heap kernel driver registry.
 * Validates block-device requirements, assigns unique device IDs, and
 * dispatches mount calls under SpinLock protection.
 */

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <string_view>
#include <utility>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/ReferenceCounted.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Kernel/VirtualFileSystem/Superblock.hpp"

namespace gbx::kernel::virtual_file_system {

/// Factory interface implemented by each registered VFS filesystem driver.
class IFileSystemDriver {
 public:
  virtual ~IFileSystemDriver() = default;

  [[nodiscard]] virtual FileSystemKind kind() const noexcept = 0;
  [[nodiscard]] virtual std::string_view type_name() const noexcept {
    return file_system_kind_name(kind());
  }
  [[nodiscard]] virtual bool requires_block_device() const noexcept = 0;

  [[nodiscard]] virtual foundation::Expected<foundation::ReferencePointer<Superblock>> mount(
      const MountInstanceParameters& parameters, const OperationCallerContext& caller) noexcept = 0;
};

/// Zero-heap kernel registry and mount factory for registered filesystem drivers.
class FileSystemDriverRegistry {
 public:
  static constexpr std::size_t kMaxDrivers = 12;

  constexpr FileSystemDriverRegistry() noexcept = default;
  FileSystemDriverRegistry(const FileSystemDriverRegistry&) = delete;
  FileSystemDriverRegistry& operator=(const FileSystemDriverRegistry&) = delete;

  [[nodiscard]] foundation::Status register_driver(IFileSystemDriver& driver) noexcept {
    foundation::ScopedLock guard(lock_);
    const std::string_view name = driver.type_name();
    if (name.empty()) {
      return foundation::StatusCode::InvalidArgument;
    }
    for (std::size_t i = 0; i < count_; ++i) {
      if (drivers_[i]->kind() == driver.kind() || drivers_[i]->type_name() == name) {
        return foundation::StatusCode::AlreadyExists;
      }
    }
    if (count_ >= kMaxDrivers) {
      return foundation::StatusCode::QuotaExceeded;
    }
    drivers_[count_++] = &driver;
    return foundation::Status::ok();
  }

  [[nodiscard]] IFileSystemDriver* find_by_kind(FileSystemKind kind) const noexcept {
    foundation::ScopedLock guard(lock_);
    for (std::size_t i = 0; i < count_; ++i) {
      if (drivers_[i]->kind() == kind) {
        return drivers_[i];
      }
    }
    return nullptr;
  }

  [[nodiscard]] IFileSystemDriver* find_by_name(std::string_view fs_type_name) const noexcept {
    foundation::ScopedLock guard(lock_);
    for (std::size_t i = 0; i < count_; ++i) {
      if (drivers_[i]->type_name() == fs_type_name) {
        return drivers_[i];
      }
    }
    return nullptr;
  }

  [[nodiscard]] GbxFileSystemDeviceId allocate_device_id() noexcept {
    return next_device_id_.fetch_add(1U, std::memory_order_relaxed);
  }

  [[nodiscard]] foundation::Expected<foundation::ReferencePointer<Superblock>> mount_by_kind(
      FileSystemKind kind, MountInstanceParameters parameters,
      const OperationCallerContext& caller) noexcept {
    IFileSystemDriver* const drv = find_by_kind(kind);
    if (drv == nullptr) {
      return foundation::Status{foundation::StatusCode::NotSupported};
    }
    return invoke_driver_mount(*drv, std::move(parameters), caller);
  }

  [[nodiscard]] foundation::Expected<foundation::ReferencePointer<Superblock>> mount_by_name(
      std::string_view fs_type_name, MountInstanceParameters parameters,
      const OperationCallerContext& caller) noexcept {
    IFileSystemDriver* const drv = find_by_name(fs_type_name);
    if (drv == nullptr) {
      return foundation::Status{foundation::StatusCode::NotSupported};
    }
    return invoke_driver_mount(*drv, std::move(parameters), caller);
  }

  [[nodiscard]] std::size_t registered_driver_count() const noexcept {
    foundation::ScopedLock guard(lock_);
    return count_;
  }

 private:
  [[nodiscard]] foundation::Expected<foundation::ReferencePointer<Superblock>> invoke_driver_mount(
      IFileSystemDriver& driver, MountInstanceParameters parameters,
      const OperationCallerContext& caller) noexcept {
    if (driver.requires_block_device() && parameters.block_device == nullptr) {
      return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    if (parameters.assigned_device_id == 0U) {
      parameters.assigned_device_id = allocate_device_id();
    }
    if (parameters.media_generation == GBX_MEDIA_GENERATION_NONE) {
      parameters.media_generation = 1U;
    }
    return driver.mount(parameters, caller);
  }

  mutable foundation::SpinLock lock_{};
  std::array<IFileSystemDriver*, kMaxDrivers> drivers_{};
  std::size_t count_{0};
  std::atomic<GbxFileSystemDeviceId> next_device_id_{1};
};

}  // namespace gbx::kernel::virtual_file_system
