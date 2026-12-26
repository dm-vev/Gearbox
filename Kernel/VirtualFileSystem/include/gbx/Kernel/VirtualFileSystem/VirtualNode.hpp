/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Virtual File System)
 * Module: GbxKernelVfs
 * File:   VirtualNode.hpp
 *
 * Core VFS node abstraction, caller credential context, and filesystem
 * operations interface. Supports surprise-removal invalidation, VMO-backed
 * paging, and scatter-gather I/O without hidden kernel heap allocation.
 */

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Kernel/Abi/Core/Capabilities.h"
#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/SecurityIdentity.h"
#include "gbx/Kernel/Abi/Core/WaitSet.h"
#include "gbx/Kernel/Abi/MemoryManagement/MemoryTypes.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/DeviceControl.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/VfsTypes.h"
#include "gbx/Foundation/CheckedMath.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/IntrusiveList.hpp"
#include "gbx/Foundation/ReferenceCounted.hpp"
#include "gbx/Foundation/ScatterBuffer.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Kernel/MemoryManagement/MemoryPager.hpp"
#include "gbx/Kernel/MemoryManagement/VirtualMemoryObject.hpp"

namespace gbx::kernel::virtual_file_system {

class Superblock;
class VirtualNode;

struct SuperblockNodeListTag {};

/// Authenticated execution context stamped by the World1 -> World0 Call Gate (or World0 kernel
/// worker) on every VFS operation.
struct OperationCallerContext {
  GbxProcessId process_id{0};
  GbxThreadId thread_id{0};
  GbxSecurityDomainId security_domain_id{GBX_SECURITY_DOMAIN_DEFAULT};
  GbxCapabilityMask effective_capabilities{GBX_CAP_NONE};
  foundation::Deadline deadline{foundation::Deadline::infinite()};

  [[nodiscard]] static constexpr OperationCallerContext kernel_privileged() noexcept {
    OperationCallerContext ctx{};
    ctx.process_id = 0;
    ctx.thread_id = 0;
    ctx.security_domain_id = GBX_SECURITY_DOMAIN_SYSTEM;
    ctx.effective_capabilities = ~static_cast<GbxCapabilityMask>(0ULL);
    ctx.deadline = foundation::Deadline::infinite();
    return ctx;
  }
};

// Deterministic zero-heap byte-range advisory lock table embedded per VirtualNode.
class AdvisoryLockTable {
 public:
  static constexpr std::size_t kMaxLocksPerNode = 8;

  constexpr AdvisoryLockTable() noexcept = default;
  AdvisoryLockTable(const AdvisoryLockTable&) = delete;
  AdvisoryLockTable& operator=(const AdvisoryLockTable&) = delete;

  [[nodiscard]] foundation::Status apply(const GbxAdvisoryLock& request) noexcept {
    if (request.owner_process_id == 0) {
      return foundation::StatusCode::InvalidArgument;
    }

    const std::uint64_t req_start = request.range_offset_bytes;
    const std::uint64_t req_end = compute_end_exclusive(req_start, request.range_length_bytes);
    if (req_end < req_start) {
      return foundation::StatusCode::OutOfRange;
    }

    foundation::ScopedLock guard(lock_);

    if (request.lock_type == GBX_ADVISORY_LOCK_UNLOCK) {
      for (auto& entry : entries_) {
        if (entry.active && entry.owner_process_id == request.owner_process_id &&
            ranges_overlap(entry.start_offset, entry.end_exclusive, req_start, req_end)) {
          entry.active = false;
        }
      }
      return foundation::Status::ok();
    }

    if (request.lock_type != GBX_ADVISORY_LOCK_SHARED_READ &&
        request.lock_type != GBX_ADVISORY_LOCK_EXCLUSIVE_WRITE) {
      return foundation::StatusCode::InvalidArgument;
    }

    // Check conflicts with locks owned by OTHER processes.
    for (const auto& entry : entries_) {
      if (!entry.active || entry.owner_process_id == request.owner_process_id) {
        continue;
      }
      if (!ranges_overlap(entry.start_offset, entry.end_exclusive, req_start, req_end)) {
        continue;
      }
      const bool conflict = (request.lock_type == GBX_ADVISORY_LOCK_EXCLUSIVE_WRITE) ||
                            (entry.lock_type == GBX_ADVISORY_LOCK_EXCLUSIVE_WRITE);
      if (conflict) {
        return foundation::StatusCode::WouldBlock;
      }
    }

    // Upgrade/replace an overlapping entry already held by the same process if present.
    for (auto& entry : entries_) {
      if (entry.active && entry.owner_process_id == request.owner_process_id &&
          entry.start_offset == req_start && entry.end_exclusive == req_end) {
        entry.lock_type = request.lock_type;
        return foundation::Status::ok();
      }
    }

    for (auto& entry : entries_) {
      if (!entry.active) {
        entry.active = true;
        entry.lock_type = request.lock_type;
        entry.owner_process_id = request.owner_process_id;
        entry.start_offset = req_start;
        entry.end_exclusive = req_end;
        return foundation::Status::ok();
      }
    }
    return foundation::StatusCode::QuotaExceeded;
  }

