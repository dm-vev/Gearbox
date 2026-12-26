/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Virtual File System)
 * Module: GbxKernelVfs
 * File:   OpenFileDescription.hpp
 *
 * Kernel-wide OpenFileDescription (GBX_OBJ_OPEN_FILE) tracking shared file
 * offset, open/mount flags, WaitSet readiness signals, and byte-range lock
 * cleanup independently of per-process FileDescriptorTable indices.
 */

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <utility>

#include "gbx/Foundation/CheckedMath.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/ReferenceCounted.hpp"
#include "gbx/Foundation/ScatterBuffer.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/WaitSet.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/DeviceControl.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/Mount.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/VfsTypes.h"
#include "gbx/Kernel/ProcessManagement/KernelObject.hpp"
#include "gbx/Kernel/VirtualFileSystem/Superblock.hpp"
#include "gbx/Kernel/VirtualFileSystem/VirtualNode.hpp"

namespace gbx::kernel::virtual_file_system {

/// Kernel-wide OpenFileDescription (GBX_OBJ_OPEN_FILE).
/// Strictly separated from per-process FileDescriptorTable slot indices.
class OpenFileDescription : public process::KernelObject {
 public:
  using ReclaimCallback = void (*)(void* pool_context, OpenFileDescription* instance) noexcept;

  static constexpr GbxOpenFlags kMutableStatusFlagsMask =
      GBX_OPEN_APPEND | GBX_OPEN_NON_BLOCKING | GBX_OPEN_SYNC_DATA | GBX_OPEN_DIRECT_IO;

  OpenFileDescription(GbxKernelObjectId kernel_obj_id,
                      foundation::ReferencePointer<VirtualNode> target_node,
                      foundation::ReferencePointer<Superblock> owning_superblock,
                      GbxOpenFlags initial_open_flags, GbxMountFlags effective_mount_flags,
                      std::uint64_t driver_session_cookie, GbxProcessId opener_pid) noexcept
      : KernelObject(kernel_obj_id, GBX_OBJ_OPEN_FILE),
        node_(std::move(target_node)),
        superblock_(std::move(owning_superblock)),
        open_flags_(initial_open_flags & ~GBX_OPEN_CLOSE_ON_SPAWN),
        mount_flags_(effective_mount_flags),
        opened_media_generation_(node_ ? node_->media_generation() : GBX_MEDIA_GENERATION_NONE),
        driver_session_cookie_(driver_session_cookie),
        opener_process_id_(opener_pid) {
    if (superblock_) {
      superblock_->increment_open_files();
    }
    refresh_wait_signals();
  }

  ~OpenFileDescription() override { close_underlying_once(); }

  [[nodiscard]] VirtualNode* node() const noexcept { return node_.get(); }
  [[nodiscard]] foundation::ReferencePointer<VirtualNode> retain_node() const noexcept {
    return node_;
  }
  [[nodiscard]] Superblock* superblock() const noexcept { return superblock_.get(); }
  [[nodiscard]] std::uint64_t driver_session_cookie() const noexcept {
    return driver_session_cookie_;
  }
  [[nodiscard]] GbxOpenFlags open_flags() const noexcept {
    return open_flags_.load(std::memory_order_acquire);
  }
  [[nodiscard]] GbxMountFlags mount_flags() const noexcept { return mount_flags_; }
  [[nodiscard]] GbxMediaGeneration opened_media_generation() const noexcept {
    return opened_media_generation_;
  }

  void update_status_flags(GbxOpenFlags updated_flags) noexcept {
    GbxOpenFlags cur = open_flags_.load(std::memory_order_relaxed);
    for (;;) {
      const GbxOpenFlags next =
          (cur & ~kMutableStatusFlagsMask) | (updated_flags & kMutableStatusFlagsMask);
      if (open_flags_.compare_exchange_weak(cur, next, std::memory_order_acq_rel)) {
        break;
      }
    }
  }

  [[nodiscard]] std::uint64_t current_offset() const noexcept {
    foundation::ScopedLock guard(offset_lock_);
    return offset_bytes_;
  }

