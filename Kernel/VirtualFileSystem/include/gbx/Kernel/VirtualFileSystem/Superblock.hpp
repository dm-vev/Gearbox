/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Virtual File System)
 * Module: GbxKernelVfs
 * File:   Superblock.hpp
 *
 * Mounted filesystem instance owning its root VirtualNode, intrusive live-node
 * registry, open-file refcount, and graceful vs surprise-removal unmount state
 * machine. Zero dynamic allocation on state transitions.
 */

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <utility>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/IntrusiveList.hpp"
#include "gbx/Foundation/ReferenceCounted.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Hardware/Abstract/BlockStorageDevice.hpp"
#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/Mount.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/VfsTypes.h"
#include "gbx/Kernel/VirtualFileSystem/VirtualNode.hpp"

namespace gbx::kernel::virtual_file_system {

/// Canonical built-in & user-space filesystem families supported by the VFS core.
enum class FileSystemKind : std::uint8_t {
  FatExfat = 0,
  LittleFs = 1,
  DeviceFs = 2,
  SystemFs = 3,
  ServiceFs = 4,
  ProcessFs = 5,
  UserResourceManagerFs = 6,
};

[[nodiscard]] constexpr std::string_view file_system_kind_name(FileSystemKind kind) noexcept {
  switch (kind) {
    case FileSystemKind::FatExfat: return GBX_FS_TYPE_FAT_EXFAT;
    case FileSystemKind::LittleFs: return GBX_FS_TYPE_LITTLE_FS;
    case FileSystemKind::DeviceFs: return GBX_FS_TYPE_DEVICE_FS;
    case FileSystemKind::SystemFs: return GBX_FS_TYPE_SYSTEM_FS;
    case FileSystemKind::ServiceFs: return GBX_FS_TYPE_SERVICE_FS;
    case FileSystemKind::ProcessFs: return GBX_FS_TYPE_PROCESS_FS;
    case FileSystemKind::UserResourceManagerFs: return GBX_FS_TYPE_USER_RESOURCE_MANAGER;
  }
  return "UnknownFs";
}

enum class SuperblockState : std::uint8_t {
  Mounting = 0,
  Active = 1,
  DetachingLazy = 2,
  DeadSurpriseRemoved = 3,
  Unmounted = 4,
};

struct MountInstanceParameters {
  GbxFileSystemDeviceId assigned_device_id{0};
  GbxMountFlags mount_flags{GBX_MOUNT_FLAG_NONE};
  GbxMediaGeneration media_generation{1U};
  hardware::abstract::IBlockStorageDevice* block_device{nullptr};
  GbxHandle resource_manager_channel{GBX_HANDLE_INVALID};
  GbxNodeType root_node_type{GBX_NODE_DIRECTORY};
  foundation::StaticString<63> source_identifier{};
  foundation::StaticString<23> custom_label{};
};

class Superblock;

class ISuperblockOperations {
 public:
  virtual ~ISuperblockOperations() = default;

  [[nodiscard]] virtual foundation::Expected<GbxFileSystemStats> query_stats(
      Superblock& superblock, const OperationCallerContext& caller) noexcept = 0;

  [[nodiscard]] virtual foundation::Status sync_file_system(
      Superblock& /*superblock*/, const OperationCallerContext& /*caller*/) noexcept {
    return foundation::Status::ok();
  }

  // Invoked during graceful unmount after all open file handles have closed and dirty data synced.
  virtual void on_graceful_unmount(Superblock& /*superblock*/) noexcept {}

  // Invoked immediately upon removable media surprise ejection or fatal bus loss; MUST NOT issue I/O.
  virtual void on_surprise_removal(Superblock& /*superblock*/) noexcept {}

  virtual void reclaim_superblock(Superblock& /*superblock*/) noexcept {}
};

/// Mounted filesystem instance owning its root VirtualNode, live VirtualNode registry, open-file
/// reference counter, and graceful vs surprise-removal lifecycle state machine.
class Superblock : public foundation::ReferenceCounted<Superblock> {
 public:
  using ReclaimCallback = void (*)(void* pool_context, Superblock* instance) noexcept;