  void release_all_for_process(GbxProcessId owner_pid) noexcept {
    foundation::ScopedLock guard(lock_);
    for (auto& entry : entries_) {
      if (entry.active && entry.owner_process_id == owner_pid) {
        entry.active = false;
      }
    }
  }

  [[nodiscard]] std::size_t active_lock_count() const noexcept {
    foundation::ScopedLock guard(lock_);
    std::size_t count = 0;
    for (const auto& entry : entries_) {
      if (entry.active) {
        ++count;
      }
    }
    return count;
  }

 private:
  struct Entry {
    GbxProcessId owner_process_id{0};
    std::uint64_t start_offset{0};
    std::uint64_t end_exclusive{0};
    GbxAdvisoryLockType lock_type{GBX_ADVISORY_LOCK_UNLOCK};
    bool active{false};
  };

  [[nodiscard]] static constexpr std::uint64_t compute_end_exclusive(
      std::uint64_t start, std::uint64_t length) noexcept {
    if (length == 0) {
      return std::numeric_limits<std::uint64_t>::max();
    }
    const auto sum = foundation::checked_add(start, length);
    return sum.has_value() ? sum.value() : std::numeric_limits<std::uint64_t>::max();
  }

  [[nodiscard]] static constexpr bool ranges_overlap(std::uint64_t a_start, std::uint64_t a_end,
                                                     std::uint64_t b_start,
                                                     std::uint64_t b_end) noexcept {
    return (a_start < b_end) && (b_start < a_end);
  }

  mutable foundation::SpinLock lock_{};
  std::array<Entry, kMaxLocksPerNode> entries_{};
};

// Polymorphic node dispatch table implemented by FatExfat, LittleFs, DeviceFs, SystemFs,
// ServiceFs, ProcessFs, and ResourceManagerMount.
class IVirtualNodeOperations {
 public:
  virtual ~IVirtualNodeOperations() = default;

  // --- Namespace & Directory Operations ---
  [[nodiscard]] virtual foundation::Expected<foundation::ReferencePointer<VirtualNode>> lookup(
      VirtualNode& /*directory*/, std::string_view /*component_name*/,
      const OperationCallerContext& /*caller*/) noexcept {
    return foundation::Status{foundation::StatusCode::NotDirectory};
  }

  [[nodiscard]] virtual foundation::Expected<foundation::ReferencePointer<VirtualNode>> create(
      VirtualNode& /*directory*/, std::string_view /*name*/, GbxOpenFlags /*open_flags*/,
      GbxNodePermissions /*permissions*/, const OperationCallerContext& /*caller*/) noexcept {
    return foundation::Status{foundation::StatusCode::NotSupported};
  }