  void refresh_wait_signals() noexcept {
    if (!node_ || node_->is_dead()) {
      update_signals(GBX_SIGNAL_READABLE | GBX_SIGNAL_WRITABLE,
                     GBX_SIGNAL_ERROR | GBX_SIGNAL_PEER_CLOSED);
      return;
    }
    const GbxSignalMask observed =
        node_->operations().query_readiness_signals(*node_, driver_session_cookie_);
    const GbxOpenFlags flags = open_flags();
    GbxSignalMask permitted = observed & (GBX_SIGNAL_ERROR | GBX_SIGNAL_PEER_CLOSED);
    if ((flags & GBX_OPEN_READ) != 0U) {
      permitted |= (observed & GBX_SIGNAL_READABLE);
    }
    if ((flags & GBX_OPEN_WRITE) != 0U && (mount_flags_ & GBX_MOUNT_FLAG_READ_ONLY) == 0U) {
      permitted |= (observed & GBX_SIGNAL_WRITABLE);
    }
    update_signals(~permitted, permitted);
  }

  void notify_driver_signals(GbxSignalMask clear_mask, GbxSignalMask set_mask) noexcept {
    update_signals(clear_mask, set_mask);
  }

  [[nodiscard]] foundation::Expected<std::size_t> read_scatter(
      std::span<const foundation::ScatterBuffer> buffers,
      const OperationCallerContext& caller) noexcept {
    const auto usable = verify_open_and_fenced(true, false);
    if (!usable.is_ok()) {
      return usable;
    }

    foundation::ScopedLock guard(offset_lock_);
    const auto res = node_->operations().read_scatter(
        *node_, driver_session_cookie_, offset_bytes_, buffers, open_flags(), caller);
    if (res.has_value()) {
      offset_bytes_ += res.value();
      refresh_wait_signals();
    }
    return res;
  }

  [[nodiscard]] foundation::Expected<std::size_t> read_at_scatter(
      std::uint64_t explicit_offset, std::span<const foundation::ScatterBuffer> buffers,
      const OperationCallerContext& caller) noexcept {
    const auto usable = verify_open_and_fenced(true, false);
    if (!usable.is_ok()) {
      return usable;
    }
    return node_->operations().read_scatter(
        *node_, driver_session_cookie_, explicit_offset, buffers, open_flags(), caller);
  }

  [[nodiscard]] foundation::Expected<std::size_t> write_scatter(
      std::span<const foundation::ConstScatterBuffer> buffers,
      const OperationCallerContext& caller) noexcept {
    const auto usable = verify_open_and_fenced(false, true);
    if (!usable.is_ok()) {
      return usable;
    }

    const GbxOpenFlags flags = open_flags();
    std::size_t transferred = 0;
    {
      foundation::ScopedLock guard(offset_lock_);
      if ((flags & GBX_OPEN_APPEND) != 0U) {
        const auto attr = node_->operations().get_attributes(*node_, caller);
        if (!attr.has_value()) {
          return attr.error();
        }
        offset_bytes_ = attr->size_bytes;
      }

      const auto res = node_->operations().write_scatter(
          *node_, driver_session_cookie_, offset_bytes_, buffers, flags, caller);
      if (!res.has_value()) {
        return res.error();
      }
      transferred = res.value();
      offset_bytes_ += transferred;
      if (offset_bytes_ > node_->cached_size_bytes()) {
        node_->set_cached_size_bytes(offset_bytes_);
      }
    }

    if ((flags & GBX_OPEN_SYNC_DATA) != 0U || (mount_flags_ & GBX_MOUNT_FLAG_SYNCHRONOUS) != 0U) {
      const bool metadata_only = (mount_flags_ & GBX_MOUNT_FLAG_SYNCHRONOUS) == 0U;
      const auto sync_st = node_->operations().sync(*node_, metadata_only, caller);
      if (!sync_st.is_ok()) {
        return sync_st;
      }
    }
    refresh_wait_signals();
    return transferred;
  }

  [[nodiscard]] foundation::Expected<std::size_t> write_at_scatter(
      std::uint64_t explicit_offset, std::span<const foundation::ConstScatterBuffer> buffers,
      const OperationCallerContext& caller) noexcept {
    const auto usable = verify_open_and_fenced(false, true);
    if (!usable.is_ok()) {
      return usable;
    }
    const GbxOpenFlags flags = open_flags();
    const auto res = node_->operations().write_scatter(
        *node_, driver_session_cookie_, explicit_offset, buffers, flags, caller);
    if (!res.has_value()) {
      return res.error();
    }
    const std::uint64_t end_pos = explicit_offset + res.value();
    if (end_pos > node_->cached_size_bytes()) {
      node_->set_cached_size_bytes(end_pos);
    }
    if ((flags & GBX_OPEN_SYNC_DATA) != 0U || (mount_flags_ & GBX_MOUNT_FLAG_SYNCHRONOUS) != 0U) {
      const auto sync_st = node_->operations().sync(*node_, false, caller);
      if (!sync_st.is_ok()) {
        return sync_st;
      }
    }
    return res;
  }