  Superblock(GbxFileSystemDeviceId fs_device_id, FileSystemKind fs_kind, GbxMountFlags flags,
             GbxMediaGeneration initial_media_gen, ISuperblockOperations& sb_operations,
             void* driver_context = nullptr) noexcept
      : device_id_(fs_device_id),
        kind_(fs_kind),
        mount_flags_(flags),
        media_generation_(initial_media_gen),
        operations_(&sb_operations),
        driver_context_(driver_context) {
    type_name_.assign(file_system_kind_name(fs_kind));
  }

  [[nodiscard]] GbxFileSystemDeviceId device_id() const noexcept { return device_id_; }
  [[nodiscard]] FileSystemKind kind() const noexcept { return kind_; }
  [[nodiscard]] std::string_view type_name() const noexcept { return type_name_.view(); }
  [[nodiscard]] GbxMountFlags mount_flags() const noexcept {
    return mount_flags_.load(std::memory_order_acquire);
  }
  [[nodiscard]] bool is_read_only() const noexcept {
    return (mount_flags() & GBX_MOUNT_FLAG_READ_ONLY) != 0U;
  }
  [[nodiscard]] GbxMediaGeneration media_generation() const noexcept { return media_generation_; }
  [[nodiscard]] SuperblockState state() const noexcept {
    return state_.load(std::memory_order_acquire);
  }
  [[nodiscard]] bool is_active() const noexcept { return state() == SuperblockState::Active; }
  [[nodiscard]] bool is_dead_removed() const noexcept {
    return state() == SuperblockState::DeadSurpriseRemoved;
  }

  void set_custom_type_name(std::string_view label) noexcept {
    if (!label.empty()) {
      type_name_.assign(label);
    }
  }

  void attach_root_node(foundation::ReferencePointer<VirtualNode> root) noexcept {
    foundation::ScopedLock guard(nodes_lock_);
    root_node_ = std::move(root);
    state_.store(SuperblockState::Active, std::memory_order_release);
  }

  [[nodiscard]] foundation::ReferencePointer<VirtualNode> root_node() const noexcept {
    foundation::ScopedLock guard(nodes_lock_);
    if (state() != SuperblockState::Active) {
      return {};
    }
    return root_node_;
  }

  void register_live_node(VirtualNode& node) noexcept {
    foundation::ScopedLock guard(nodes_lock_);
    if (!node.is_linked()) {
      live_nodes_.push_back(node);
    }
  }

  void unregister_live_node(VirtualNode& node) noexcept {
    foundation::ScopedLock guard(nodes_lock_);
    if (node.is_linked()) {
      live_nodes_.remove(node);
    }
  }

  void increment_open_files() noexcept {
    active_open_files_.fetch_add(1U, std::memory_order_relaxed);
  }

  void decrement_open_files() noexcept {
    const std::uint32_t prev = active_open_files_.fetch_sub(1U, std::memory_order_acq_rel);
    if (prev == 1U && state() == SuperblockState::DetachingLazy) {
      finalize_lazy_detach();
    }
  }

  [[nodiscard]] std::uint32_t active_open_file_count() const noexcept {
    return active_open_files_.load(std::memory_order_acquire);
  }