  [[nodiscard]] virtual foundation::Expected<foundation::ReferencePointer<VirtualNode>> mkdir(
      VirtualNode& /*directory*/, std::string_view /*name*/, GbxNodePermissions /*permissions*/,
      const OperationCallerContext& /*caller*/) noexcept {
    return foundation::Status{foundation::StatusCode::NotSupported};
  }

  [[nodiscard]] virtual foundation::Status unlink(
      VirtualNode& /*directory*/, std::string_view /*name*/,
      const OperationCallerContext& /*caller*/) noexcept {
    return foundation::StatusCode::NotSupported;
  }

  [[nodiscard]] virtual foundation::Status rmdir(
      VirtualNode& /*directory*/, std::string_view /*name*/,
      const OperationCallerContext& /*caller*/) noexcept {
    return foundation::StatusCode::NotSupported;
  }

  [[nodiscard]] virtual foundation::Status rename(
      VirtualNode& /*old_directory*/, std::string_view /*old_name*/,
      VirtualNode& /*new_directory*/, std::string_view /*new_name*/,
      const OperationCallerContext& /*caller*/) noexcept {
    return foundation::StatusCode::NotSupported;
  }

  [[nodiscard]] virtual foundation::Expected<foundation::ReferencePointer<VirtualNode>> symlink(
      VirtualNode& /*directory*/, std::string_view /*link_name*/, std::string_view /*target_path*/,
      const OperationCallerContext& /*caller*/) noexcept {
    return foundation::Status{foundation::StatusCode::NotSupported};
  }

  [[nodiscard]] virtual foundation::Expected<std::size_t> readlink(
      VirtualNode& /*node*/, std::span<char> /*target_buffer*/,
      const OperationCallerContext& /*caller*/) noexcept {
    return foundation::Status{foundation::StatusCode::InvalidArgument};
  }

  // --- Metadata, Extended Attributes, Sizing & Persistence ---
  [[nodiscard]] virtual foundation::Expected<GbxNodeAttributes> get_attributes(
      VirtualNode& node, const OperationCallerContext& /*caller*/) noexcept;

  [[nodiscard]] virtual foundation::Expected<GbxNodeAttributes> set_attributes(
      VirtualNode& /*node*/, const GbxSetAttributesRequest& /*changes*/,
      const OperationCallerContext& /*caller*/) noexcept {
    return foundation::Status{foundation::StatusCode::NotSupported};
  }

  [[nodiscard]] virtual foundation::Expected<std::size_t> get_extended_attribute(
      VirtualNode& /*node*/, std::string_view /*attribute_name*/,
      std::span<std::uint8_t> /*value_buffer*/,
      const OperationCallerContext& /*caller*/) noexcept {
    return foundation::Status{foundation::StatusCode::NotSupported};
  }

  [[nodiscard]] virtual foundation::Status set_extended_attribute(
      VirtualNode& /*node*/, std::string_view /*attribute_name*/,
      std::span<const std::uint8_t> /*value_bytes*/,
      const OperationCallerContext& /*caller*/) noexcept {
    return foundation::StatusCode::NotSupported;
  }

  [[nodiscard]] virtual foundation::Status truncate(
      VirtualNode& /*node*/, std::uint64_t /*new_size_bytes*/,
      const OperationCallerContext& /*caller*/) noexcept {
    return foundation::StatusCode::NotSupported;
  }

  [[nodiscard]] virtual foundation::Status sync(
      VirtualNode& /*node*/, bool /*metadata_only*/,
      const OperationCallerContext& /*caller*/) noexcept {
    return foundation::Status::ok();
  }

  // Demand-paged VirtualMemoryObject provider enabling zero-copy memory mapping of large files
  // (4 MB Game Boy/NES ROMs, 50 MB offline vector/tile maps, FB2/EPUB books) inside 8 MB PSRAM.
  [[nodiscard]] virtual foundation::Expected<
      foundation::ReferencePointer<memory::VirtualMemoryObject>>
  acquire_pager_vmo(VirtualNode& /*node*/, GbxMemoryProtection /*requested_protection*/,
                    const OperationCallerContext& /*caller*/) noexcept {
    return foundation::Status{foundation::StatusCode::NotSupported};
  }