  [[nodiscard]] foundation::Expected<std::uint64_t> seek(
      std::int64_t offset_delta, GbxSeekOrigin origin,
      const OperationCallerContext& caller) noexcept {
    const auto usable = verify_open_and_fenced(false, false);
    if (!usable.is_ok()) {
      return usable;
    }
    if (node_->type() == GBX_NODE_PIPE_FIFO || node_->type() == GBX_NODE_SOCKET_NODE) {
      return foundation::Status{foundation::StatusCode::NotSupported};
    }

    std::uint64_t file_size = node_->cached_size_bytes();
    if (origin == GBX_SEEK_FROM_END || origin == GBX_SEEK_NEXT_DATA ||
        origin == GBX_SEEK_NEXT_HOLE) {
      const auto attr = node_->operations().get_attributes(*node_, caller);
      if (!attr.has_value()) {
        return attr.error();
      }
      file_size = attr->size_bytes;
    }

    foundation::ScopedLock guard(offset_lock_);
    std::uint64_t anchor = 0;
    switch (origin) {
      case GBX_SEEK_FROM_START:
      case GBX_SEEK_NEXT_DATA:
        anchor = (origin == GBX_SEEK_NEXT_DATA) ? offset_bytes_ : 0ULL;
        break;
      case GBX_SEEK_FROM_CURRENT:
        anchor = offset_bytes_;
        break;
      case GBX_SEEK_FROM_END:
      case GBX_SEEK_NEXT_HOLE:
        anchor = file_size;
        break;
      default:
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }

    std::uint64_t computed = 0;
    if (offset_delta >= 0) {
      const auto addend = static_cast<std::uint64_t>(offset_delta);
      const auto sum = foundation::checked_add(anchor, addend);
      if (!sum.has_value()) {
        return foundation::Status{foundation::StatusCode::OutOfRange};
      }
      computed = sum.value();
    } else {
      const auto subtrahend =
          (offset_delta == std::numeric_limits<std::int64_t>::min())
              ? (static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) + 1ULL)
              : static_cast<std::uint64_t>(-offset_delta);
      if (subtrahend > anchor) {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
      }
      computed = anchor - subtrahend;
    }

    if ((origin == GBX_SEEK_NEXT_DATA || origin == GBX_SEEK_NEXT_HOLE) && computed > file_size) {
      return foundation::Status{foundation::StatusCode::OutOfRange};
    }
    offset_bytes_ = computed;
    return computed;
  }

  [[nodiscard]] foundation::Expected<std::size_t> read_directory(
      std::span<GbxDirectoryEntry> out_entries, const OperationCallerContext& caller) noexcept {
    const auto usable = verify_open_and_fenced(true, false);
    if (!usable.is_ok()) {
      return usable;
    }
    if (!node_->is_directory()) {
      return foundation::Status{foundation::StatusCode::NotDirectory};
    }

    foundation::ScopedLock guard(offset_lock_);
    std::uint64_t next_cookie = directory_resume_cookie_;
    const auto res = node_->operations().read_directory(
        *node_, driver_session_cookie_, directory_resume_cookie_, out_entries, next_cookie, caller);
    if (res.has_value()) {
      directory_resume_cookie_ = next_cookie;
    }
    return res;
  }

  void rewind_directory() noexcept {
    foundation::ScopedLock guard(offset_lock_);
    directory_resume_cookie_ = 0;
  }

  [[nodiscard]] foundation::Expected<std::size_t> device_control(
      GbxIoctlCommand command, std::span<const std::uint8_t> input_buffer,
      std::span<std::uint8_t> output_buffer, const OperationCallerContext& caller) noexcept {
    const auto usable = verify_open_and_fenced(false, false);
    if (!usable.is_ok()) {
      return usable;
    }
    const GbxIoctlDirection dir = GBX_IOCTL_GET_DIRECTION(command);
    const std::uint32_t expected_bytes = GBX_IOCTL_GET_SIZE(command);
    if ((dir == GBX_IOCTL_DIR_WRITE || dir == GBX_IOCTL_DIR_READ_WRITE) &&
        input_buffer.size() < expected_bytes) {
      return foundation::Status{foundation::StatusCode::BufferTooSmall};
    }
    if ((dir == GBX_IOCTL_DIR_READ || dir == GBX_IOCTL_DIR_READ_WRITE) &&
        output_buffer.size() < expected_bytes) {
      return foundation::Status{foundation::StatusCode::BufferTooSmall};
    }
    auto res = node_->operations().device_control(*node_, driver_session_cookie_, command,
                                                  input_buffer, output_buffer, caller);
    refresh_wait_signals();
    return res;
  }

