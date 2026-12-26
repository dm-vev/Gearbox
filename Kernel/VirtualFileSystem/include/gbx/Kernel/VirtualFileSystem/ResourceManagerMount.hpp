/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Virtual File System)
 * Module: GbxKernelVfs
 * File:   ResourceManagerMount.hpp
 *
 * Bridges VFS filesystem mounts to World1 ResourceManager server processes over
 * an abstract Send-Receive-Reply IPC transport, keeping Kernel/VirtualFileSystem
 * decoupled from Kernel/Messaging at compile time.
 */

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/WaitSet.h"
#include "gbx/Kernel/Abi/MemoryManagement/MemoryTypes.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/DeviceControl.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/ResourceManagerProtocol.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/VfsTypes.h"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/ReferenceCounted.hpp"
#include "gbx/Foundation/ScatterBuffer.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Kernel/MemoryManagement/VirtualMemoryObject.hpp"
#include "gbx/Kernel/VirtualFileSystem/FileSystemDriver.hpp"
#include "gbx/Kernel/VirtualFileSystem/Superblock.hpp"
#include "gbx/Kernel/VirtualFileSystem/VirtualNode.hpp"
#include "gbx/MemoryManagement/KernelObjectPool.hpp"

namespace gbx::kernel::virtual_file_system {

/// Decoupled synchronous Send-Receive-Reply IPC transport interface used by ResourceManagerMount.
/// Bound in Kernel/Core to Kernel/Messaging priority-inheriting channels to avoid circular deps.
class IResourceManagerTransport {
 public:
  virtual ~IResourceManagerTransport() = default;

  // Executes a synchronous zero-copy QNX-style Send-Receive-Reply transaction against the mounted
  // World1 ResourceManager server channel (`server_channel`).
  [[nodiscard]] virtual foundation::Expected<std::size_t> send_receive_scatter(
      GbxHandle server_channel,
      std::span<const foundation::ConstScatterBuffer> request_segments,
      std::span<const foundation::ScatterBuffer> reply_segments,
      GbxHandle* out_transferred_handle, GbxHandleRights* out_transferred_rights,
      foundation::Deadline deadline) noexcept = 0;

  // Sends an out-of-band non-blocking Cancel request / QNX pulse when a client call times out or is
  // interrupted so the World1 server aborts in-flight `cancelled_transaction_id`.
  [[nodiscard]] virtual foundation::Status notify_cancel_transaction(
      GbxHandle server_channel, GbxResourceTransactionId cancelled_transaction_id) noexcept = 0;

  // Resolves a transferred `VirtualMemoryObject` handle returned by `GBX_RESMGR_OP_MAP_VMO`.
  [[nodiscard]] virtual foundation::Expected<
      foundation::ReferencePointer<memory::VirtualMemoryObject>>
  resolve_transferred_vmo(GbxHandle transferred_handle,
                          GbxHandleRights required_rights) noexcept = 0;
};

struct RemoteNodeContext {
  GbxResourceNodeCookie server_node_cookie{GBX_RESOURCE_ROOT_NODE_COOKIE};
  std::uint32_t cache_ttl_ms{0};
  GbxSignalMask latest_server_signals{GBX_SIGNAL_READABLE | GBX_SIGNAL_WRITABLE};
  bool occupied{false};
};

// Complete VFS-to-IPC bridge mounting a World1 QNX/Plan 9 ResourceManager server channel
// directly into any `MountNamespace`.
template <std::size_t MaxRemoteNodes = 64>
class ResourceManagerMount final : public IVirtualNodeOperations, public ISuperblockOperations {
 public:
  ResourceManagerMount(IResourceManagerTransport& ipc_transport, GbxHandle server_channel,
                       GbxFileSystemDeviceId assigned_device_id, GbxMountFlags mount_flags,
                       GbxNodeType root_type = GBX_NODE_DIRECTORY,
                       std::string_view service_label = GBX_FS_TYPE_USER_RESOURCE_MANAGER) noexcept
      : transport_(ipc_transport),
        server_channel_(server_channel),
        superblock_(assigned_device_id, FileSystemKind::UserResourceManagerFs, mount_flags, 1U,
                    *this, this) {
    superblock_.set_custom_type_name(service_label);
    // Ensure Superblock is pinned by its owner mount lifetime (ref_count starts at 1).
    RemoteNodeContext* const root_ctx = allocate_node_context(GBX_RESOURCE_ROOT_NODE_COOKIE, 0U);
    if (root_ctx != nullptr) {
      VirtualNode* const root_vnode = node_pool_.create(
          &superblock_, assigned_device_id,
          static_cast<GbxVirtualNodeId>(GBX_RESOURCE_ROOT_NODE_COOKIE), root_type,
          (root_type == GBX_NODE_DIRECTORY) ? GBX_PERM_DEFAULT_DIRECTORY : GBX_PERM_DEFAULT_FILE,
          1U, *this, root_ctx);
      if (root_vnode != nullptr) {
        root_vnode->bind_reclaim_callback(&ResourceManagerMount::reclaim_pooled_vnode, this);
        superblock_.attach_root_node(foundation::ReferencePointer<VirtualNode>::adopt(root_vnode));
      }
    }
  }

  ResourceManagerMount(const ResourceManagerMount&) = delete;
  ResourceManagerMount& operator=(const ResourceManagerMount&) = delete;

  [[nodiscard]] Superblock& superblock() noexcept { return superblock_; }
  [[nodiscard]] foundation::ReferencePointer<Superblock> retain_superblock() noexcept {
    return foundation::ReferencePointer<Superblock>::retain(&superblock_);
  }
  [[nodiscard]] GbxHandle server_channel() const noexcept { return server_channel_; }

  // ==========================================================================
  // IVirtualNodeOperations — Translates VFS calls to ResourceManagerProtocol.h
  // ==========================================================================