  // --- Stream, Directory Enumeration, DeviceControl & WaitSet Readiness ---
  [[nodiscard]] virtual foundation::Status open_session(
      VirtualNode& /*node*/, GbxOpenFlags /*open_flags*/,
      std::uint64_t& out_driver_session_cookie,
      const OperationCallerContext& /*caller*/) noexcept {
    out_driver_session_cookie = 0;
    return foundation::Status::ok();
  }

  [[nodiscard]] virtual foundation::Status close_session(
      VirtualNode& /*node*/, std::uint64_t /*driver_session_cookie*/,
      const OperationCallerContext& /*caller*/) noexcept {
    return foundation::Status::ok();
  }

  [[nodiscard]] virtual foundation::Expected<std::size_t> read_scatter(
      VirtualNode& /*node*/, std::uint64_t /*driver_session_cookie*/,
      std::uint64_t /*offset_bytes*/, std::span<const foundation::ScatterBuffer> /*buffers*/,
      GbxOpenFlags /*open_flags*/, const OperationCallerContext& /*caller*/) noexcept {
    return foundation::Status{foundation::StatusCode::NotSupported};
  }

  [[nodiscard]] virtual foundation::Expected<std::size_t> write_scatter(
      VirtualNode& /*node*/, std::uint64_t /*driver_session_cookie*/,
      std::uint64_t /*offset_bytes*/,
      std::span<const foundation::ConstScatterBuffer> /*buffers*/, GbxOpenFlags /*open_flags*/,
      const OperationCallerContext& /*caller*/) noexcept {
    return foundation::Status{foundation::StatusCode::NotSupported};
  }

  [[nodiscard]] virtual foundation::Expected<std::size_t> read_directory(
      VirtualNode& /*directory*/, std::uint64_t /*driver_session_cookie*/,
      std::uint64_t /*resume_cookie*/, std::span<GbxDirectoryEntry> /*out_entries*/,
      std::uint64_t& /*out_next_cookie*/, const OperationCallerContext& /*caller*/) noexcept {
    return foundation::Status{foundation::StatusCode::NotDirectory};
  }

  [[nodiscard]] virtual foundation::Expected<std::size_t> device_control(
      VirtualNode& /*node*/, std::uint64_t /*driver_session_cookie*/, GbxIoctlCommand /*command*/,
      std::span<const std::uint8_t> /*input_buffer*/, std::span<std::uint8_t> /*output_buffer*/,
      const OperationCallerContext& /*caller*/) noexcept {
    return foundation::Status{foundation::StatusCode::NotSupported};
  }

  [[nodiscard]] virtual GbxSignalMask query_readiness_signals(
      VirtualNode& node, std::uint64_t /*driver_session_cookie*/) noexcept;