  [[nodiscard]] foundation::Status apply_advisory_lock(
      GbxAdvisoryLock lock_request, GbxProcessId caller_process_id) noexcept {
    const auto usable = verify_open_and_fenced(false, false);
    if (!usable.is_ok()) {
      return usable;
    }
    lock_request.owner_process_id = caller_process_id;
    const auto st = node_->advisory_locks().apply(lock_request);
    if (st.is_ok() && lock_request.lock_type != GBX_ADVISORY_LOCK_UNLOCK) {
      held_advisory_locks_.store(true, std::memory_order_release);
    }
    return st;
  }

  [[nodiscard]] foundation::Status sync(bool metadata_only,
                                        const OperationCallerContext& caller) noexcept {
    const auto usable = verify_open_and_fenced(false, false);
    if (!usable.is_ok()) {
      return usable;
    }
    return node_->operations().sync(*node_, metadata_only, caller);
  }

  void release_process_locks_on_descriptor_close(GbxProcessId closing_pid) noexcept {
    if (node_ && held_advisory_locks_.load(std::memory_order_acquire)) {
      node_->advisory_locks().release_all_for_process(closing_pid);
    }
  }

  void bind_reclaim_callback(ReclaimCallback fn, void* pool_context) noexcept {
    reclaim_fn_ = fn;
    reclaim_context_ = pool_context;
  }

  void destroy_self() noexcept override {
    close_underlying_once();
    if (reclaim_fn_ != nullptr) {
      const ReclaimCallback fn = reclaim_fn_;
      void* const ctx = reclaim_context_;
      fn(ctx, this);
    }
  }

 private:
  [[nodiscard]] foundation::Status verify_open_and_fenced(bool require_read,
                                                          bool require_write) const noexcept {
    if (!node_ || closed_.load(std::memory_order_acquire)) {
      return foundation::StatusCode::InvalidHandle;
    }
    const auto node_ok = node_->verify_usable(opened_media_generation_);
    if (!node_ok.is_ok()) {
      return node_ok;
    }
    if (superblock_ && superblock_->is_dead_removed()) {
      return foundation::StatusCode::MediaRemoved;
    }
    if (node_->is_device_node() && (mount_flags_ & GBX_MOUNT_FLAG_NO_DEVICES) != 0U) {
      return foundation::StatusCode::AccessDenied;
    }
    const GbxOpenFlags flags = open_flags();
    if (require_read && (flags & GBX_OPEN_READ) == 0U) {
      return foundation::StatusCode::InsufficientRights;
    }
    if (require_write) {
      if ((flags & GBX_OPEN_WRITE) == 0U) {
        return foundation::StatusCode::InsufficientRights;
      }
      if ((mount_flags_ & GBX_MOUNT_FLAG_READ_ONLY) != 0U) {
        return foundation::StatusCode::ReadOnlyFileSystem;
      }
    }
    return foundation::Status::ok();
  }

  void close_underlying_once() noexcept {
    if (closed_.exchange(true, std::memory_order_acq_rel)) {
      return;
    }
    if (node_) {
      if (held_advisory_locks_.load(std::memory_order_acquire) && opener_process_id_ != 0U) {
        node_->advisory_locks().release_all_for_process(opener_process_id_);
      }
      if (!node_->is_dead()) {
        (void)node_->operations().close_session(*node_, driver_session_cookie_,
                                                OperationCallerContext::kernel_privileged());
      }
    }
    if (superblock_) {
      superblock_->decrement_open_files();
    }
  }

  foundation::ReferencePointer<VirtualNode> node_{};
  foundation::ReferencePointer<Superblock> superblock_{};
  std::atomic<GbxOpenFlags> open_flags_{GBX_OPEN_NONE};
  GbxMountFlags mount_flags_{GBX_MOUNT_FLAG_NONE};
  GbxMediaGeneration opened_media_generation_{GBX_MEDIA_GENERATION_NONE};
  std::uint64_t driver_session_cookie_{0};
  GbxProcessId opener_process_id_{0};

  mutable foundation::SpinLock offset_lock_{};
  std::uint64_t offset_bytes_{0};
  std::uint64_t directory_resume_cookie_{0};

  std::atomic<bool> held_advisory_locks_{false};
  std::atomic<bool> closed_{false};
  ReclaimCallback reclaim_fn_{nullptr};
  void* reclaim_context_{nullptr};
};

}  // namespace gbx::kernel::virtual_file_system