  [[nodiscard]] foundation::Status verify_operational() const noexcept {
    const SuperblockState cur = state();
    if (cur == SuperblockState::DeadSurpriseRemoved) {
      return foundation::StatusCode::MediaRemoved;
    }
    if (cur != SuperblockState::Active) {
      return foundation::StatusCode::InvalidState;
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Expected<GbxFileSystemStats> query_stats(
      const OperationCallerContext& caller) noexcept {
    const auto operational = verify_operational();
    if (!operational.is_ok()) {
      return operational;
    }
    auto res = operations_->query_stats(*this, caller);
    if (res.has_value()) {
      res->struct_size = sizeof(GbxFileSystemStats);
      res->device_id = device_id_;
      res->mount_flags = mount_flags();
      res->media_generation = media_generation_;
      std::memset(res->fs_type_name, 0, sizeof(res->fs_type_name));
      const std::string_view tn = type_name_.view();
      const std::size_t copy_n =
          (tn.size() < sizeof(res->fs_type_name) - 1U) ? tn.size() : (sizeof(res->fs_type_name) - 1U);
      std::memcpy(res->fs_type_name, tn.data(), copy_n);
    }
    return res;
  }

  [[nodiscard]] foundation::Status sync(const OperationCallerContext& caller) noexcept {
    const auto operational = verify_operational();
    if (!operational.is_ok()) {
      return operational;
    }
    return operations_->sync_file_system(*this, caller);
  }

  [[nodiscard]] foundation::Status unmount(GbxUnmountFlags unmount_flags,
                                           const OperationCallerContext& caller) noexcept {
    if ((unmount_flags & GBX_UNMOUNT_FLAG_FORCE_SURPRISE_REMOVAL) != 0U) {
      force_unmount_surprise_removal();
      return foundation::Status::ok();
    }

    const SuperblockState cur = state();
    if (cur == SuperblockState::DeadSurpriseRemoved || cur == SuperblockState::Unmounted) {
      return foundation::Status::ok();
    }

    const bool lazy = (unmount_flags & GBX_UNMOUNT_FLAG_DETACH_LAZY) != 0U;
    if (!lazy && active_open_file_count() > 0U) {
      return foundation::StatusCode::Busy;
    }

    const auto sync_status = operations_->sync_file_system(*this, caller);
    if (!sync_status.is_ok() && !lazy) {
      return sync_status;
    }

    if (active_open_file_count() > 0U) {
      state_.store(SuperblockState::DetachingLazy, std::memory_order_release);
      return foundation::Status::ok();
    }

    state_.store(SuperblockState::Unmounted, std::memory_order_release);
    operations_->on_graceful_unmount(*this);
    foundation::ScopedLock guard(nodes_lock_);
    root_node_.reset();
    return foundation::Status::ok();
  }

  void force_unmount_surprise_removal() noexcept {
    const SuperblockState prev =
        state_.exchange(SuperblockState::DeadSurpriseRemoved, std::memory_order_acq_rel);
    if (prev == SuperblockState::DeadSurpriseRemoved) {
      return;
    }

    {
      foundation::ScopedLock guard(nodes_lock_);
      if (root_node_) {
        root_node_->mark_dead_on_surprise_removal();
      }
      for (auto& live_node : live_nodes_) {
        live_node.mark_dead_on_surprise_removal();
      }
      root_node_.reset();
    }
    operations_->on_surprise_removal(*this);
  }

  [[nodiscard]] void* driver_context() const noexcept { return driver_context_; }
  void set_driver_context(void* ctx) noexcept { driver_context_ = ctx; }

  void bind_reclaim_callback(ReclaimCallback fn, void* pool_context) noexcept {
    reclaim_fn_ = fn;
    reclaim_context_ = pool_context;
  }

  void destroy_self() noexcept {
    if (reclaim_fn_ != nullptr) {
      const ReclaimCallback fn = reclaim_fn_;
      void* const ctx = reclaim_context_;
      fn(ctx, this);
    } else {
      operations_->reclaim_superblock(*this);
    }
  }

 private:
  void finalize_lazy_detach() noexcept {
    SuperblockState expected = SuperblockState::DetachingLazy;
    if (state_.compare_exchange_strong(expected, SuperblockState::Unmounted,
                                       std::memory_order_acq_rel)) {
      operations_->on_graceful_unmount(*this);
      foundation::ScopedLock guard(nodes_lock_);
      root_node_.reset();
    }
  }

  GbxFileSystemDeviceId device_id_{0};
  FileSystemKind kind_{FileSystemKind::SystemFs};
  foundation::StaticString<23> type_name_{};
  std::atomic<GbxMountFlags> mount_flags_{GBX_MOUNT_FLAG_NONE};
  GbxMediaGeneration media_generation_{GBX_MEDIA_GENERATION_NONE};
  std::atomic<SuperblockState> state_{SuperblockState::Mounting};
  std::atomic<std::uint32_t> active_open_files_{0};
  ISuperblockOperations* operations_{nullptr};
  void* driver_context_{nullptr};
  ReclaimCallback reclaim_fn_{nullptr};
  void* reclaim_context_{nullptr};

  mutable foundation::SpinLock nodes_lock_{};
  foundation::ReferencePointer<VirtualNode> root_node_{};
  foundation::IntrusiveList<VirtualNode, SuperblockNodeListTag> live_nodes_{};
};

}  // namespace gbx::kernel::virtual_file_system

namespace gbx::kernel {
namespace filesystem = virtual_file_system;
}  // namespace gbx::kernel