  [[nodiscard]] foundation::Expected<foundation::ReferencePointer<VirtualNode>> lookup(
      VirtualNode& directory, std::string_view component_name,
      const OperationCallerContext& caller) noexcept override {
    if (component_name.empty() || component_name.size() >= GBX_VFS_MAX_PATH_BYTES) {
      return foundation::Status{foundation::StatusCode::InvalidArgument};
    }

    GbxResMgrWalkLookupRequest req{};
    const GbxResourceTransactionId tx_id = stamp_header(
        req.header, sizeof(req), GBX_RESMGR_OP_WALK_LOOKUP, GBX_RESMGR_MSG_FLAG_NONE, caller);
    req.start_dir_cookie = cookie_of(directory);
    req.component_count = 1U;
    req.relative_path_bytes = static_cast<std::uint32_t>(component_name.size());
    std::memcpy(req.relative_path, component_name.data(), component_name.size());

    GbxResMgrWalkLookupReply rep{};
    const auto rpc = execute_simple_rpc(tx_id, req, rep, caller.deadline);
    if (!rpc.is_ok()) {
      return rpc;
    }

    return materialize_remote_node(rep.target_node_cookie, rep.attributes, rep.cache_ttl_ms,
                                   rep.header.asserted_signals);
  }

  [[nodiscard]] foundation::Expected<foundation::ReferencePointer<VirtualNode>> create(
      VirtualNode& directory, std::string_view name, GbxOpenFlags open_flags,
      GbxNodePermissions permissions, const OperationCallerContext& caller) noexcept override {
    if (name.empty() || name.size() >= GBX_VFS_MAX_NAME_BYTES) {
      return foundation::Status{foundation::StatusCode::InvalidArgument};
    }

    GbxResMgrCreateRequest req{};
    const GbxResourceTransactionId tx_id = stamp_header(
        req.header, sizeof(req), GBX_RESMGR_OP_CREATE, GBX_RESMGR_MSG_FLAG_NONE, caller);
    req.parent_dir_cookie = cookie_of(directory);
    req.open_flags = open_flags;
    req.permissions = permissions;
    req.name_length = static_cast<std::uint16_t>(name.size());
    std::memcpy(req.name, name.data(), name.size());

    GbxResMgrCreateReply rep{};
    const auto rpc = execute_simple_rpc(tx_id, req, rep, caller.deadline);
    if (!rpc.is_ok()) {
      return rpc;
    }

    return materialize_remote_node(rep.created_node_cookie, rep.attributes, 0U,
                                   rep.header.asserted_signals);
  }

  [[nodiscard]] foundation::Expected<foundation::ReferencePointer<VirtualNode>> mkdir(
      VirtualNode& directory, std::string_view name, GbxNodePermissions permissions,
      const OperationCallerContext& caller) noexcept override {
    if (name.empty() || name.size() >= GBX_VFS_MAX_NAME_BYTES) {
      return foundation::Status{foundation::StatusCode::InvalidArgument};
    }

    GbxResMgrMkdirRequest req{};
    const GbxResourceTransactionId tx_id = stamp_header(
        req.header, sizeof(req), GBX_RESMGR_OP_MKDIR, GBX_RESMGR_MSG_FLAG_NONE, caller);
    req.parent_dir_cookie = cookie_of(directory);
    req.permissions = permissions;
    req.name_length = static_cast<std::uint16_t>(name.size());
    std::memcpy(req.name, name.data(), name.size());

    GbxResMgrMkdirReply rep{};
    const auto rpc = execute_simple_rpc(tx_id, req, rep, caller.deadline);
    if (!rpc.is_ok()) {
      return rpc;
    }

    rep.attributes.type = GBX_NODE_DIRECTORY;
    return materialize_remote_node(rep.dir_node_cookie, rep.attributes, 0U,
                                   rep.header.asserted_signals);
  }

  [[nodiscard]] foundation::Status unlink(
      VirtualNode& directory, std::string_view name,
      const OperationCallerContext& caller) noexcept override {
    return send_unlink_or_rmdir(directory, name, /*remove_directory=*/false, caller);
  }

  [[nodiscard]] foundation::Status rmdir(
      VirtualNode& directory, std::string_view name,
      const OperationCallerContext& caller) noexcept override {
    return send_unlink_or_rmdir(directory, name, /*remove_directory=*/true, caller);
  }

  [[nodiscard]] foundation::Status rename(
      VirtualNode& old_directory, std::string_view old_name, VirtualNode& new_directory,
      std::string_view new_name, const OperationCallerContext& caller) noexcept override {
    if (old_directory.superblock() != &superblock_ || new_directory.superblock() != &superblock_) {
      return foundation::StatusCode::CrossMountRename;
    }
    if (old_name.empty() || old_name.size() >= GBX_VFS_MAX_NAME_BYTES || new_name.empty() ||
        new_name.size() >= GBX_VFS_MAX_NAME_BYTES) {
      return foundation::StatusCode::InvalidArgument;
    }

    GbxResMgrRenameRequest req{};
    const GbxResourceTransactionId tx_id = stamp_header(
        req.header, sizeof(req), GBX_RESMGR_OP_RENAME, GBX_RESMGR_MSG_FLAG_NONE, caller);
    req.old_parent_cookie = cookie_of(old_directory);
    req.new_parent_cookie = cookie_of(new_directory);
    req.old_name_length = static_cast<std::uint16_t>(old_name.size());
    req.new_name_length = static_cast<std::uint16_t>(new_name.size());
    std::memcpy(req.old_name, old_name.data(), old_name.size());
    std::memcpy(req.new_name, new_name.data(), new_name.size());

    GbxResourceReplyHeader rep{};
    return execute_simple_rpc(tx_id, req, rep, caller.deadline);
  }