  // Reclaims the VirtualNode back into its owning deterministic KernelObjectPool.
  virtual void reclaim_node(VirtualNode& /*node*/) noexcept {}
};

// Reference-counted kernel VirtualNode (inode / vnode abstraction).
// Also implements memory::IMemoryPager so file-backed VirtualMemoryObjects demand-page 64 KB
// chunks directly through this VirtualNode's `read_scatter` and `write_scatter` operations!
class VirtualNode : public foundation::ReferenceCounted<VirtualNode>,
                    public foundation::IntrusiveListNode<SuperblockNodeListTag>,
                    public memory::IMemoryPager {
 public:
  using ReclaimCallback = void (*)(void* pool_context, VirtualNode* node) noexcept;

  VirtualNode(Superblock* owning_superblock, GbxFileSystemDeviceId fs_device_id,
              GbxVirtualNodeId virtual_node_id, GbxNodeType node_kind,
              GbxNodePermissions initial_permissions, GbxMediaGeneration initial_media_gen,
              IVirtualNodeOperations& node_operations, void* driver_private_data = nullptr) noexcept
      : superblock_(owning_superblock),
        device_id_(fs_device_id),
        node_id_(virtual_node_id),
        node_type_(node_kind),
        permissions_(initial_permissions),
        media_generation_(initial_media_gen),
        operations_(&node_operations),
        driver_private_(driver_private_data) {}

  ~VirtualNode() override = default;

  [[nodiscard]] Superblock* superblock() const noexcept { return superblock_; }
  [[nodiscard]] GbxFileSystemDeviceId device_id() const noexcept { return device_id_; }
  [[nodiscard]] GbxVirtualNodeId node_id() const noexcept { return node_id_; }
  [[nodiscard]] GbxNodeType type() const noexcept { return node_type_; }
  [[nodiscard]] bool is_directory() const noexcept { return node_type_ == GBX_NODE_DIRECTORY; }
  [[nodiscard]] bool is_symbolic_link() const noexcept {
    return node_type_ == GBX_NODE_SYMBOLIC_LINK;
  }
  [[nodiscard]] bool is_device_node() const noexcept {
    return node_type_ == GBX_NODE_CHARACTER_DEVICE || node_type_ == GBX_NODE_BLOCK_DEVICE;
  }
  [[nodiscard]] GbxNodePermissions permissions() const noexcept {
    return permissions_.load(std::memory_order_acquire);
  }
  void set_cached_permissions(GbxNodePermissions updated) noexcept {
    permissions_.store(updated, std::memory_order_release);
  }

  [[nodiscard]] std::uint64_t cached_size_bytes() const noexcept {
    return cached_size_bytes_.load(std::memory_order_acquire);
  }
  void set_cached_size_bytes(std::uint64_t bytes) noexcept {
    cached_size_bytes_.store(bytes, std::memory_order_release);
  }

  [[nodiscard]] GbxMediaGeneration media_generation() const noexcept { return media_generation_; }
  [[nodiscard]] bool is_dead() const noexcept { return dead_.load(std::memory_order_acquire); }

  // Atomically kills the VirtualNode when removable microSD media is surprise-ejected.
  void mark_dead_on_surprise_removal() noexcept { dead_.store(true, std::memory_order_release); }

  [[nodiscard]] foundation::Status verify_usable(
      GbxMediaGeneration expected_generation = GBX_MEDIA_GENERATION_NONE) const noexcept {
    if (is_dead()) {
      return foundation::StatusCode::MediaRemoved;
    }
    if (expected_generation != GBX_MEDIA_GENERATION_NONE &&
        media_generation_ != expected_generation) {
      return foundation::StatusCode::MediaRemoved;
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] IVirtualNodeOperations& operations() const noexcept { return *operations_; }
  [[nodiscard]] void* driver_private() const noexcept { return driver_private_; }
  void set_driver_private(void* data) noexcept { driver_private_ = data; }

  [[nodiscard]] AdvisoryLockTable& advisory_locks() noexcept { return advisory_locks_; }
  [[nodiscard]] const AdvisoryLockTable& advisory_locks() const noexcept {
    return advisory_locks_;
  }

  void bind_reclaim_callback(ReclaimCallback fn, void* pool_context) noexcept {
    reclaim_fn_ = fn;
    reclaim_context_ = pool_context;
  }

  // IMemoryPager implementation for demand-paged ROMs, offline map tiles, and e-books.
  [[nodiscard]] foundation::Status populate_page(
      GbxKernelObjectId /*vmo_id*/, std::size_t page_offset_bytes,
      std::span<std::uint8_t> destination_frame) noexcept override {
    if (is_dead()) {
      return foundation::StatusCode::MediaRemoved;
    }
    std::memset(destination_frame.data(), 0, destination_frame.size());
    const foundation::ScatterBuffer seg{destination_frame.data(), destination_frame.size()};
    const auto res = operations_->read_scatter(
        *this, 0ULL, static_cast<std::uint64_t>(page_offset_bytes),
        std::span<const foundation::ScatterBuffer>{&seg, 1U}, GBX_OPEN_READ,
        OperationCallerContext::kernel_privileged());
    if (!res.has_value()) {
      return res.error();
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status writeback_page(
      GbxKernelObjectId /*vmo_id*/, std::size_t page_offset_bytes,
      std::span<const std::uint8_t> dirty_frame) noexcept override {
    if (is_dead()) {
      return foundation::StatusCode::MediaRemoved;
    }
    const std::uint64_t file_len = cached_size_bytes();
    if (page_offset_bytes >= file_len) {
      return foundation::Status::ok();
    }
    const std::uint64_t remaining = file_len - static_cast<std::uint64_t>(page_offset_bytes);
    const std::size_t bytes_to_flush =
        (remaining < dirty_frame.size()) ? static_cast<std::size_t>(remaining) : dirty_frame.size();
    const foundation::ConstScatterBuffer seg{dirty_frame.data(), bytes_to_flush};
    const auto res = operations_->write_scatter(
        *this, 0ULL, static_cast<std::uint64_t>(page_offset_bytes),
        std::span<const foundation::ConstScatterBuffer>{&seg, 1U}, GBX_OPEN_WRITE,
        OperationCallerContext::kernel_privileged());
    if (!res.has_value()) {
      return res.error();
    }
    return foundation::Status::ok();
  }

  void destroy_self() noexcept {
    if (reclaim_fn_ != nullptr) {
      const ReclaimCallback fn = reclaim_fn_;
      void* const ctx = reclaim_context_;
      fn(ctx, this);
    } else {
      operations_->reclaim_node(*this);
    }
  }

 private:
  Superblock* superblock_{nullptr};
  GbxFileSystemDeviceId device_id_{0};
  GbxVirtualNodeId node_id_{0};
  GbxNodeType node_type_{GBX_NODE_UNKNOWN};
  std::atomic<bool> dead_{false};
  std::atomic<GbxNodePermissions> permissions_{GBX_PERM_DEFAULT_FILE};
  GbxMediaGeneration media_generation_{GBX_MEDIA_GENERATION_NONE};
  std::atomic<std::uint64_t> cached_size_bytes_{0};
  IVirtualNodeOperations* operations_{nullptr};
  void* driver_private_{nullptr};
  ReclaimCallback reclaim_fn_{nullptr};
  void* reclaim_context_{nullptr};
  AdvisoryLockTable advisory_locks_{};
};

inline foundation::Expected<GbxNodeAttributes> IVirtualNodeOperations::get_attributes(
    VirtualNode& node, const OperationCallerContext& /*caller*/) noexcept {
  if (node.is_dead()) {
    return foundation::Status{foundation::StatusCode::MediaRemoved};
  }
  GbxNodeAttributes attr{};
  attr.struct_size = sizeof(GbxNodeAttributes);
  attr.device_id = node.device_id();
  attr.node_id = node.node_id();
  attr.type = node.type();
  attr.permissions = node.permissions();
  attr.link_count = 1U;
  attr.preferred_io_block_bytes = 4096U;
  attr.media_generation = node.media_generation();
  attr.size_bytes = node.cached_size_bytes();
  attr.allocated_bytes = node.cached_size_bytes();
  attr.generation = 1ULL;
  return attr;
}

inline GbxSignalMask IVirtualNodeOperations::query_readiness_signals(
    VirtualNode& node, std::uint64_t /*driver_session_cookie*/) noexcept {
  if (node.is_dead()) {
    return GBX_SIGNAL_ERROR | GBX_SIGNAL_PEER_CLOSED;
  }
  return GBX_SIGNAL_READABLE | GBX_SIGNAL_WRITABLE;
}

}  // namespace gbx::kernel::virtual_file_system

namespace gbx::kernel {
namespace filesystem = virtual_file_system;
}  // namespace gbx::kernel