  [[nodiscard]] foundation::Expected<foundation::ReferencePointer<VirtualNode>> symlink(
      VirtualNode& directory, std::string_view link_name, std::string_view target_path,
      const OperationCallerContext& caller) noexcept override {
    if (link_name.empty() || link_name.size() >= GBX_VFS_MAX_NAME_BYTES || target_path.empty() ||
        target_path.size() >= GBX_VFS_MAX_PATH_BYTES) {
      return foundation::Status{foundation::StatusCode::InvalidArgument};
    }

    GbxResMgrSymlinkRequest req{};
    const GbxResourceTransactionId tx_id = stamp_header(
        req.header, sizeof(req), GBX_RESMGR_OP_SYMLINK, GBX_RESMGR_MSG_FLAG_NONE, caller);
    req.parent_dir_cookie = cookie_of(directory);
    req.link_name_length = static_cast<std::uint16_t>(link_name.size());
    req.target_path_length = static_cast<std::uint16_t>(target_path.size());
    std::memcpy(req.link_name, link_name.data(), link_name.size());
    std::memcpy(req.target_path, target_path.data(), target_path.size());

    GbxResMgrSymlinkReply rep{};
    const auto rpc = execute_simple_rpc(tx_id, req, rep, caller.deadline);
    if (!rpc.is_ok()) {
      return rpc;
    }
    rep.attributes.type = GBX_NODE_SYMBOLIC_LINK;
    return materialize_remote_node(rep.link_node_cookie, rep.attributes, 0U,
                                   rep.header.asserted_signals);
  }

  [[nodiscard]] foundation::Expected<std::uint64_t> remote_seek(
      VirtualNode& node, std::uint64_t driver_session_cookie, std::uint64_t current_offset,
      std::int64_t offset_delta, GbxSeekOrigin origin,
      const OperationCallerContext& caller) noexcept {
    GbxResMgrSeekRequest req{};
    const GbxResourceTransactionId tx_id = stamp_header(
        req.header, sizeof(req), GBX_RESMGR_OP_SEEK, GBX_RESMGR_MSG_FLAG_NONE, caller);
    req.node_cookie = cookie_of(node);
    req.session_id = driver_session_cookie;
    req.offset_delta = offset_delta;
    req.current_offset = current_offset;
    req.origin = origin;

    GbxResMgrSeekReply rep{};
    const auto rpc = execute_simple_rpc(tx_id, req, rep, caller.deadline);
    if (!rpc.is_ok()) {
      return rpc;
    }
    return rep.resulting_offset;
  }

  [[nodiscard]] foundation::Expected<std::size_t> readlink(
      VirtualNode& node, std::span<char> target_buffer,
      const OperationCallerContext& caller) noexcept override {
    if (target_buffer.empty()) {
      return foundation::Status{foundation::StatusCode::BufferTooSmall};
    }

    GbxResMgrReadRequest req{};
    const GbxResourceTransactionId tx_id = stamp_header(
        req.header, sizeof(req), GBX_RESMGR_OP_READLINK, GBX_RESMGR_MSG_FLAG_NONE, caller);
    req.node_cookie = cookie_of(node);
    req.requested_bytes = static_cast<std::uint32_t>(target_buffer.size());

    GbxResMgrReadReply rep{};
    const foundation::ConstScatterBuffer req_seg{reinterpret_cast<const std::uint8_t*>(&req),
                                                 sizeof(req)};
    const std::array<foundation::ScatterBuffer, 2> rep_segs{{
        {reinterpret_cast<std::uint8_t*>(&rep), sizeof(rep)},
        {reinterpret_cast<std::uint8_t*>(target_buffer.data()), target_buffer.size()},
    }};

    const auto rpc = execute_scatter_rpc(
        tx_id, std::span<const foundation::ConstScatterBuffer>{&req_seg, 1U}, rep_segs,
        rep.header, nullptr, nullptr, caller.deadline);
    if (!rpc.is_ok()) {
      return rpc;
    }
    const std::size_t n = (rep.bytes_transferred <= target_buffer.size()) ? rep.bytes_transferred
                                                                          : target_buffer.size();
    return n;
  }

  [[nodiscard]] foundation::Expected<GbxNodeAttributes> get_attributes(
      VirtualNode& node, const OperationCallerContext& caller) noexcept override {
    GbxResMgrStatRequest req{};
    const GbxResourceTransactionId tx_id = stamp_header(
        req.header, sizeof(req), GBX_RESMGR_OP_STAT, GBX_RESMGR_MSG_FLAG_NONE, caller);
    req.node_cookie = cookie_of(node);

    GbxResMgrStatReply rep{};
    const auto rpc = execute_simple_rpc(tx_id, req, rep, caller.deadline);
    if (!rpc.is_ok()) {
      return rpc;
    }
    node.set_cached_size_bytes(rep.attributes.size_bytes);
    node.set_cached_permissions(rep.attributes.permissions);
    update_node_signals(node, rep.header.asserted_signals);
    return rep.attributes;
  }

  [[nodiscard]] foundation::Expected<GbxNodeAttributes> set_attributes(
      VirtualNode& node, const GbxSetAttributesRequest& changes,
      const OperationCallerContext& caller) noexcept override {
    GbxResMgrSetAttrRequest req{};
    const GbxResourceTransactionId tx_id = stamp_header(
        req.header, sizeof(req), GBX_RESMGR_OP_SET_ATTR, GBX_RESMGR_MSG_FLAG_NONE, caller);
    req.node_cookie = cookie_of(node);
    req.changes = changes;
    req.changes.struct_size = sizeof(GbxSetAttributesRequest);

    GbxResMgrSetAttrReply rep{};
    const auto rpc = execute_simple_rpc(tx_id, req, rep, caller.deadline);
    if (!rpc.is_ok()) {
      return rpc;
    }
    node.set_cached_size_bytes(rep.updated_attributes.size_bytes);
    node.set_cached_permissions(rep.updated_attributes.permissions);
    return rep.updated_attributes;
  }

  [[nodiscard]] foundation::Status truncate(
      VirtualNode& node, std::uint64_t new_size_bytes,
      const OperationCallerContext& caller) noexcept override {
    GbxSetAttributesRequest changes{};
    changes.struct_size = sizeof(GbxSetAttributesRequest);
    changes.valid_mask = GBX_SET_ATTR_SIZE_BYTES;
    changes.size_bytes = new_size_bytes;
    const auto res = set_attributes(node, changes, caller);
    if (!res.has_value()) {
      return res.error();
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status sync(
      VirtualNode& node, bool metadata_only,
      const OperationCallerContext& caller) noexcept override {
    GbxResMgrFsyncRequest req{};
    const GbxResourceMessageFlags msg_flags =
        metadata_only ? GBX_RESMGR_MSG_FLAG_METADATA_ONLY_SYNC : GBX_RESMGR_MSG_FLAG_NONE;
    const GbxResourceTransactionId tx_id =
        stamp_header(req.header, sizeof(req), GBX_RESMGR_OP_FSYNC, msg_flags, caller);
    req.node_cookie = cookie_of(node);

    GbxResourceReplyHeader rep{};
    return execute_simple_rpc(tx_id, req, rep, caller.deadline);
  }

  [[nodiscard]] foundation::Expected<foundation::ReferencePointer<memory::VirtualMemoryObject>>
  acquire_pager_vmo(VirtualNode& node, GbxMemoryProtection requested_protection,
                    const OperationCallerContext& caller) noexcept override {
    GbxResMgrMapVmoRequest req{};
    const GbxResourceTransactionId tx_id = stamp_header(
        req.header, sizeof(req), GBX_RESMGR_OP_MAP_VMO, GBX_RESMGR_MSG_FLAG_NONE, caller);
    req.node_cookie = cookie_of(node);
    req.file_offset_bytes = 0;
    req.length_bytes = static_cast<std::uint32_t>(node.cached_size_bytes());
    req.requested_protection = requested_protection;

    GbxResMgrMapVmoReply rep{};
    const foundation::ConstScatterBuffer req_seg{reinterpret_cast<const std::uint8_t*>(&req),
                                                 sizeof(req)};
    const foundation::ScatterBuffer rep_seg{reinterpret_cast<std::uint8_t*>(&rep), sizeof(rep)};

    GbxHandle transferred_handle = GBX_HANDLE_INVALID;
    GbxHandleRights transferred_rights = GBX_RIGHT_NONE;
    const auto rpc = execute_scatter_rpc(
        tx_id, std::span<const foundation::ConstScatterBuffer>{&req_seg, 1U},
        std::span<const foundation::ScatterBuffer>{&rep_seg, 1U}, rep.header, &transferred_handle,
        &transferred_rights, caller.deadline);
    if (!rpc.is_ok()) {
      return rpc;
    }

    const GbxHandle effective_handle =
        (transferred_handle != GBX_HANDLE_INVALID) ? transferred_handle : rep.transferred_vmo_handle;
    GbxHandleRights required_rights = GBX_RIGHT_MAP_READ;
    if ((requested_protection & GBX_MEM_PROT_WRITE) != 0U) {
      required_rights |= GBX_RIGHT_MAP_WRITE;
    }
    if ((requested_protection & GBX_MEM_PROT_EXECUTE) != 0U) {
      required_rights |= GBX_RIGHT_MAP_EXECUTE;
    }
    return transport_.resolve_transferred_vmo(effective_handle, required_rights);
  }

  [[nodiscard]] foundation::Status open_session(
      VirtualNode& node, GbxOpenFlags open_flags, std::uint64_t& out_driver_session_cookie,
      const OperationCallerContext& caller) noexcept override {
    GbxResMgrOpenRequest req{};
    const GbxResourceMessageFlags msg_flags =
        ((open_flags & GBX_OPEN_NON_BLOCKING) != 0U) ? GBX_RESMGR_MSG_FLAG_NON_BLOCKING
                                                     : GBX_RESMGR_MSG_FLAG_NONE;
    const GbxResourceTransactionId tx_id =
        stamp_header(req.header, sizeof(req), GBX_RESMGR_OP_OPEN, msg_flags, caller);
    req.node_cookie = cookie_of(node);
    req.open_flags = open_flags;

    GbxResMgrOpenReply rep{};
    const auto rpc = execute_simple_rpc(tx_id, req, rep, caller.deadline);
    if (!rpc.is_ok()) {
      return rpc;
    }
    out_driver_session_cookie = rep.session_id;
    node.set_cached_size_bytes(rep.attributes.size_bytes);
    update_node_signals(node, rep.header.asserted_signals);
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status close_session(
      VirtualNode& node, std::uint64_t driver_session_cookie,
      const OperationCallerContext& caller) noexcept override {
    GbxResMgrCloseRequest req{};
    const GbxResourceTransactionId tx_id = stamp_header(
        req.header, sizeof(req), GBX_RESMGR_OP_CLOSE, GBX_RESMGR_MSG_FLAG_NONE, caller);
    req.node_cookie = cookie_of(node);
    req.session_id = driver_session_cookie;
    req.release_node_cookie = 0U;

    GbxResourceReplyHeader rep{};
    return execute_simple_rpc(tx_id, req, rep, caller.deadline);
  }

  [[nodiscard]] foundation::Expected<std::size_t> read_scatter(
      VirtualNode& node, std::uint64_t driver_session_cookie, std::uint64_t offset_bytes,
      std::span<const foundation::ScatterBuffer> buffers, GbxOpenFlags open_flags,
      const OperationCallerContext& caller) noexcept override {
    static constexpr std::size_t kMaxCallerScatter = 8;
    if (buffers.size() > kMaxCallerScatter) {
      return foundation::Status{foundation::StatusCode::InvalidArgument};
    }

    std::size_t requested_total = 0;
    for (const auto& seg : buffers) {
      requested_total += seg.length;
    }
    if (requested_total == 0) {
      return static_cast<std::size_t>(0);
    }

    GbxResMgrReadRequest req{};
    const GbxResourceMessageFlags msg_flags =
        ((open_flags & GBX_OPEN_NON_BLOCKING) != 0U) ? GBX_RESMGR_MSG_FLAG_NON_BLOCKING
                                                     : GBX_RESMGR_MSG_FLAG_NONE;
    const GbxResourceTransactionId tx_id =
        stamp_header(req.header, sizeof(req), GBX_RESMGR_OP_READ, msg_flags, caller);
    req.node_cookie = cookie_of(node);
    req.session_id = driver_session_cookie;
    req.offset_bytes = offset_bytes;
    req.requested_bytes = static_cast<std::uint32_t>(requested_total);
    req.open_flags = open_flags;

    GbxResMgrReadReply rep{};
    const foundation::ConstScatterBuffer req_seg{reinterpret_cast<const std::uint8_t*>(&req),
                                                 sizeof(req)};
    std::array<foundation::ScatterBuffer, 1U + kMaxCallerScatter> rep_segs{};
    rep_segs[0] = foundation::ScatterBuffer{reinterpret_cast<std::uint8_t*>(&rep), sizeof(rep)};
    for (std::size_t i = 0; i < buffers.size(); ++i) {
      rep_segs[1U + i] = buffers[i];
    }

    const auto rpc = execute_scatter_rpc(
        tx_id, std::span<const foundation::ConstScatterBuffer>{&req_seg, 1U},
        std::span<const foundation::ScatterBuffer>{rep_segs.data(), 1U + buffers.size()},
        rep.header, nullptr, nullptr, caller.deadline);
    if (!rpc.is_ok()) {
      return rpc;
    }
    update_node_signals(node, rep.header.asserted_signals);
    const std::size_t clamped =
        (rep.bytes_transferred <= requested_total) ? rep.bytes_transferred : requested_total;
    return clamped;
  }

  [[nodiscard]] foundation::Expected<std::size_t> write_scatter(
      VirtualNode& node, std::uint64_t driver_session_cookie, std::uint64_t offset_bytes,
      std::span<const foundation::ConstScatterBuffer> buffers, GbxOpenFlags open_flags,
      const OperationCallerContext& caller) noexcept override {
    static constexpr std::size_t kMaxCallerScatter = 8;
    if (buffers.size() > kMaxCallerScatter) {
      return foundation::Status{foundation::StatusCode::InvalidArgument};
    }

    std::size_t payload_total = 0;
    for (const auto& seg : buffers) {
      payload_total += seg.length;
    }
    if (payload_total == 0) {
      return static_cast<std::size_t>(0);
    }

    GbxResMgrWriteRequest req{};
    const GbxResourceMessageFlags msg_flags =
        ((open_flags & GBX_OPEN_NON_BLOCKING) != 0U) ? GBX_RESMGR_MSG_FLAG_NON_BLOCKING
                                                     : GBX_RESMGR_MSG_FLAG_NONE;
    const GbxResourceTransactionId tx_id =
        stamp_header(req.header, sizeof(req), GBX_RESMGR_OP_WRITE, msg_flags, caller);
    req.node_cookie = cookie_of(node);
    req.session_id = driver_session_cookie;
    req.offset_bytes = offset_bytes;
    req.payload_bytes = static_cast<std::uint32_t>(payload_total);
    req.open_flags = open_flags;

    std::array<foundation::ConstScatterBuffer, 1U + kMaxCallerScatter> req_segs{};
    req_segs[0] = foundation::ConstScatterBuffer{reinterpret_cast<const std::uint8_t*>(&req),
                                                 sizeof(req)};
    for (std::size_t i = 0; i < buffers.size(); ++i) {
      req_segs[1U + i] = buffers[i];
    }

    GbxResMgrWriteReply rep{};
    const foundation::ScatterBuffer rep_seg{reinterpret_cast<std::uint8_t*>(&rep), sizeof(rep)};

    const auto rpc = execute_scatter_rpc(
        tx_id,
        std::span<const foundation::ConstScatterBuffer>{req_segs.data(), 1U + buffers.size()},
        std::span<const foundation::ScatterBuffer>{&rep_seg, 1U}, rep.header, nullptr, nullptr,
        caller.deadline);
    if (!rpc.is_ok()) {
      return rpc;
    }
    if (rep.new_file_size_bytes > 0) {
      node.set_cached_size_bytes(rep.new_file_size_bytes);
    }
    update_node_signals(node, rep.header.asserted_signals);
    return static_cast<std::size_t>(rep.bytes_written);
  }

  [[nodiscard]] foundation::Expected<std::size_t> read_directory(
      VirtualNode& directory, std::uint64_t driver_session_cookie, std::uint64_t resume_cookie,
      std::span<GbxDirectoryEntry> out_entries, std::uint64_t& out_next_cookie,
      const OperationCallerContext& caller) noexcept override {
    if (out_entries.empty()) {
      return static_cast<std::size_t>(0);
    }

    GbxResMgrReadDirRequest req{};
    const GbxResourceTransactionId tx_id = stamp_header(
        req.header, sizeof(req), GBX_RESMGR_OP_READ_DIR, GBX_RESMGR_MSG_FLAG_NONE, caller);
    req.dir_node_cookie = cookie_of(directory);
    req.session_id = driver_session_cookie;
    req.resume_cookie = resume_cookie;
    req.max_entries = static_cast<std::uint32_t>(out_entries.size());
    req.max_reply_bytes =
        static_cast<std::uint32_t>(out_entries.size() * sizeof(GbxDirectoryEntry));

    GbxResMgrReadDirReply rep{};
    const foundation::ConstScatterBuffer req_seg{reinterpret_cast<const std::uint8_t*>(&req),
                                                 sizeof(req)};
    const std::array<foundation::ScatterBuffer, 2> rep_segs{{
        {reinterpret_cast<std::uint8_t*>(&rep), sizeof(rep)},
        {reinterpret_cast<std::uint8_t*>(out_entries.data()),
         out_entries.size() * sizeof(GbxDirectoryEntry)},
    }};

    const auto rpc = execute_scatter_rpc(
        tx_id, std::span<const foundation::ConstScatterBuffer>{&req_seg, 1U}, rep_segs,
        rep.header, nullptr, nullptr, caller.deadline);
    if (!rpc.is_ok()) {
      return rpc;
    }
    out_next_cookie = rep.next_resume_cookie;
    const std::size_t count =
        (rep.entry_count <= out_entries.size()) ? rep.entry_count : out_entries.size();
    return count;
  }

  [[nodiscard]] foundation::Expected<std::size_t> device_control(
      VirtualNode& node, std::uint64_t driver_session_cookie, GbxIoctlCommand command,
      std::span<const std::uint8_t> input_buffer, std::span<std::uint8_t> output_buffer,
      const OperationCallerContext& caller) noexcept override {
    GbxResMgrIoctlRequest req{};
    const GbxResourceTransactionId tx_id = stamp_header(
        req.header, sizeof(req), GBX_RESMGR_OP_IOCTL, GBX_RESMGR_MSG_FLAG_NONE, caller);
    req.node_cookie = cookie_of(node);
    req.session_id = driver_session_cookie;
    req.command = command;
    req.input_bytes = static_cast<std::uint32_t>(input_buffer.size());
    req.max_output_bytes = static_cast<std::uint32_t>(output_buffer.size());

    std::array<foundation::ConstScatterBuffer, 2> req_segs{{
        {reinterpret_cast<const std::uint8_t*>(&req), sizeof(req)},
        {input_buffer.data(), input_buffer.size()},
    }};
    const std::size_t req_seg_count = input_buffer.empty() ? 1U : 2U;

    GbxResMgrIoctlReply rep{};
    std::array<foundation::ScatterBuffer, 2> rep_segs{{
        {reinterpret_cast<std::uint8_t*>(&rep), sizeof(rep)},
        {output_buffer.data(), output_buffer.size()},
    }};
    const std::size_t rep_seg_count = output_buffer.empty() ? 1U : 2U;

    const auto rpc = execute_scatter_rpc(
        tx_id,
        std::span<const foundation::ConstScatterBuffer>{req_segs.data(), req_seg_count},
        std::span<const foundation::ScatterBuffer>{rep_segs.data(), rep_seg_count}, rep.header,
        nullptr, nullptr, caller.deadline);
    if (!rpc.is_ok()) {
      return rpc;
    }
    update_node_signals(node, rep.header.asserted_signals);
    const std::size_t produced =
        (rep.output_bytes <= output_buffer.size()) ? rep.output_bytes : output_buffer.size();
    return produced;
  }

  [[nodiscard]] GbxSignalMask query_readiness_signals(
      VirtualNode& node, std::uint64_t /*driver_session_cookie*/) noexcept override {
    if (node.is_dead() || superblock_.is_dead_removed()) {
      return GBX_SIGNAL_ERROR | GBX_SIGNAL_PEER_CLOSED;
    }
    const auto* const ctx = static_cast<const RemoteNodeContext*>(node.driver_private());
    return (ctx != nullptr) ? ctx->latest_server_signals
                            : (GBX_SIGNAL_READABLE | GBX_SIGNAL_WRITABLE);
  }

  // ==========================================================================
  // ISuperblockOperations
  // ==========================================================================

  [[nodiscard]] foundation::Expected<GbxFileSystemStats> query_stats(
      Superblock& /*sb*/, const OperationCallerContext& caller) noexcept override {
    GbxResourceRequestHeader req{};
    const GbxResourceTransactionId tx_id = stamp_header(
        req, sizeof(req), GBX_RESMGR_OP_STAT_FS, GBX_RESMGR_MSG_FLAG_NONE, caller);

    GbxResMgrStatFsReply rep{};
    const auto rpc = execute_simple_rpc(tx_id, req, rep, caller.deadline);
    if (!rpc.is_ok()) {
      return rpc;
    }
    return rep.stats;
  }

  [[nodiscard]] foundation::Status sync_file_system(
      Superblock& sb, const OperationCallerContext& caller) noexcept override {
    auto root = sb.root_node();
    if (!root) {
      return foundation::Status::ok();
    }
    return sync(*root, false, caller);
  }

 private:
  [[nodiscard]] static GbxResourceNodeCookie cookie_of(const VirtualNode& node) noexcept {
    const auto* const ctx = static_cast<const RemoteNodeContext*>(node.driver_private());
    return (ctx != nullptr) ? ctx->server_node_cookie : GBX_RESOURCE_ROOT_NODE_COOKIE;
  }

  static void update_node_signals(VirtualNode& node, GbxSignalMask signals) noexcept {
    auto* const ctx = static_cast<RemoteNodeContext*>(node.driver_private());
    if (ctx != nullptr && signals != GBX_SIGNAL_NONE) {
      ctx->latest_server_signals = signals;
    }
  }

  [[nodiscard]] GbxResourceTransactionId stamp_header(
      GbxResourceRequestHeader& hdr, std::uint32_t total_struct_size,
      GbxResourceManagerOpcode opcode, GbxResourceMessageFlags msg_flags,
      const OperationCallerContext& caller) noexcept {
    const GbxResourceTransactionId tx_id =
        next_transaction_id_.fetch_add(1ULL, std::memory_order_relaxed);
    hdr.struct_size = total_struct_size;
    hdr.magic = GBX_RESOURCE_MANAGER_MAGIC;
    hdr.protocol_version = GBX_RESOURCE_MANAGER_VERSION;
    hdr.opcode = opcode;
    hdr.flags = msg_flags;
    hdr.reserved = 0;
    hdr.transaction_id = tx_id;
    hdr.client_process_id = caller.process_id;
    hdr.client_thread_id = caller.thread_id;
    hdr.client_security_domain_id = caller.security_domain_id;
    hdr.reserved2 = 0;
    hdr.client_capabilities = caller.effective_capabilities;
    hdr.deadline_ns = caller.deadline.absolute_nanoseconds();
    return tx_id;
  }

  template <typename RequestStruct, typename ReplyStruct>
  [[nodiscard]] foundation::Status execute_simple_rpc(GbxResourceTransactionId tx_id,
                                                      const RequestStruct& request,
                                                      ReplyStruct& reply,
                                                      foundation::Deadline deadline) noexcept {
    const foundation::ConstScatterBuffer req_seg{reinterpret_cast<const std::uint8_t*>(&request),
                                                 sizeof(RequestStruct)};
    const foundation::ScatterBuffer rep_seg{reinterpret_cast<std::uint8_t*>(&reply),
                                            sizeof(ReplyStruct)};
    return execute_scatter_rpc(tx_id, std::span<const foundation::ConstScatterBuffer>{&req_seg, 1U},
                               std::span<const foundation::ScatterBuffer>{&rep_seg, 1U},
                               get_reply_header(reply), nullptr, nullptr, deadline);
  }

  [[nodiscard]] static GbxResourceReplyHeader& get_reply_header(
      GbxResourceReplyHeader& direct_hdr) noexcept {
    return direct_hdr;
  }

  template <typename Envelope>
  [[nodiscard]] static GbxResourceReplyHeader& get_reply_header(Envelope& env) noexcept {
    return env.header;
  }

  [[nodiscard]] foundation::Status execute_scatter_rpc(
      GbxResourceTransactionId tx_id,
      std::span<const foundation::ConstScatterBuffer> request_segments,
      std::span<const foundation::ScatterBuffer> reply_segments,
      const GbxResourceReplyHeader& parsed_reply_header, GbxHandle* out_handle,
      GbxHandleRights* out_rights, foundation::Deadline deadline) noexcept {
    const auto operational = superblock_.verify_operational();
    if (!operational.is_ok()) {
      return operational;
    }

    const auto ipc_res = transport_.send_receive_scatter(
        server_channel_, request_segments, reply_segments, out_handle, out_rights, deadline);
    if (!ipc_res.has_value()) {
      const foundation::Status err = ipc_res.error();
      if (err.code() == foundation::StatusCode::TimedOut ||
          err.code() == foundation::StatusCode::Canceled ||
          err.code() == foundation::StatusCode::Interrupted) {
        // Plan 9 Tflush / QNX unblock: notify World1 server that `tx_id` was cancelled.
        (void)transport_.notify_cancel_transaction(server_channel_, tx_id);
      } else if (err.code() == foundation::StatusCode::PeerClosed) {
        // Server daemon crashed or exited cleanly: mark mount dead so clients fail fast without
        // hanging or crashing World0!
        superblock_.force_unmount_surprise_removal();
      }
      return err;
    }

    if (ipc_res.value() < sizeof(GbxResourceReplyHeader) ||
        parsed_reply_header.magic != GBX_RESOURCE_MANAGER_MAGIC ||
        parsed_reply_header.transaction_id != tx_id) {
      return foundation::StatusCode::InternalError;
    }
    return foundation::Status{parsed_reply_header.status};
  }

  [[nodiscard]] foundation::Status send_unlink_or_rmdir(
      VirtualNode& directory, std::string_view name, bool remove_directory,
      const OperationCallerContext& caller) noexcept {
    if (name.empty() || name.size() >= GBX_VFS_MAX_NAME_BYTES) {
      return foundation::StatusCode::InvalidArgument;
    }

    GbxResMgrUnlinkRequest req{};
    const GbxResourceMessageFlags msg_flags =
        remove_directory ? GBX_RESMGR_MSG_FLAG_REMOVE_DIRECTORY : GBX_RESMGR_MSG_FLAG_NONE;
    const GbxResourceTransactionId tx_id =
        stamp_header(req.header, sizeof(req), GBX_RESMGR_OP_UNLINK, msg_flags, caller);
    req.parent_dir_cookie = cookie_of(directory);
    req.name_length = static_cast<std::uint16_t>(name.size());
    std::memcpy(req.name, name.data(), name.size());

    GbxResourceReplyHeader rep{};
    return execute_simple_rpc(tx_id, req, rep, caller.deadline);
  }

  [[nodiscard]] RemoteNodeContext* allocate_node_context(
      GbxResourceNodeCookie cookie, std::uint32_t ttl_ms,
      GbxSignalMask initial_signals = GBX_SIGNAL_READABLE | GBX_SIGNAL_WRITABLE) noexcept {
    foundation::ScopedLock guard(pool_lock_);
    for (auto& slot : node_contexts_) {
      if (!slot.occupied) {
        slot.occupied = true;
        slot.server_node_cookie = cookie;
        slot.cache_ttl_ms = ttl_ms;
        slot.latest_server_signals =
            (initial_signals != GBX_SIGNAL_NONE)
                ? initial_signals
                : static_cast<GbxSignalMask>(GBX_SIGNAL_READABLE | GBX_SIGNAL_WRITABLE);
        return &slot;
      }
    }
    return nullptr;
  }

  [[nodiscard]] foundation::Expected<foundation::ReferencePointer<VirtualNode>>
  materialize_remote_node(GbxResourceNodeCookie server_cookie, const GbxNodeAttributes& attr,
                          std::uint32_t ttl_ms, GbxSignalMask initial_signals) noexcept {
    RemoteNodeContext* const ctx = allocate_node_context(server_cookie, ttl_ms, initial_signals);
    if (ctx == nullptr) {
      return foundation::Status{foundation::StatusCode::OutOfMemory};
    }

    const GbxVirtualNodeId ino =
        (attr.node_id != 0ULL) ? attr.node_id : static_cast<GbxVirtualNodeId>(server_cookie);
    const GbxNodeType kind = (attr.type != GBX_NODE_UNKNOWN) ? attr.type : GBX_NODE_REGULAR_FILE;
    const GbxNodePermissions perms =
        (attr.permissions != GBX_PERM_NONE) ? attr.permissions : GBX_PERM_DEFAULT_FILE;

    VirtualNode* raw = nullptr;
    {
      foundation::ScopedLock guard(pool_lock_);
      raw = node_pool_.create(&superblock_, superblock_.device_id(), ino, kind, perms,
                              superblock_.media_generation(), *this, ctx);
    }
    if (raw == nullptr) {
      foundation::ScopedLock guard(pool_lock_);
      ctx->occupied = false;
      return foundation::Status{foundation::StatusCode::OutOfMemory};
    }

    raw->set_cached_size_bytes(attr.size_bytes);
    raw->bind_reclaim_callback(&ResourceManagerMount::reclaim_pooled_vnode, this);
    superblock_.register_live_node(*raw);
    return foundation::ReferencePointer<VirtualNode>::adopt(raw);
  }

  static void reclaim_pooled_vnode(void* raw_owner, VirtualNode* vnode) noexcept {
    auto* const self = static_cast<ResourceManagerMount*>(raw_owner);
    if (self == nullptr || vnode == nullptr) {
      return;
    }

    self->superblock_.unregister_live_node(*vnode);
    auto* const ctx = static_cast<RemoteNodeContext*>(vnode->driver_private());
    const GbxResourceNodeCookie released_cookie =
        (ctx != nullptr) ? ctx->server_node_cookie : 0ULL;

    // Plan 9 Tclunk: notify live server that kernel dropped the final reference to non-root node.
    if (released_cookie != 0ULL && released_cookie != GBX_RESOURCE_ROOT_NODE_COOKIE &&
        self->superblock_.is_active() && !vnode->is_dead()) {
      GbxResMgrCloseRequest req{};
      const GbxResourceTransactionId tx_id = self->stamp_header(
          req.header, sizeof(req), GBX_RESMGR_OP_CLOSE, GBX_RESMGR_MSG_FLAG_NONE,
          OperationCallerContext::kernel_privileged());
      req.node_cookie = released_cookie;
      req.session_id = GBX_RESOURCE_SESSION_NONE;
      req.release_node_cookie = 1U;
      GbxResourceReplyHeader rep{};
      (void)self->execute_simple_rpc(tx_id, req, rep,
                                     foundation::Deadline{100'000'000ULL});  // Bounded cleanup
    }

    foundation::ScopedLock guard(self->pool_lock_);
    if (ctx != nullptr) {
      ctx->occupied = false;
    }
    (void)self->node_pool_.destroy(vnode);
  }

  IResourceManagerTransport& transport_;
  GbxHandle server_channel_{GBX_HANDLE_INVALID};
  std::atomic<GbxResourceTransactionId> next_transaction_id_{1};
  Superblock superblock_;

  mutable foundation::SpinLock pool_lock_{};
  std::array<RemoteNodeContext, MaxRemoteNodes> node_contexts_{};
  gbx::memory::KernelObjectPool<VirtualNode, MaxRemoteNodes> node_pool_{};
};

// `IFileSystemDriver` factory adapter allowing `UserResourceManagerFs` mounts to be instantiated
// through `FileSystemDriverRegistry` alongside `FatExfat`, `LittleFs`, `DeviceFs`, `SystemFs`,
// `ServiceFs`, and `ProcessFs`.
template <std::size_t MaxMounts = 8, std::size_t MaxNodesPerMount = 64>
class UserResourceManagerFileSystemDriver final : public IFileSystemDriver {
 public:
  using MountBridge = ResourceManagerMount<MaxNodesPerMount>;

  explicit UserResourceManagerFileSystemDriver(IResourceManagerTransport& transport) noexcept
      : transport_(transport) {}

  [[nodiscard]] FileSystemKind kind() const noexcept override {
    return FileSystemKind::UserResourceManagerFs;
  }

  [[nodiscard]] bool requires_block_device() const noexcept override { return false; }

  [[nodiscard]] foundation::Expected<foundation::ReferencePointer<Superblock>> mount(
      const MountInstanceParameters& parameters,
      const OperationCallerContext& /*caller*/) noexcept override {
    if (parameters.resource_manager_channel == GBX_HANDLE_INVALID) {
      return foundation::Status{foundation::StatusCode::InvalidHandle};
    }

    MountBridge* bridge = nullptr;
    {
      foundation::ScopedLock guard(lock_);
      bridge = mount_pool_.create(
          transport_, parameters.resource_manager_channel, parameters.assigned_device_id,
          parameters.mount_flags, parameters.root_node_type,
          parameters.custom_label.empty() ? std::string_view{GBX_FS_TYPE_USER_RESOURCE_MANAGER}
                                          : parameters.custom_label.view());
    }
    if (bridge == nullptr) {
      return foundation::Status{foundation::StatusCode::QuotaExceeded};
    }

    bridge->superblock().bind_reclaim_callback(&reclaim_mount_bridge, this);
    if (!bridge->superblock().root_node()) {
      foundation::ScopedLock guard(lock_);
      (void)mount_pool_.destroy(bridge);
      return foundation::Status{foundation::StatusCode::OutOfMemory};
    }
    // Adopt the Superblock's initial reference count == 1 so final release reclaims `bridge`.
    return foundation::ReferencePointer<Superblock>::adopt(&bridge->superblock());
  }

 private:
  static void reclaim_mount_bridge(void* raw_driver, Superblock* sb) noexcept {
    auto* const self = static_cast<UserResourceManagerFileSystemDriver*>(raw_driver);
    auto* const bridge = static_cast<MountBridge*>(sb != nullptr ? sb->driver_context() : nullptr);
    if (self != nullptr && bridge != nullptr) {
      foundation::ScopedLock guard(self->lock_);
      (void)self->mount_pool_.destroy(bridge);
    }
  }

  IResourceManagerTransport& transport_;
  mutable foundation::SpinLock lock_{};
  gbx::memory::KernelObjectPool<MountBridge, MaxMounts> mount_pool_{};
};

}  // namespace gbx::kernel::virtual_file_system

namespace gbx::kernel {
namespace filesystem = virtual_file_system;
}  // namespace gbx::kernel
