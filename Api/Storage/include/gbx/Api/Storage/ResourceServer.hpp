/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiStorage
 * File:   ResourceServer.hpp
 *
 * Layer 2 VFS file, directory, path, locking, and key-value storage API header for resource server.
 * Primary types: ResourceNodeCookieTag, ResourceSessionIdTag, ResourceTransactionIdTag, ResourceOpcode.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

#include "gbx/Api/Ipc/CallerCredentials.hpp"
#include "gbx/Api/Ipc/MessageHeader.hpp"
#include "gbx/Api/Ipc/RpcEndpoint.hpp"
#include "gbx/Api/Storage/DirectoryEntry.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/FileAttributes.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/Storage/VolumeManager.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/EventLoop.hpp"
#include "gbx/Api/System/MemoryMappedRegion.hpp"
#include "gbx/Api/System/WaitSignal.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/CheckedMath.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/PathView.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::storage {

struct ResourceNodeCookieTag {};
using ResourceNodeCookie = foundation::StrongId<ResourceNodeCookieTag, std::uint64_t>;
inline constexpr ResourceNodeCookie kRootResourceNodeCookie{1ULL};

struct ResourceSessionIdTag {};
using ResourceSessionId = foundation::StrongId<ResourceSessionIdTag, std::uint64_t>;

struct ResourceTransactionIdTag {};
using ResourceTransactionId = foundation::StrongId<ResourceTransactionIdTag, std::uint64_t>;

// Complete 20-operation ResourceManager wire opcode catalog matching frozen
// `GbxResourceManagerOpcode` (`ResourceManagerProtocol.h:32-54`) 1-to-1.
enum class ResourceOpcode : std::uint16_t {
  None = 0U,
  WalkLookup = 1U,
  Open = 2U,
  Create = 3U,
  Read = 4U,
  Write = 5U,
  Seek = 6U,
  Stat = 7U,
  SetAttr = 8U,
  ReadDir = 9U,
  Mkdir = 10U,
  Unlink = 11U,
  Rename = 12U,
  Ioctl = 13U,
  Fsync = 14U,
  MapVmo = 15U,
  Close = 16U,
  Cancel = 17U,
  StatFs = 18U,
  Readlink = 19U,
  Symlink = 20U,
};

// Kernel-authenticated caller and transaction metadata delivered to `ResourceServer` virtual hooks.
struct ResourceCallContext {
  ResourceTransactionId transaction_id{};
  ipc::CallerCredentials caller{};
  foundation::Deadline deadline{foundation::Deadline::infinite()};
  bool non_blocking{false};
};

struct ResourceLookupResult {
  ResourceNodeCookie node_cookie{kRootResourceNodeCookie};
  FileAttributes attributes{};
  std::uint32_t resolved_components{1U};
  std::uint32_t cache_ttl_milliseconds{0U};  // 0 = dynamic node; >0 = cacheable in VFS dcache
  system::SignalMask asserted_signals{system::WaitSignal::Readable | system::WaitSignal::Writable};
};

struct ResourceOpenResult {
  ResourceSessionId session_id{};
  FileAttributes attributes{};
  system::SignalMask initial_signals{system::WaitSignal::Readable | system::WaitSignal::Writable};
};

struct ResourceCreateResult {
  ResourceNodeCookie created_node_cookie{};
  ResourceSessionId session_id{};
  FileAttributes attributes{};
  system::SignalMask initial_signals{system::WaitSignal::Readable | system::WaitSignal::Writable};
};

struct ResourceMkdirResult {
  ResourceNodeCookie directory_cookie{};
  FileAttributes attributes{};
  system::SignalMask asserted_signals{system::WaitSignal::Readable | system::WaitSignal::Writable};
};

struct ResourceSymlinkResult {
  ResourceNodeCookie link_node_cookie{};
  FileAttributes attributes{};
  system::SignalMask asserted_signals{system::WaitSignal::Readable};
};

struct ResourceReadResult {
  std::uint32_t bytes_transferred{0U};
  bool end_of_file{false};
  system::SignalMask asserted_signals{system::WaitSignal::Readable | system::WaitSignal::Writable};
};

struct ResourceWriteResult {
  std::uint32_t bytes_written{0U};
  std::uint64_t updated_file_size_bytes{0ULL};
  system::SignalMask asserted_signals{system::WaitSignal::Readable | system::WaitSignal::Writable};
};

struct ResourceReadDirResult {
  std::uint32_t entry_count{0U};
  std::uint64_t next_resume_cookie{0ULL};
  bool reached_end{true};
};

struct ResourceDeviceControlResult {
  std::uint32_t output_bytes{0U};
  std::uint32_t device_return_value{0U};
  system::SignalMask asserted_signals{system::WaitSignal::Readable | system::WaitSignal::Writable};
};

struct ResourceSharedMemoryResult {
  system::DescriptorHandle vmo_handle{};
  system::HandleRights granted_rights{system::HandleRight::MapRead | system::HandleRight::Read};
  std::uint64_t vmo_base_offset_bytes{0ULL};
};

// Fluent builder configuring how an `Environment/*` `ResourceServer` attaches into the VFS tree.
class ResourceMountConfig {
 public:
  static constexpr std::size_t kMaxServiceLabelBytes = 23U;

  ResourceMountConfig() noexcept = default;

  explicit ResourceMountConfig(const Path& target_mount_path,
                               std::string_view label = "UserResourceServer") noexcept
      : mount_path_(target_mount_path) {
    label_valid_ = service_label_.assign(label);
  }

  ResourceMountConfig& set_mount_path(const Path& target_mount_path) noexcept {
    mount_path_ = target_mount_path;
    return *this;
  }

  ResourceMountConfig& set_service_label(std::string_view label) noexcept {
    label_valid_ = service_label_.assign(label);
    return *this;
  }

  ResourceMountConfig& set_bind_mode(MountBindMode mode) noexcept {
    bind_mode_ = mode;
    return *this;
  }

  ResourceMountConfig& set_mount_flags(MountFlags mnt_flags) noexcept {
    mount_flags_ = mnt_flags;
    return *this;
  }

  ResourceMountConfig& set_root_node_kind(NodeKind root_kind) noexcept {
    root_node_kind_ = root_kind;
    return *this;
  }

  ResourceMountConfig& set_max_concurrent_transactions(std::uint16_t max_in_flight) noexcept {
    max_concurrent_transactions_ = max_in_flight;
    return *this;
  }

  [[nodiscard]] const Path& mount_path() const noexcept { return mount_path_; }
  [[nodiscard]] std::string_view service_label() const noexcept { return service_label_.view(); }
  [[nodiscard]] MountBindMode bind_mode() const noexcept { return bind_mode_; }
  [[nodiscard]] MountFlags mount_flags() const noexcept { return mount_flags_; }
  [[nodiscard]] NodeKind root_node_kind() const noexcept { return root_node_kind_; }
  [[nodiscard]] std::uint16_t max_concurrent_transactions() const noexcept {
    return max_concurrent_transactions_;
  }

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (mount_path_.empty() || !mount_path_.is_absolute() || mount_path_.has_dot_segments()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (!label_valid_ || service_label_.empty() || max_concurrent_transactions_ == 0U) {
      return foundation::StatusCode::InvalidArgument;
    }
    return foundation::Status::ok();
  }

 private:
  Path mount_path_{};
  foundation::StaticString<kMaxServiceLabelBytes> service_label_{};
  bool label_valid_{true};
  MountBindMode bind_mode_{MountBindMode::Replace};
  MountFlags mount_flags_{};
  NodeKind root_node_kind_{NodeKind::Directory};
  std::uint16_t max_concurrent_transactions_{8U};
};

namespace detail::resmgr_wire {

// Binary-exact Layer-2 mirror of `Kernel/Abi/VirtualFileSystem/ResourceManagerProtocol.h` and
// `VfsTypes.h` verified via compile-time `sizeof` assertions without importing `Kernel/` headers.
inline constexpr std::uint32_t kProtocolMagic = 0x524D4752U;  // "RMGR"
inline constexpr std::uint16_t kProtocolVersion = 1U;
inline constexpr std::size_t kWireMaxPathBytes = 256U;
inline constexpr std::size_t kWireMaxNameBytes = 64U;
inline constexpr std::size_t kWireMaxFsTypeBytes = 24U;

inline constexpr std::uint16_t kWireFlagNone = 0U;
inline constexpr std::uint16_t kWireFlagNonBlocking = (1U << 0);
inline constexpr std::uint16_t kWireFlagHasTransferHandle = (1U << 1);
inline constexpr std::uint16_t kWireFlagRemoveDirectory = (1U << 2);
inline constexpr std::uint16_t kWireFlagMetadataOnlySync = (1U << 3);

struct WireNodeAttributes {
  std::uint32_t struct_size;
  std::uint32_t device_id;
  std::uint64_t node_id;
  std::uint8_t type;
  std::uint8_t attribute_flags;
  std::uint16_t permissions;
  std::uint32_t link_count;
  std::uint32_t preferred_io_block_bytes;
  std::uint32_t media_generation;
  std::uint64_t size_bytes;
  std::uint64_t allocated_bytes;
  std::uint64_t created_wall_ns;
  std::uint64_t modified_wall_ns;
  std::uint64_t accessed_wall_ns;
  std::uint64_t metadata_changed_wall_ns;
  std::uint64_t generation;
};
static_assert(sizeof(WireNodeAttributes) == 88U);
static_assert(std::is_trivially_copyable_v<WireNodeAttributes>);

struct WireSetAttributesRequest {
  std::uint32_t struct_size;
  std::uint32_t valid_mask;
  std::uint16_t permissions;
  std::uint8_t attribute_flags;
  std::uint8_t reserved[5];
  std::uint64_t size_bytes;
  std::uint64_t created_wall_ns;
  std::uint64_t modified_wall_ns;
  std::uint64_t accessed_wall_ns;
};
static_assert(sizeof(WireSetAttributesRequest) == 48U);
static_assert(std::is_trivially_copyable_v<WireSetAttributesRequest>);

struct WireDirectoryEntry {
  std::uint32_t struct_size;
  std::uint32_t device_id;
  std::uint64_t node_id;
  std::uint64_t next_cookie;
  std::uint64_t size_bytes;
  std::uint64_t modified_wall_ns;
  std::uint8_t type;
  std::uint8_t entry_flags;
  std::uint16_t name_length;
  std::uint32_t reserved;
  char name[kWireMaxNameBytes];
};
static_assert(sizeof(WireDirectoryEntry) == 112U);
static_assert(std::is_trivially_copyable_v<WireDirectoryEntry>);

struct WireFileSystemStats {
  std::uint32_t struct_size;
  std::uint32_t device_id;
  std::uint64_t total_bytes;
  std::uint64_t free_bytes;
  std::uint64_t available_bytes;
  std::uint64_t total_nodes;
  std::uint64_t free_nodes;
  std::uint32_t block_size_bytes;
  std::uint32_t cluster_size_bytes;
  std::uint32_t mount_flags;
  std::uint32_t media_generation;
  std::uint32_t max_name_bytes;
  std::uint32_t reserved;
  char fs_type_name[kWireMaxFsTypeBytes];
};
static_assert(sizeof(WireFileSystemStats) == 96U);
static_assert(std::is_trivially_copyable_v<WireFileSystemStats>);

struct WireRequestHeader {
  std::uint32_t struct_size;
  std::uint32_t magic;
  std::uint16_t protocol_version;
  std::uint16_t opcode;
  std::uint16_t flags;
  std::uint16_t reserved;
  std::uint64_t transaction_id;
  std::uint32_t client_process_id;
  std::uint32_t client_thread_id;
  std::uint32_t client_security_domain_id;
  std::uint32_t reserved2;
  std::uint64_t client_capabilities;
  std::uint64_t deadline_ns;
};
static_assert(sizeof(WireRequestHeader) == 56U);
static_assert(std::is_trivially_copyable_v<WireRequestHeader>);

struct WireReplyHeader {
  std::uint32_t struct_size;
  std::uint32_t magic;
  std::uint16_t opcode;
  std::uint16_t flags;
  std::int32_t status;
  std::uint64_t transaction_id;
  std::uint32_t asserted_signals;
  std::uint32_t reserved;
};
static_assert(sizeof(WireReplyHeader) == 32U);
static_assert(std::is_trivially_copyable_v<WireReplyHeader>);

struct WireWalkLookupRequest {
  WireRequestHeader header;
  std::uint64_t start_dir_cookie;
  std::uint32_t component_count;
  std::uint32_t relative_path_bytes;
  char relative_path[kWireMaxPathBytes];
};
struct WireWalkLookupReply {
  WireReplyHeader header;
  std::uint32_t resolved_steps;
  std::uint32_t cache_ttl_ms;
  std::uint64_t target_node_cookie;
  WireNodeAttributes attributes;
};

struct WireOpenRequest {
  WireRequestHeader header;
  std::uint64_t node_cookie;
  std::uint32_t open_flags;
  std::uint32_t reserved;
};
struct WireOpenReply {
  WireReplyHeader header;
  std::uint64_t session_id;
  WireNodeAttributes attributes;
};

struct WireCreateRequest {
  WireRequestHeader header;
  std::uint64_t parent_dir_cookie;
  std::uint32_t open_flags;
  std::uint16_t permissions;
  std::uint16_t name_length;
  char name[kWireMaxNameBytes];
};
struct WireCreateReply {
  WireReplyHeader header;
  std::uint64_t created_node_cookie;
  std::uint64_t session_id;
  WireNodeAttributes attributes;
};

struct WireReadRequest {
  WireRequestHeader header;
  std::uint64_t node_cookie;
  std::uint64_t session_id;
  std::uint64_t offset_bytes;
  std::uint32_t requested_bytes;
  std::uint32_t open_flags;
};
struct WireReadReply {
  WireReplyHeader header;
  std::uint32_t bytes_transferred;
  std::uint32_t end_of_file;
};

struct WireWriteRequest {
  WireRequestHeader header;
  std::uint64_t node_cookie;
  std::uint64_t session_id;
  std::uint64_t offset_bytes;
  std::uint32_t payload_bytes;
  std::uint32_t open_flags;
};
struct WireWriteReply {
  WireReplyHeader header;
  std::uint32_t bytes_written;
  std::uint32_t reserved;
  std::uint64_t new_file_size_bytes;
};

struct WireSeekRequest {
  WireRequestHeader header;
  std::uint64_t node_cookie;
  std::uint64_t session_id;
  std::int64_t offset_delta;
  std::uint64_t current_offset;
  std::uint8_t origin;
  std::uint8_t reserved[7];
};
struct WireSeekReply {
  WireReplyHeader header;
  std::uint64_t resulting_offset;
};

struct WireStatRequest {
  WireRequestHeader header;
  std::uint64_t node_cookie;
  std::uint64_t session_id;
};
struct WireStatReply {
  WireReplyHeader header;
  WireNodeAttributes attributes;
};

struct WireSetAttrRequest {
  WireRequestHeader header;
  std::uint64_t node_cookie;
  std::uint64_t session_id;
  WireSetAttributesRequest changes;
};
struct WireSetAttrReply {
  WireReplyHeader header;
  WireNodeAttributes updated_attributes;
};

struct WireReadDirRequest {
  WireRequestHeader header;
  std::uint64_t dir_node_cookie;
  std::uint64_t session_id;
  std::uint64_t resume_cookie;
  std::uint32_t max_entries;
  std::uint32_t max_reply_bytes;
};
struct WireReadDirReply {
  WireReplyHeader header;
  std::uint64_t next_resume_cookie;
  std::uint32_t entry_count;
  std::uint32_t reached_end;
};

struct WireMkdirRequest {
  WireRequestHeader header;
  std::uint64_t parent_dir_cookie;
  std::uint16_t permissions;
  std::uint16_t name_length;
  std::uint32_t reserved;
  char name[kWireMaxNameBytes];
};
struct WireMkdirReply {
  WireReplyHeader header;
  std::uint64_t dir_node_cookie;
  WireNodeAttributes attributes;
};

struct WireUnlinkRequest {
  WireRequestHeader header;
  std::uint64_t parent_dir_cookie;
  std::uint16_t name_length;
  std::uint16_t reserved[3];
  char name[kWireMaxNameBytes];
};

struct WireRenameRequest {
  WireRequestHeader header;
  std::uint64_t old_parent_cookie;
  std::uint64_t new_parent_cookie;
  std::uint16_t old_name_length;
  std::uint16_t new_name_length;
  std::uint32_t flags;
  char old_name[kWireMaxNameBytes];
  char new_name[kWireMaxNameBytes];
};

struct WireIoctlRequest {
  WireRequestHeader header;
  std::uint64_t node_cookie;
  std::uint64_t session_id;
  std::uint32_t command;
  std::uint32_t input_bytes;
  std::uint32_t max_output_bytes;
  std::uint32_t reserved;
};
struct WireIoctlReply {
  WireReplyHeader header;
  std::uint32_t output_bytes;
  std::uint32_t device_return_value;
};

struct WireFsyncRequest {
  WireRequestHeader header;
  std::uint64_t node_cookie;
  std::uint64_t session_id;
};

struct WireMapVmoRequest {
  WireRequestHeader header;
  std::uint64_t node_cookie;
  std::uint64_t session_id;
  std::uint64_t file_offset_bytes;
  std::uint32_t length_bytes;
  std::uint32_t requested_protection;
};
struct WireMapVmoReply {
  WireReplyHeader header;
  std::uint32_t transferred_vmo_handle;
  std::uint32_t granted_rights;
  std::uint64_t vmo_base_offset_bytes;
};

struct WireCloseRequest {
  WireRequestHeader header;
  std::uint64_t node_cookie;
  std::uint64_t session_id;
  std::uint8_t release_node_cookie;
  std::uint8_t reserved[7];
};

struct WireCancelRequest {
  WireRequestHeader header;
  std::uint64_t target_transaction_id;
  std::uint64_t session_id;
};

struct WireStatFsReply {
  WireReplyHeader header;
  WireFileSystemStats stats;
};

struct WireSymlinkRequest {
  WireRequestHeader header;
  std::uint64_t parent_dir_cookie;
  std::uint16_t link_name_length;
  std::uint16_t target_path_length;
  std::uint32_t reserved;
  char link_name[kWireMaxNameBytes];
  char target_path[kWireMaxPathBytes];
};
struct WireSymlinkReply {
  WireReplyHeader header;
  std::uint64_t link_node_cookie;
  WireNodeAttributes attributes;
};

[[nodiscard]] constexpr std::uint64_t utc_to_wall_ns(const system::UtcTimestamp& ts) noexcept {
  if (ts.unix_seconds <= 0) {
    return (ts.unix_seconds == 0) ? static_cast<std::uint64_t>(ts.nanoseconds) : 0ULL;
  }
  constexpr std::uint64_t kNsPerSec = 1'000'000'000ULL;
  const auto secs = static_cast<std::uint64_t>(ts.unix_seconds);
  const auto prod = foundation::checked_mul(secs, kNsPerSec);
  if (!prod.has_value()) {
    return std::numeric_limits<std::uint64_t>::max();
  }
  const auto sum =
      foundation::checked_add(prod.value(), static_cast<std::uint64_t>(ts.nanoseconds));
  return sum.has_value() ? sum.value() : std::numeric_limits<std::uint64_t>::max();
}

[[nodiscard]] constexpr system::UtcTimestamp wall_ns_to_utc(std::uint64_t wall_ns) noexcept {
  if (wall_ns == 0ULL) {
    return system::UtcTimestamp::epoch();
  }
  constexpr std::uint64_t kNsPerSec = 1'000'000'000ULL;
  return system::UtcTimestamp::from_components_normalized(
      static_cast<std::int64_t>(wall_ns / kNsPerSec),
      static_cast<std::int64_t>(wall_ns % kNsPerSec));
}

[[nodiscard]] constexpr WireNodeAttributes to_wire_attributes(
    const FileAttributes& attr) noexcept {
  WireNodeAttributes out{};
  out.struct_size = static_cast<std::uint32_t>(sizeof(WireNodeAttributes));
  out.device_id = attr.device_id.raw();
  out.node_id = attr.node_id.raw();
  out.type = static_cast<std::uint8_t>(attr.kind);
  out.attribute_flags = static_cast<std::uint8_t>(attr.attribute_flags.bits() & 0xFFU);
  out.permissions = attr.permissions.wire_bits16();
  out.link_count = attr.link_count;
  out.preferred_io_block_bytes = attr.preferred_io_block_bytes;
  out.media_generation = attr.media_generation.raw();
  out.size_bytes = attr.size_bytes;
  out.allocated_bytes = attr.allocated_bytes;
  out.created_wall_ns = utc_to_wall_ns(attr.created_utc);
  out.modified_wall_ns = utc_to_wall_ns(attr.modified_utc);
  out.accessed_wall_ns = utc_to_wall_ns(attr.accessed_utc);
  out.metadata_changed_wall_ns = utc_to_wall_ns(attr.metadata_changed_utc);
  out.generation = attr.node_generation;
  return out;
}

[[nodiscard]] constexpr AttributeUpdateRequest from_wire_set_attributes(
    const WireSetAttributesRequest& wire) noexcept {
  AttributeUpdateRequest out{};
  if ((wire.valid_mask & static_cast<std::uint32_t>(AttributeUpdateField::Permissions)) != 0U) {
    out.set_permissions(PermissionMask{PermissionMask::Base{wire.permissions}});
  }
  if ((wire.valid_mask & static_cast<std::uint32_t>(AttributeUpdateField::AttributeFlags)) != 0U) {
    out.set_attribute_flags(FileAttributeFlags{wire.attribute_flags});
  }
  if ((wire.valid_mask & static_cast<std::uint32_t>(AttributeUpdateField::SizeBytes)) != 0U) {
    out.set_size_bytes(wire.size_bytes);
  }
  if ((wire.valid_mask & static_cast<std::uint32_t>(AttributeUpdateField::CreatedTime)) != 0U) {
    out.set_created_utc(wall_ns_to_utc(wire.created_wall_ns));
  }
  if ((wire.valid_mask & static_cast<std::uint32_t>(AttributeUpdateField::ModifiedTime)) != 0U) {
    out.set_modified_utc(wall_ns_to_utc(wire.modified_wall_ns));
  }
  if ((wire.valid_mask & static_cast<std::uint32_t>(AttributeUpdateField::AccessedTime)) != 0U) {
    out.set_accessed_utc(wall_ns_to_utc(wire.accessed_wall_ns));
  }
  return out;
}

[[nodiscard]] inline WireDirectoryEntry to_wire_directory_entry(const DirectoryEntry& entry) noexcept {
  WireDirectoryEntry out{};
  out.struct_size = static_cast<std::uint32_t>(sizeof(WireDirectoryEntry));
  out.device_id = entry.device_id().raw();
  out.node_id = entry.node_id().raw();
  out.next_cookie = entry.resume_cookie();
  out.size_bytes = entry.size_bytes();
  out.modified_wall_ns = entry.modified_utc_ns();
  out.type = static_cast<std::uint8_t>(entry.kind());
  out.entry_flags = static_cast<std::uint8_t>(entry.entry_flags().bits() & 0xFFU);
  const std::string_view sv = entry.name();
  const std::size_t copy_len =
      (sv.size() < kWireMaxNameBytes) ? sv.size() : (kWireMaxNameBytes - 1U);
  out.name_length = static_cast<std::uint16_t>(copy_len);
  if (copy_len > 0U) {
    std::memcpy(out.name, sv.data(), copy_len);
  }
  out.name[copy_len] = '\0';
  return out;
}

[[nodiscard]] inline WireFileSystemStats to_wire_fs_stats(
    const FileSystemUsageStats& stats) noexcept {
  WireFileSystemStats out{};
  out.struct_size = static_cast<std::uint32_t>(sizeof(WireFileSystemStats));
  out.device_id = stats.device_id.raw();
  out.total_bytes = stats.total_bytes;
  out.free_bytes = stats.free_bytes;
  out.available_bytes = stats.available_bytes;
  out.total_nodes = stats.total_nodes;
  out.free_nodes = stats.free_nodes;
  out.block_size_bytes = stats.block_size_bytes;
  out.cluster_size_bytes = stats.cluster_size_bytes;
  out.mount_flags = stats.mount_flags.bits();
  out.media_generation = stats.media_generation.raw();
  out.max_name_bytes = stats.max_name_bytes;
  const std::string_view fs_sv = stats.fs_type.view();
  const std::size_t copy_len =
      (fs_sv.size() < kWireMaxFsTypeBytes) ? fs_sv.size() : (kWireMaxFsTypeBytes - 1U);
  if (copy_len > 0U) {
    std::memcpy(out.fs_type_name, fs_sv.data(), copy_len);
  }
  out.fs_type_name[copy_len] = '\0';
  return out;
}

[[nodiscard]] inline std::string_view bounded_wire_string(
    const char* buf, std::size_t declared_len, std::size_t array_capacity) noexcept {
  if (declared_len >= array_capacity) {
    return {};
  }
  const std::string_view sv{buf, declared_len};
  for (char ch : sv) {
    if (ch == '\0') {
      return {};
    }
  }
  return sv;
}

}  // namespace detail::resmgr_wire

// Clean C++20 base class enabling any isolated user-space `Environment/*` service (e.g. `/srv/mesh`,
// `/srv/clipboard`, `/srv/audio`, `/srv/gnss`, archive mounters) to mount a Plan 9 / QNX-style
// synthetic directory or virtual device tree directly into the Gearbox6 VirtualFileSystem across
// all 20 frozen `ResourceOpcode` operations.
class ResourceServer {
 public:
  static constexpr std::size_t kInlineWireRequestBytes = 512U;

  ResourceServer() noexcept = default;
  ResourceServer(const ResourceServer&) = delete;
  ResourceServer& operator=(const ResourceServer&) = delete;
  virtual ~ResourceServer() noexcept { (void)unmount(true); }

  // Attaches a kernel ResourceManager channel at `config.mount_path()`.
  // Requires `ProcessCapability::FileSystemResourceManager` (or `FileSystemPrivateMount`).
  [[nodiscard]] foundation::Status mount(const ResourceMountConfig& config) noexcept;

  // Detaches the mounted tree and closes the server dispatch endpoint.
  foundation::Status unmount(bool lazy_detach = false) noexcept;

  [[nodiscard]] bool is_mounted() const noexcept { return server_endpoint_.is_valid(); }
  [[nodiscard]] const Path& mounted_path() const noexcept { return mounted_path_; }
  [[nodiscard]] system::BorrowedHandle server_channel_handle() const noexcept {
    return server_endpoint_.handle();
  }

  void request_stop() noexcept { stop_requested_.store(true, std::memory_order_release); }
  [[nodiscard]] bool is_stop_requested() const noexcept {
    return stop_requested_.load(std::memory_order_acquire);
  }

  // Services at most one VFS request transaction up to `deadline`.
  [[nodiscard]] foundation::Expected<bool> pump_once(
      foundation::Deadline deadline = foundation::Deadline::immediate()) noexcept {
    if (!server_endpoint_.is_valid()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    std::array<std::uint8_t, kInlineWireRequestBytes> inline_buf{};
    auto event_res = server_endpoint_.receive_request(inline_buf, {}, deadline);
    if (!event_res.has_value()) {
      const foundation::StatusCode code = event_res.error().code();
      if (code == foundation::StatusCode::TimedOut || code == foundation::StatusCode::QueueEmpty ||
          code == foundation::StatusCode::WouldBlock) {
        return false;
      }
      return foundation::unexpected(event_res.error());
    }
    (void)dispatch_incoming_event(std::move(event_res.value()), inline_buf);
    return true;
  }

  // Runs the ResourceServer coroutine dispatch loop on `event_loop` via `WaitSet` readiness
  // suspension until `request_stop()` or `PeerClosed` / unmount.
  [[nodiscard]] coroutines::Task<foundation::Status> run_forever(
      system::EventLoop& event_loop) noexcept {
    if (!server_endpoint_.is_valid()) {
      co_return foundation::Status{foundation::StatusCode::InvalidState};
    }
    stop_requested_.store(false, std::memory_order_release);
    std::array<std::uint8_t, kInlineWireRequestBytes> inline_buf{};

    while (!is_stop_requested() && server_endpoint_.is_valid()) {
      auto event_res = co_await server_endpoint_.async_receive_request(
          inline_buf, {}, foundation::Deadline::infinite(), &event_loop);
      if (!event_res.has_value()) {
        if (is_stop_requested() ||
            event_res.error().code() == foundation::StatusCode::PeerClosed ||
            event_res.error().code() == foundation::StatusCode::Canceled) {
          co_return foundation::Status::ok();
        }
        co_return event_res.error();
      }
      (void)dispatch_incoming_event(std::move(event_res.value()), inline_buf);
    }
    co_return foundation::Status::ok();
  }

  // Dispatches a single received `RpcEndpoint` event across all 20 `ResourceOpcode` operations.
  foundation::Status dispatch_incoming_event(
      ipc::ReceivedRpcEvent&& event, std::span<const std::uint8_t> inline_request_bytes) noexcept {
    if (const auto unblock_token = event.as_client_unblock_token(); unblock_token.has_value()) {
      const auto info = server_endpoint_.query_client_unblock(unblock_token.value());
      (void)info;
      on_cancel(ResourceTransactionId{unblock_token.value().raw()}, ResourceSessionId{});
      return foundation::Status::ok();
    }

    ipc::IncomingRpcRequest* const req_ptr = event.request_if();
    if (req_ptr == nullptr) {
      return foundation::Status::ok();
    }
    ipc::IncomingRpcRequest req_event = std::move(*req_ptr);

    if (req_event.inline_copied_bytes < sizeof(detail::resmgr_wire::WireRequestHeader) ||
        inline_request_bytes.size() < sizeof(detail::resmgr_wire::WireRequestHeader)) {
      return server_endpoint_.reply_error(
          std::move(req_event.reply_token), req_event.header,
          foundation::Status{foundation::StatusCode::InvalidArgument});
    }

    detail::resmgr_wire::WireRequestHeader wire_hdr{};
    std::memcpy(&wire_hdr, inline_request_bytes.data(), sizeof(wire_hdr));
    if (wire_hdr.magic != detail::resmgr_wire::kProtocolMagic ||
        wire_hdr.protocol_version != detail::resmgr_wire::kProtocolVersion ||
        wire_hdr.struct_size < sizeof(detail::resmgr_wire::WireRequestHeader)) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::AbiVersionMismatch});
    }

    const std::size_t inline_avail =
        (req_event.inline_copied_bytes <= inline_request_bytes.size())
            ? req_event.inline_copied_bytes
            : inline_request_bytes.size();
    const std::span<const std::uint8_t> wire_bytes = inline_request_bytes.first(inline_avail);

    ResourceCallContext ctx{};
    ctx.transaction_id = ResourceTransactionId{wire_hdr.transaction_id};
    ctx.caller = req_event.caller;
    if (wire_hdr.client_process_id != 0U) {
      ctx.caller.sender_process_id = system::ProcessId{wire_hdr.client_process_id};
      ctx.caller.sender_thread_id = system::ThreadId{wire_hdr.client_thread_id};
      ctx.caller.security_domain_id = system::SecurityDomainId{wire_hdr.client_security_domain_id};
      ctx.caller.effective_capability_mask =
          system::ProcessCapabilityMask{wire_hdr.client_capabilities};
    }
    ctx.deadline = foundation::Deadline{wire_hdr.deadline_ns};
    ctx.non_blocking =
        ((wire_hdr.flags & detail::resmgr_wire::kWireFlagNonBlocking) != 0U);

    switch (static_cast<ResourceOpcode>(wire_hdr.opcode)) {
      case ResourceOpcode::WalkLookup:
        return dispatch_walk_lookup(ctx, std::move(req_event), wire_hdr, wire_bytes);
      case ResourceOpcode::Open:
        return dispatch_open(ctx, std::move(req_event), wire_hdr, wire_bytes);
      case ResourceOpcode::Create:
        return dispatch_create(ctx, std::move(req_event), wire_hdr, wire_bytes);
      case ResourceOpcode::Read:
        return dispatch_read(ctx, std::move(req_event), wire_hdr, wire_bytes);
      case ResourceOpcode::Write:
        return dispatch_write(ctx, std::move(req_event), wire_hdr, wire_bytes);
      case ResourceOpcode::Seek:
        return dispatch_seek(ctx, std::move(req_event), wire_hdr, wire_bytes);
      case ResourceOpcode::Stat:
        return dispatch_stat(ctx, std::move(req_event), wire_hdr, wire_bytes);
      case ResourceOpcode::SetAttr:
        return dispatch_set_attr(ctx, std::move(req_event), wire_hdr, wire_bytes);
      case ResourceOpcode::ReadDir:
        return dispatch_read_dir(ctx, std::move(req_event), wire_hdr, wire_bytes);
      case ResourceOpcode::Mkdir:
        return dispatch_mkdir(ctx, std::move(req_event), wire_hdr, wire_bytes);
      case ResourceOpcode::Unlink:
        return dispatch_unlink(ctx, std::move(req_event), wire_hdr, wire_bytes);
      case ResourceOpcode::Rename:
        return dispatch_rename(ctx, std::move(req_event), wire_hdr, wire_bytes);
      case ResourceOpcode::Ioctl:
        return dispatch_ioctl(ctx, std::move(req_event), wire_hdr, wire_bytes);
      case ResourceOpcode::Fsync:
        return dispatch_fsync(ctx, std::move(req_event), wire_hdr, wire_bytes);
      case ResourceOpcode::MapVmo:
        return dispatch_map_vmo(ctx, std::move(req_event), wire_hdr, wire_bytes);
      case ResourceOpcode::Close:
        return dispatch_close(ctx, std::move(req_event), wire_hdr, wire_bytes);
      case ResourceOpcode::Cancel:
        return dispatch_cancel(std::move(req_event), wire_hdr, wire_bytes);
      case ResourceOpcode::StatFs:
        return dispatch_stat_fs(ctx, std::move(req_event), wire_hdr);
      case ResourceOpcode::Readlink:
        return dispatch_readlink(ctx, std::move(req_event), wire_hdr, wire_bytes);
      case ResourceOpcode::Symlink:
        return dispatch_symlink(ctx, std::move(req_event), wire_hdr, wire_bytes);
      case ResourceOpcode::None:
        break;
    }
    return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                  foundation::Status{foundation::StatusCode::NotSupported});
  }

 protected:
  // --- Overridable VFS operation hooks across all 20 frozen `ResourceOpcode` operations ---

  // 1. `WalkLookup` (`GBX_RESMGR_OP_WALK_LOOKUP`)
  [[nodiscard]] virtual foundation::Expected<ResourceLookupResult> on_lookup(
      [[maybe_unused]] const ResourceCallContext& context,
      [[maybe_unused]] ResourceNodeCookie start_directory_cookie,
      [[maybe_unused]] foundation::PathView relative_path) noexcept {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::NotFound});
  }

  // 2. `Open` (`GBX_RESMGR_OP_OPEN`)
  [[nodiscard]] virtual foundation::Expected<ResourceOpenResult> on_open(
      [[maybe_unused]] const ResourceCallContext& context,
      [[maybe_unused]] ResourceNodeCookie node_cookie,
      [[maybe_unused]] OpenFlags open_flags) noexcept {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::NotSupported});
  }

  // 3. `Create` (`GBX_RESMGR_OP_CREATE`)
  [[nodiscard]] virtual foundation::Expected<ResourceCreateResult> on_create(
      [[maybe_unused]] const ResourceCallContext& context,
      [[maybe_unused]] ResourceNodeCookie parent_directory_cookie,
      [[maybe_unused]] std::string_view entry_name,
      [[maybe_unused]] OpenFlags open_flags,
      [[maybe_unused]] PermissionMask permissions) noexcept {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::ReadOnlyFileSystem});
  }

  // 4. `Read` (`GBX_RESMGR_OP_READ`)
  [[nodiscard]] virtual foundation::Expected<ResourceReadResult> on_read(
      [[maybe_unused]] const ResourceCallContext& context,
      [[maybe_unused]] ResourceNodeCookie node_cookie,
      [[maybe_unused]] ResourceSessionId session_id,
      [[maybe_unused]] std::uint64_t offset_bytes,
      [[maybe_unused]] std::span<std::uint8_t> destination) noexcept {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::NotSupported});
  }

  // 5. `Write` (`GBX_RESMGR_OP_WRITE`)
  [[nodiscard]] virtual foundation::Expected<ResourceWriteResult> on_write(
      [[maybe_unused]] const ResourceCallContext& context,
      [[maybe_unused]] ResourceNodeCookie node_cookie,
      [[maybe_unused]] ResourceSessionId session_id,
      [[maybe_unused]] std::uint64_t offset_bytes,
      [[maybe_unused]] std::span<const std::uint8_t> source) noexcept {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::ReadOnlyFileSystem});
  }

  // 6. `Seek` (`GBX_RESMGR_OP_SEEK`, including `NextData` / `NextHole` custom seek validation)
  [[nodiscard]] virtual foundation::Expected<std::uint64_t> on_seek(
      [[maybe_unused]] const ResourceCallContext& context,
      [[maybe_unused]] ResourceNodeCookie node_cookie,
      [[maybe_unused]] ResourceSessionId session_id,
      [[maybe_unused]] std::uint64_t current_offset_bytes,
      [[maybe_unused]] std::int64_t offset_delta_bytes,
      [[maybe_unused]] SeekOrigin origin) noexcept {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::NotSupported});
  }

  // 7. `Stat` (`GBX_RESMGR_OP_STAT`)
  [[nodiscard]] virtual foundation::Expected<FileAttributes> on_stat(
      [[maybe_unused]] const ResourceCallContext& context,
      [[maybe_unused]] ResourceNodeCookie node_cookie,
      [[maybe_unused]] ResourceSessionId session_id) noexcept {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::NotSupported});
  }

  // 8. `SetAttr` (`GBX_RESMGR_OP_SET_ATTR`: permissions, flags, timestamps, and `ftruncate` size)
  [[nodiscard]] virtual foundation::Expected<FileAttributes> on_set_attributes(
      [[maybe_unused]] const ResourceCallContext& context,
      [[maybe_unused]] ResourceNodeCookie node_cookie,
      [[maybe_unused]] ResourceSessionId session_id,
      [[maybe_unused]] const AttributeUpdateRequest& changes) noexcept {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::ReadOnlyFileSystem});
  }

  // 9. `ReadDir` (`GBX_RESMGR_OP_READ_DIR`)
  [[nodiscard]] virtual foundation::Expected<ResourceReadDirResult> on_read_dir(
      [[maybe_unused]] const ResourceCallContext& context,
      [[maybe_unused]] ResourceNodeCookie directory_cookie,
      [[maybe_unused]] ResourceSessionId session_id,
      [[maybe_unused]] std::uint64_t resume_cookie,
      [[maybe_unused]] std::span<DirectoryEntry> out_entries) noexcept {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::NotDirectory});
  }

  // 10. `Mkdir` (`GBX_RESMGR_OP_MKDIR`)
  [[nodiscard]] virtual foundation::Expected<ResourceMkdirResult> on_mkdir(
      [[maybe_unused]] const ResourceCallContext& context,
      [[maybe_unused]] ResourceNodeCookie parent_directory_cookie,
      [[maybe_unused]] std::string_view directory_name,
      [[maybe_unused]] PermissionMask permissions) noexcept {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::ReadOnlyFileSystem});
  }

  // 11. `Unlink` (`GBX_RESMGR_OP_UNLINK`; `remove_directory == true` for `rmdir`)
  [[nodiscard]] virtual foundation::Status on_unlink(
      [[maybe_unused]] const ResourceCallContext& context,
      [[maybe_unused]] ResourceNodeCookie parent_directory_cookie,
      [[maybe_unused]] std::string_view entry_name,
      [[maybe_unused]] bool remove_directory) noexcept {
    return foundation::StatusCode::ReadOnlyFileSystem;
  }

  // 12. `Rename` (`GBX_RESMGR_OP_RENAME`)
  [[nodiscard]] virtual foundation::Status on_rename(
      [[maybe_unused]] const ResourceCallContext& context,
      [[maybe_unused]] ResourceNodeCookie old_parent_cookie,
      [[maybe_unused]] std::string_view old_name,
      [[maybe_unused]] ResourceNodeCookie new_parent_cookie,
      [[maybe_unused]] std::string_view new_name,
      [[maybe_unused]] std::uint32_t rename_flags) noexcept {
    return foundation::StatusCode::ReadOnlyFileSystem;
  }

  // 13. `Ioctl` (`GBX_RESMGR_OP_IOCTL`)
  [[nodiscard]] virtual foundation::Expected<ResourceDeviceControlResult> on_device_control(
      [[maybe_unused]] const ResourceCallContext& context,
      [[maybe_unused]] ResourceNodeCookie node_cookie,
      [[maybe_unused]] ResourceSessionId session_id,
      [[maybe_unused]] DeviceControlCommand command,
      [[maybe_unused]] std::span<const std::uint8_t> input_bytes,
      [[maybe_unused]] std::span<std::uint8_t> output_bytes) noexcept {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::NotSupported});
  }

  // 14. `Fsync` (`GBX_RESMGR_OP_FSYNC`; forwards `GBX_RESMGR_MSG_FLAG_METADATA_ONLY_SYNC`)
  [[nodiscard]] virtual foundation::Status on_sync(
      [[maybe_unused]] const ResourceCallContext& context,
      [[maybe_unused]] ResourceNodeCookie node_cookie,
      [[maybe_unused]] ResourceSessionId session_id,
      [[maybe_unused]] bool metadata_only) noexcept {
    return foundation::Status::ok();
  }

  // 15. `MapVmo` (`GBX_RESMGR_OP_MAP_VMO`)
  [[nodiscard]] virtual foundation::Expected<ResourceSharedMemoryResult> on_map_shared_memory(
      [[maybe_unused]] const ResourceCallContext& context,
      [[maybe_unused]] ResourceNodeCookie node_cookie,
      [[maybe_unused]] ResourceSessionId session_id,
      [[maybe_unused]] std::uint64_t file_offset_bytes,
      [[maybe_unused]] std::size_t length_bytes,
      [[maybe_unused]] system::MapProtection requested_protection) noexcept {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::NotSupported});
  }

  // 16. `Close` (`GBX_RESMGR_OP_CLOSE`; `release_node_cookie == true` on Plan 9 Tclunk final drop)
  virtual void on_close([[maybe_unused]] const ResourceCallContext& context,
                        [[maybe_unused]] ResourceNodeCookie node_cookie,
                        [[maybe_unused]] ResourceSessionId session_id,
                        [[maybe_unused]] bool release_node_cookie) noexcept {}

  // 17. `Cancel` (`GBX_RESMGR_OP_CANCEL` / QNX `ClientUnblock` pulse)
  virtual void on_cancel([[maybe_unused]] ResourceTransactionId canceled_transaction_id,
                         [[maybe_unused]] ResourceSessionId session_id) noexcept {}

  // 18. `StatFs` (`GBX_RESMGR_OP_STAT_FS`)
  [[nodiscard]] virtual foundation::Expected<FileSystemUsageStats> on_stat_fs(
      [[maybe_unused]] const ResourceCallContext& context) noexcept {
    FileSystemUsageStats stats{};
    stats.health = VolumeHealth::Healthy;
    (void)stats.fs_type.assign(service_label_.empty() ? "UserResourceManager"
                                                      : service_label_.view());
    return stats;
  }

  // 19. `Readlink` (`GBX_RESMGR_OP_READLINK`)
  [[nodiscard]] virtual foundation::Expected<std::size_t> on_readlink(
      [[maybe_unused]] const ResourceCallContext& context,
      [[maybe_unused]] ResourceNodeCookie node_cookie,
      [[maybe_unused]] std::span<char> target_buffer) noexcept {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::NotSupported});
  }

  // 20. `Symlink` (`GBX_RESMGR_OP_SYMLINK`)
  [[nodiscard]] virtual foundation::Expected<ResourceSymlinkResult> on_symlink(
      [[maybe_unused]] const ResourceCallContext& context,
      [[maybe_unused]] ResourceNodeCookie parent_directory_cookie,
      [[maybe_unused]] std::string_view link_name,
      [[maybe_unused]] std::string_view target_path) noexcept {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::ReadOnlyFileSystem});
  }

 private:
  template <typename WireRequestType>
  [[nodiscard]] static bool decode_fixed_request(std::span<const std::uint8_t> bytes,
                                                 WireRequestType& out_req) noexcept {
    if (bytes.size() < sizeof(WireRequestType)) {
      return false;
    }
    std::memcpy(&out_req, bytes.data(), sizeof(WireRequestType));
    return true;
  }

  static void populate_reply_header(detail::resmgr_wire::WireReplyHeader& rep_hdr,
                                    std::size_t struct_bytes,
                                    const detail::resmgr_wire::WireRequestHeader& req_hdr,
                                    foundation::Status op_status,
                                    system::SignalMask signals = {},
                                    std::uint16_t flags = 0U) noexcept {
    rep_hdr.struct_size = static_cast<std::uint32_t>(struct_bytes);
    rep_hdr.magic = detail::resmgr_wire::kProtocolMagic;
    rep_hdr.opcode = req_hdr.opcode;
    rep_hdr.flags = flags;
    rep_hdr.status = op_status.raw();
    rep_hdr.transaction_id = req_hdr.transaction_id;
    rep_hdr.asserted_signals = signals.bits();
    rep_hdr.reserved = 0U;
  }

  template <typename WireReplyType>
  [[nodiscard]] foundation::Status send_wire_reply(
      ipc::ReplyToken&& token, const ipc::MessageHeader& ipc_req_hdr,
      const WireReplyType& reply_struct) noexcept {
    const ipc::MessageHeader ipc_rep_hdr = ipc::MessageHeader::make_reply(
        ipc_req_hdr, static_cast<std::uint32_t>(sizeof(WireReplyType)), foundation::Status::ok());
    return server_endpoint_.reply(
        std::move(token), ipc_rep_hdr,
        std::span<const std::uint8_t>{reinterpret_cast<const std::uint8_t*>(&reply_struct),
                                      sizeof(WireReplyType)});
  }

  [[nodiscard]] foundation::Status send_wire_status_reply(
      ipc::ReplyToken&& token, const ipc::MessageHeader& ipc_req_hdr,
      const detail::resmgr_wire::WireRequestHeader& wire_req_hdr, foundation::Status op_status,
      system::SignalMask signals = {}) noexcept {
    detail::resmgr_wire::WireReplyHeader rep{};
    populate_reply_header(rep, sizeof(rep), wire_req_hdr, op_status, signals);
    return send_wire_reply(std::move(token), ipc_req_hdr, rep);
  }

  [[nodiscard]] foundation::Status dispatch_walk_lookup(
      const ResourceCallContext& ctx, ipc::IncomingRpcRequest&& req_event,
      const detail::resmgr_wire::WireRequestHeader& wire_hdr,
      std::span<const std::uint8_t> wire_bytes) noexcept {
    detail::resmgr_wire::WireWalkLookupRequest req{};
    if (!decode_fixed_request(wire_bytes, req)) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const std::string_view rel_sv = detail::resmgr_wire::bounded_wire_string(
        req.relative_path, req.relative_path_bytes, detail::resmgr_wire::kWireMaxPathBytes);
    if (req.relative_path_bytes > 0U && rel_sv.empty()) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const auto res =
        on_lookup(ctx, ResourceNodeCookie{req.start_dir_cookie}, foundation::PathView{rel_sv});
    if (!res.has_value()) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    res.error());
    }
    detail::resmgr_wire::WireWalkLookupReply rep{};
    populate_reply_header(rep.header, sizeof(rep), wire_hdr, foundation::Status::ok(),
                          res.value().asserted_signals);
    rep.resolved_steps = res.value().resolved_components;
    rep.cache_ttl_ms = res.value().cache_ttl_milliseconds;
    rep.target_node_cookie = res.value().node_cookie.raw();
    rep.attributes = detail::resmgr_wire::to_wire_attributes(res.value().attributes);
    return send_wire_reply(std::move(req_event.reply_token), req_event.header, rep);
  }

  [[nodiscard]] foundation::Status dispatch_open(
      const ResourceCallContext& ctx, ipc::IncomingRpcRequest&& req_event,
      const detail::resmgr_wire::WireRequestHeader& wire_hdr,
      std::span<const std::uint8_t> wire_bytes) noexcept {
    detail::resmgr_wire::WireOpenRequest req{};
    if (!decode_fixed_request(wire_bytes, req)) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const auto res =
        on_open(ctx, ResourceNodeCookie{req.node_cookie}, OpenFlags{req.open_flags});
    if (!res.has_value()) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    res.error());
    }
    detail::resmgr_wire::WireOpenReply rep{};
    populate_reply_header(rep.header, sizeof(rep), wire_hdr, foundation::Status::ok(),
                          res.value().initial_signals);
    rep.session_id = res.value().session_id.raw();
    rep.attributes = detail::resmgr_wire::to_wire_attributes(res.value().attributes);
    return send_wire_reply(std::move(req_event.reply_token), req_event.header, rep);
  }

  [[nodiscard]] foundation::Status dispatch_create(
      const ResourceCallContext& ctx, ipc::IncomingRpcRequest&& req_event,
      const detail::resmgr_wire::WireRequestHeader& wire_hdr,
      std::span<const std::uint8_t> wire_bytes) noexcept {
    detail::resmgr_wire::WireCreateRequest req{};
    if (!decode_fixed_request(wire_bytes, req)) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const std::string_view name_sv = detail::resmgr_wire::bounded_wire_string(
        req.name, req.name_length, detail::resmgr_wire::kWireMaxNameBytes);
    if (name_sv.empty() || name_sv == "." || name_sv == ".." ||
        name_sv.find('/') != std::string_view::npos) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const auto res = on_create(ctx, ResourceNodeCookie{req.parent_dir_cookie}, name_sv,
                               OpenFlags{req.open_flags},
                               PermissionMask{PermissionMask::Base{req.permissions}});
    if (!res.has_value()) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    res.error());
    }
    detail::resmgr_wire::WireCreateReply rep{};
    populate_reply_header(rep.header, sizeof(rep), wire_hdr, foundation::Status::ok(),
                          res.value().initial_signals);
    rep.created_node_cookie = res.value().created_node_cookie.raw();
    rep.session_id = res.value().session_id.raw();
    rep.attributes = detail::resmgr_wire::to_wire_attributes(res.value().attributes);
    return send_wire_reply(std::move(req_event.reply_token), req_event.header, rep);
  }

  [[nodiscard]] foundation::Status dispatch_read(
      const ResourceCallContext& ctx, ipc::IncomingRpcRequest&& req_event,
      const detail::resmgr_wire::WireRequestHeader& wire_hdr,
      std::span<const std::uint8_t> wire_bytes) noexcept {
    detail::resmgr_wire::WireReadRequest req{};
    if (!decode_fixed_request(wire_bytes, req)) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const std::size_t reply_cap =
        (req_event.max_reply_bytes > sizeof(detail::resmgr_wire::WireReadReply))
            ? (static_cast<std::size_t>(req_event.max_reply_bytes) -
               sizeof(detail::resmgr_wire::WireReadReply))
            : 0U;
    const std::size_t max_bytes =
        (req.requested_bytes <= reply_cap) ? static_cast<std::size_t>(req.requested_bytes)
                                           : reply_cap;

    static constexpr std::size_t kChunkBytes = 512U;
    std::array<std::uint8_t, kChunkBytes> chunk{};
    std::size_t total_transferred = 0U;
    bool hit_eof = false;
    system::SignalMask latest_signals{system::WaitSignal::Readable | system::WaitSignal::Writable};

    if (max_bytes == 0U) {
      const auto res = on_read(ctx, ResourceNodeCookie{req.node_cookie},
                               ResourceSessionId{req.session_id}, req.offset_bytes, {});
      if (!res.has_value()) {
        return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                      res.error());
      }
      hit_eof = res.value().end_of_file;
      latest_signals = res.value().asserted_signals;
    } else {
      while (total_transferred < max_bytes) {
        const std::size_t remaining = max_bytes - total_transferred;
        const std::size_t slice_len = (remaining < kChunkBytes) ? remaining : kChunkBytes;
        const auto cur_off = foundation::checked_add(
            req.offset_bytes, static_cast<std::uint64_t>(total_transferred));
        if (!cur_off.has_value()) {
          return send_wire_status_reply(
              std::move(req_event.reply_token), req_event.header, wire_hdr,
              foundation::Status{foundation::StatusCode::OutOfRange});
        }
        const auto res = on_read(ctx, ResourceNodeCookie{req.node_cookie},
                                 ResourceSessionId{req.session_id}, cur_off.value(),
                                 std::span<std::uint8_t>{chunk.data(), slice_len});
        if (!res.has_value()) {
          if (total_transferred > 0U) {
            break;
          }
          return send_wire_status_reply(std::move(req_event.reply_token), req_event.header,
                                        wire_hdr, res.error());
        }
        latest_signals = res.value().asserted_signals;
        hit_eof = res.value().end_of_file;
        const std::size_t produced =
            (res.value().bytes_transferred <= slice_len) ? res.value().bytes_transferred : slice_len;
        if (produced > 0U) {
          const auto wr = server_endpoint_.write_reply_chunk(
              req_event.reply_token,
              sizeof(detail::resmgr_wire::WireReadReply) + total_transferred,
              std::span<const std::uint8_t>{chunk.data(), produced});
          if (!wr.has_value()) {
            return send_wire_status_reply(std::move(req_event.reply_token), req_event.header,
                                          wire_hdr, wr.error());
          }
          total_transferred += produced;
        }
        if (produced < slice_len || hit_eof) {
          break;
        }
      }
    }

    detail::resmgr_wire::WireReadReply rep{};
    populate_reply_header(rep.header, sizeof(rep), wire_hdr, foundation::Status::ok(),
                          latest_signals);
    rep.bytes_transferred = static_cast<std::uint32_t>(total_transferred);
    rep.end_of_file = hit_eof ? 1U : 0U;
    return send_wire_reply(std::move(req_event.reply_token), req_event.header, rep);
  }

  [[nodiscard]] foundation::Status dispatch_write(
      const ResourceCallContext& ctx, ipc::IncomingRpcRequest&& req_event,
      const detail::resmgr_wire::WireRequestHeader& wire_hdr,
      std::span<const std::uint8_t> wire_bytes) noexcept {
    detail::resmgr_wire::WireWriteRequest req{};
    if (!decode_fixed_request(wire_bytes, req)) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const std::size_t companion_avail =
        (req_event.total_request_bytes > sizeof(detail::resmgr_wire::WireWriteRequest))
            ? (static_cast<std::size_t>(req_event.total_request_bytes) -
               sizeof(detail::resmgr_wire::WireWriteRequest))
            : 0U;
    const std::size_t target_bytes =
        (req.payload_bytes <= companion_avail) ? static_cast<std::size_t>(req.payload_bytes)
                                               : companion_avail;

    static constexpr std::size_t kChunkBytes = 512U;
    std::array<std::uint8_t, kChunkBytes> chunk{};
    std::size_t total_written = 0U;
    std::uint64_t updated_size = 0ULL;
    system::SignalMask latest_signals{system::WaitSignal::Readable | system::WaitSignal::Writable};

    if (target_bytes == 0U) {
      const auto res = on_write(ctx, ResourceNodeCookie{req.node_cookie},
                                ResourceSessionId{req.session_id}, req.offset_bytes, {});
      if (!res.has_value()) {
        return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                      res.error());
      }
      updated_size = res.value().updated_file_size_bytes;
      latest_signals = res.value().asserted_signals;
    } else {
      while (total_written < target_bytes) {
        const std::size_t remaining = target_bytes - total_written;
        const std::size_t slice_len = (remaining < kChunkBytes) ? remaining : kChunkBytes;
        const auto rd = server_endpoint_.read_request_chunk(
            req_event.reply_token,
            sizeof(detail::resmgr_wire::WireWriteRequest) + total_written,
            std::span<std::uint8_t>{chunk.data(), slice_len});
        if (!rd.has_value()) {
          return send_wire_status_reply(std::move(req_event.reply_token), req_event.header,
                                        wire_hdr, rd.error());
        }
        if (rd.value() == 0U) {
          break;
        }
        const auto cur_off = foundation::checked_add(
            req.offset_bytes, static_cast<std::uint64_t>(total_written));
        if (!cur_off.has_value()) {
          return send_wire_status_reply(
              std::move(req_event.reply_token), req_event.header, wire_hdr,
              foundation::Status{foundation::StatusCode::OutOfRange});
        }
        const auto res = on_write(
            ctx, ResourceNodeCookie{req.node_cookie}, ResourceSessionId{req.session_id},
            cur_off.value(), std::span<const std::uint8_t>{chunk.data(), rd.value()});
        if (!res.has_value()) {
          if (total_written > 0U) {
            break;
          }
          return send_wire_status_reply(std::move(req_event.reply_token), req_event.header,
                                        wire_hdr, res.error());
        }
        latest_signals = res.value().asserted_signals;
        updated_size = res.value().updated_file_size_bytes;
        const std::size_t consumed =
            (res.value().bytes_written <= rd.value()) ? res.value().bytes_written : rd.value();
        total_written += consumed;
        if (consumed < rd.value()) {
          break;
        }
      }
    }

    detail::resmgr_wire::WireWriteReply rep{};
    populate_reply_header(rep.header, sizeof(rep), wire_hdr, foundation::Status::ok(),
                          latest_signals);
    rep.bytes_written = static_cast<std::uint32_t>(total_written);
    rep.new_file_size_bytes = updated_size;
    return send_wire_reply(std::move(req_event.reply_token), req_event.header, rep);
  }

  [[nodiscard]] foundation::Status dispatch_seek(
      const ResourceCallContext& ctx, ipc::IncomingRpcRequest&& req_event,
      const detail::resmgr_wire::WireRequestHeader& wire_hdr,
      std::span<const std::uint8_t> wire_bytes) noexcept {
    detail::resmgr_wire::WireSeekRequest req{};
    if (!decode_fixed_request(wire_bytes, req) ||
        req.origin > static_cast<std::uint8_t>(SeekOrigin::NextHole)) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const auto res =
        on_seek(ctx, ResourceNodeCookie{req.node_cookie}, ResourceSessionId{req.session_id},
                req.current_offset, req.offset_delta, static_cast<SeekOrigin>(req.origin));
    if (!res.has_value()) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    res.error());
    }
    detail::resmgr_wire::WireSeekReply rep{};
    populate_reply_header(rep.header, sizeof(rep), wire_hdr, foundation::Status::ok());
    rep.resulting_offset = res.value();
    return send_wire_reply(std::move(req_event.reply_token), req_event.header, rep);
  }

  [[nodiscard]] foundation::Status dispatch_stat(
      const ResourceCallContext& ctx, ipc::IncomingRpcRequest&& req_event,
      const detail::resmgr_wire::WireRequestHeader& wire_hdr,
      std::span<const std::uint8_t> wire_bytes) noexcept {
    detail::resmgr_wire::WireStatRequest req{};
    if (!decode_fixed_request(wire_bytes, req)) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const auto res =
        on_stat(ctx, ResourceNodeCookie{req.node_cookie}, ResourceSessionId{req.session_id});
    if (!res.has_value()) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    res.error());
    }
    detail::resmgr_wire::WireStatReply rep{};
    populate_reply_header(rep.header, sizeof(rep), wire_hdr, foundation::Status::ok());
    rep.attributes = detail::resmgr_wire::to_wire_attributes(res.value());
    return send_wire_reply(std::move(req_event.reply_token), req_event.header, rep);
  }

  [[nodiscard]] foundation::Status dispatch_set_attr(
      const ResourceCallContext& ctx, ipc::IncomingRpcRequest&& req_event,
      const detail::resmgr_wire::WireRequestHeader& wire_hdr,
      std::span<const std::uint8_t> wire_bytes) noexcept {
    detail::resmgr_wire::WireSetAttrRequest req{};
    if (!decode_fixed_request(wire_bytes, req)) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const AttributeUpdateRequest changes =
        detail::resmgr_wire::from_wire_set_attributes(req.changes);
    const auto res = on_set_attributes(ctx, ResourceNodeCookie{req.node_cookie},
                                       ResourceSessionId{req.session_id}, changes);
    if (!res.has_value()) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    res.error());
    }
    detail::resmgr_wire::WireSetAttrReply rep{};
    populate_reply_header(rep.header, sizeof(rep), wire_hdr, foundation::Status::ok());
    rep.updated_attributes = detail::resmgr_wire::to_wire_attributes(res.value());
    return send_wire_reply(std::move(req_event.reply_token), req_event.header, rep);
  }

  [[nodiscard]] foundation::Status dispatch_read_dir(
      const ResourceCallContext& ctx, ipc::IncomingRpcRequest&& req_event,
      const detail::resmgr_wire::WireRequestHeader& wire_hdr,
      std::span<const std::uint8_t> wire_bytes) noexcept {
    detail::resmgr_wire::WireReadDirRequest req{};
    if (!decode_fixed_request(wire_bytes, req)) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const std::size_t reply_entry_cap =
        (req_event.max_reply_bytes > sizeof(detail::resmgr_wire::WireReadDirReply))
            ? ((static_cast<std::size_t>(req_event.max_reply_bytes) -
                sizeof(detail::resmgr_wire::WireReadDirReply)) /
               sizeof(detail::resmgr_wire::WireDirectoryEntry))
            : 0U;
    const std::size_t max_entries =
        (req.max_entries <= reply_entry_cap) ? static_cast<std::size_t>(req.max_entries)
                                             : reply_entry_cap;

    static constexpr std::size_t kBatchEntries = 8U;
    std::array<DirectoryEntry, kBatchEntries> batch{};
    std::size_t total_entries = 0U;
    std::uint64_t next_cookie = req.resume_cookie;
    bool reached_end = true;

    while (total_entries < max_entries) {
      const std::size_t remaining = max_entries - total_entries;
      const std::size_t batch_cap = (remaining < kBatchEntries) ? remaining : kBatchEntries;
      const auto res =
          on_read_dir(ctx, ResourceNodeCookie{req.dir_node_cookie},
                      ResourceSessionId{req.session_id}, next_cookie,
                      std::span<DirectoryEntry>{batch.data(), batch_cap});
      if (!res.has_value()) {
        if (total_entries > 0U) {
          break;
        }
        return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                      res.error());
      }
      const std::size_t produced =
          (res.value().entry_count <= batch_cap) ? res.value().entry_count : batch_cap;
      next_cookie = res.value().next_resume_cookie;
      reached_end = res.value().reached_end;
      for (std::size_t idx = 0U; idx < produced; ++idx) {
        const detail::resmgr_wire::WireDirectoryEntry wire_entry =
            detail::resmgr_wire::to_wire_directory_entry(batch[idx]);
        const std::size_t dst_off =
            sizeof(detail::resmgr_wire::WireReadDirReply) +
            ((total_entries + idx) * sizeof(detail::resmgr_wire::WireDirectoryEntry));
        const auto wr = server_endpoint_.write_reply_chunk(
            req_event.reply_token, dst_off,
            std::span<const std::uint8_t>{reinterpret_cast<const std::uint8_t*>(&wire_entry),
                                          sizeof(wire_entry)});
        if (!wr.has_value()) {
          return send_wire_status_reply(std::move(req_event.reply_token), req_event.header,
                                        wire_hdr, wr.error());
        }
      }
      total_entries += produced;
      if (produced < batch_cap || reached_end) {
        break;
      }
    }

    detail::resmgr_wire::WireReadDirReply rep{};
    populate_reply_header(rep.header, sizeof(rep), wire_hdr, foundation::Status::ok());
    rep.next_resume_cookie = next_cookie;
    rep.entry_count = static_cast<std::uint32_t>(total_entries);
    rep.reached_end = reached_end ? 1U : 0U;
    return send_wire_reply(std::move(req_event.reply_token), req_event.header, rep);
  }

  [[nodiscard]] foundation::Status dispatch_mkdir(
      const ResourceCallContext& ctx, ipc::IncomingRpcRequest&& req_event,
      const detail::resmgr_wire::WireRequestHeader& wire_hdr,
      std::span<const std::uint8_t> wire_bytes) noexcept {
    detail::resmgr_wire::WireMkdirRequest req{};
    if (!decode_fixed_request(wire_bytes, req)) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const std::string_view name_sv = detail::resmgr_wire::bounded_wire_string(
        req.name, req.name_length, detail::resmgr_wire::kWireMaxNameBytes);
    if (name_sv.empty() || name_sv == "." || name_sv == ".." ||
        name_sv.find('/') != std::string_view::npos) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const auto res = on_mkdir(ctx, ResourceNodeCookie{req.parent_dir_cookie}, name_sv,
                              PermissionMask{PermissionMask::Base{req.permissions}});
    if (!res.has_value()) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    res.error());
    }
    detail::resmgr_wire::WireMkdirReply rep{};
    populate_reply_header(rep.header, sizeof(rep), wire_hdr, foundation::Status::ok(),
                          res.value().asserted_signals);
    rep.dir_node_cookie = res.value().directory_cookie.raw();
    FileAttributes dir_attrs = res.value().attributes;
    dir_attrs.kind = NodeKind::Directory;
    rep.attributes = detail::resmgr_wire::to_wire_attributes(dir_attrs);
    return send_wire_reply(std::move(req_event.reply_token), req_event.header, rep);
  }

  [[nodiscard]] foundation::Status dispatch_unlink(
      const ResourceCallContext& ctx, ipc::IncomingRpcRequest&& req_event,
      const detail::resmgr_wire::WireRequestHeader& wire_hdr,
      std::span<const std::uint8_t> wire_bytes) noexcept {
    detail::resmgr_wire::WireUnlinkRequest req{};
    if (!decode_fixed_request(wire_bytes, req)) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const std::string_view name_sv = detail::resmgr_wire::bounded_wire_string(
        req.name, req.name_length, detail::resmgr_wire::kWireMaxNameBytes);
    if (name_sv.empty() || name_sv == "." || name_sv == ".." ||
        name_sv.find('/') != std::string_view::npos) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const bool remove_directory =
        ((wire_hdr.flags & detail::resmgr_wire::kWireFlagRemoveDirectory) != 0U);
    const foundation::Status st =
        on_unlink(ctx, ResourceNodeCookie{req.parent_dir_cookie}, name_sv, remove_directory);
    return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr, st);
  }

  [[nodiscard]] foundation::Status dispatch_rename(
      const ResourceCallContext& ctx, ipc::IncomingRpcRequest&& req_event,
      const detail::resmgr_wire::WireRequestHeader& wire_hdr,
      std::span<const std::uint8_t> wire_bytes) noexcept {
    detail::resmgr_wire::WireRenameRequest req{};
    if (!decode_fixed_request(wire_bytes, req)) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const std::string_view old_sv = detail::resmgr_wire::bounded_wire_string(
        req.old_name, req.old_name_length, detail::resmgr_wire::kWireMaxNameBytes);
    const std::string_view new_sv = detail::resmgr_wire::bounded_wire_string(
        req.new_name, req.new_name_length, detail::resmgr_wire::kWireMaxNameBytes);
    if (old_sv.empty() || new_sv.empty() || old_sv == "." || old_sv == ".." || new_sv == "." ||
        new_sv == ".." || old_sv.find('/') != std::string_view::npos ||
        new_sv.find('/') != std::string_view::npos) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const foundation::Status st =
        on_rename(ctx, ResourceNodeCookie{req.old_parent_cookie}, old_sv,
                  ResourceNodeCookie{req.new_parent_cookie}, new_sv, req.flags);
    return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr, st);
  }

  [[nodiscard]] foundation::Status dispatch_ioctl(
      const ResourceCallContext& ctx, ipc::IncomingRpcRequest&& req_event,
      const detail::resmgr_wire::WireRequestHeader& wire_hdr,
      std::span<const std::uint8_t> wire_bytes) noexcept {
    static constexpr std::size_t kMaxInlineIoctlBytes = 512U;
    detail::resmgr_wire::WireIoctlRequest req{};
    if (!decode_fixed_request(wire_bytes, req)) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    if (req.input_bytes > kMaxInlineIoctlBytes) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    std::array<std::uint8_t, kMaxInlineIoctlBytes> in_buf{};
    if (req.input_bytes > 0U) {
      const auto rd = server_endpoint_.read_request_chunk(
          req_event.reply_token, sizeof(detail::resmgr_wire::WireIoctlRequest),
          std::span<std::uint8_t>{in_buf.data(), req.input_bytes});
      if (!rd.has_value() || rd.value() < req.input_bytes) {
        return send_wire_status_reply(
            std::move(req_event.reply_token), req_event.header, wire_hdr,
            rd.has_value() ? foundation::Status{foundation::StatusCode::InvalidArgument}
                           : rd.error());
      }
    }
    const std::size_t reply_out_cap =
        (req_event.max_reply_bytes > sizeof(detail::resmgr_wire::WireIoctlReply))
            ? (static_cast<std::size_t>(req_event.max_reply_bytes) -
               sizeof(detail::resmgr_wire::WireIoctlReply))
            : 0U;
    std::size_t max_out =
        (req.max_output_bytes <= reply_out_cap) ? static_cast<std::size_t>(req.max_output_bytes)
                                                : reply_out_cap;
    if (max_out > kMaxInlineIoctlBytes) {
      max_out = kMaxInlineIoctlBytes;
    }
    std::array<std::uint8_t, kMaxInlineIoctlBytes> out_buf{};
    const auto res = on_device_control(
        ctx, ResourceNodeCookie{req.node_cookie}, ResourceSessionId{req.session_id},
        DeviceControlCommand{req.command},
        std::span<const std::uint8_t>{in_buf.data(), req.input_bytes},
        std::span<std::uint8_t>{out_buf.data(), max_out});
    if (!res.has_value()) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    res.error());
    }
    const std::size_t produced =
        (res.value().output_bytes <= max_out) ? res.value().output_bytes : max_out;
    if (produced > 0U) {
      const auto wr = server_endpoint_.write_reply_chunk(
          req_event.reply_token, sizeof(detail::resmgr_wire::WireIoctlReply),
          std::span<const std::uint8_t>{out_buf.data(), produced});
      if (!wr.has_value()) {
        return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                      wr.error());
      }
    }
    detail::resmgr_wire::WireIoctlReply rep{};
    populate_reply_header(rep.header, sizeof(rep), wire_hdr, foundation::Status::ok(),
                          res.value().asserted_signals);
    rep.output_bytes = static_cast<std::uint32_t>(produced);
    rep.device_return_value = res.value().device_return_value;
    return send_wire_reply(std::move(req_event.reply_token), req_event.header, rep);
  }

  [[nodiscard]] foundation::Status dispatch_fsync(
      const ResourceCallContext& ctx, ipc::IncomingRpcRequest&& req_event,
      const detail::resmgr_wire::WireRequestHeader& wire_hdr,
      std::span<const std::uint8_t> wire_bytes) noexcept {
    detail::resmgr_wire::WireFsyncRequest req{};
    if (!decode_fixed_request(wire_bytes, req)) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const bool metadata_only =
        ((wire_hdr.flags & detail::resmgr_wire::kWireFlagMetadataOnlySync) != 0U);
    const foundation::Status st = on_sync(
        ctx, ResourceNodeCookie{req.node_cookie}, ResourceSessionId{req.session_id}, metadata_only);
    return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr, st);
  }

  [[nodiscard]] foundation::Status dispatch_map_vmo(
      const ResourceCallContext& ctx, ipc::IncomingRpcRequest&& req_event,
      const detail::resmgr_wire::WireRequestHeader& wire_hdr,
      std::span<const std::uint8_t> wire_bytes) noexcept {
    detail::resmgr_wire::WireMapVmoRequest req{};
    if (!decode_fixed_request(wire_bytes, req)) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    auto res = on_map_shared_memory(
        ctx, ResourceNodeCookie{req.node_cookie}, ResourceSessionId{req.session_id},
        req.file_offset_bytes, static_cast<std::size_t>(req.length_bytes),
        system::MapProtection{system::MapProtection::Base{req.requested_protection}});
    if (!res.has_value()) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    res.error());
    }
    if (!res.value().vmo_handle.is_valid()) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::InvalidHandle});
    }

    ipc::OutboundHandleBatch handle_batch{};
    const auto added_slot = handle_batch.add_move(std::move(res.value().vmo_handle),
                                                  res.value().granted_rights,
                                                  system::ObjectKind::SharedMemory);
    if (!added_slot.has_value()) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    added_slot.error());
    }

    detail::resmgr_wire::WireMapVmoReply rep{};
    populate_reply_header(rep.header, sizeof(rep), wire_hdr, foundation::Status::ok(), {},
                          detail::resmgr_wire::kWireFlagHasTransferHandle);
    rep.transferred_vmo_handle = handle_batch.descriptors().front().handle.raw_value();
    rep.granted_rights = res.value().granted_rights.bits();
    rep.vmo_base_offset_bytes = res.value().vmo_base_offset_bytes;

    const ipc::MessageHeader ipc_rep_hdr = ipc::MessageHeader::make_reply(
        req_event.header, static_cast<std::uint32_t>(sizeof(rep)), foundation::Status::ok());
    return server_endpoint_.reply(
        std::move(req_event.reply_token), ipc_rep_hdr,
        std::span<const std::uint8_t>{reinterpret_cast<const std::uint8_t*>(&rep), sizeof(rep)},
        handle_batch);
  }

  [[nodiscard]] foundation::Status dispatch_close(
      const ResourceCallContext& ctx, ipc::IncomingRpcRequest&& req_event,
      const detail::resmgr_wire::WireRequestHeader& wire_hdr,
      std::span<const std::uint8_t> wire_bytes) noexcept {
    detail::resmgr_wire::WireCloseRequest req{};
    if (!decode_fixed_request(wire_bytes, req)) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    on_close(ctx, ResourceNodeCookie{req.node_cookie}, ResourceSessionId{req.session_id},
             req.release_node_cookie != 0U);
    return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                  foundation::Status::ok());
  }

  [[nodiscard]] foundation::Status dispatch_cancel(
      ipc::IncomingRpcRequest&& req_event,
      const detail::resmgr_wire::WireRequestHeader& wire_hdr,
      std::span<const std::uint8_t> wire_bytes) noexcept {
    detail::resmgr_wire::WireCancelRequest req{};
    if (!decode_fixed_request(wire_bytes, req)) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    on_cancel(ResourceTransactionId{req.target_transaction_id}, ResourceSessionId{req.session_id});
    return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                  foundation::Status::ok());
  }

  [[nodiscard]] foundation::Status dispatch_stat_fs(
      const ResourceCallContext& ctx, ipc::IncomingRpcRequest&& req_event,
      const detail::resmgr_wire::WireRequestHeader& wire_hdr) noexcept {
    const auto res = on_stat_fs(ctx);
    if (!res.has_value()) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    res.error());
    }
    detail::resmgr_wire::WireStatFsReply rep{};
    populate_reply_header(rep.header, sizeof(rep), wire_hdr, foundation::Status::ok());
    rep.stats = detail::resmgr_wire::to_wire_fs_stats(res.value());
    return send_wire_reply(std::move(req_event.reply_token), req_event.header, rep);
  }

  [[nodiscard]] foundation::Status dispatch_readlink(
      const ResourceCallContext& ctx, ipc::IncomingRpcRequest&& req_event,
      const detail::resmgr_wire::WireRequestHeader& wire_hdr,
      std::span<const std::uint8_t> wire_bytes) noexcept {
    detail::resmgr_wire::WireReadRequest req{};
    if (!decode_fixed_request(wire_bytes, req)) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const std::size_t reply_cap =
        (req_event.max_reply_bytes > sizeof(detail::resmgr_wire::WireReadReply))
            ? (static_cast<std::size_t>(req_event.max_reply_bytes) -
               sizeof(detail::resmgr_wire::WireReadReply))
            : 0U;
    std::size_t max_chars =
        (req.requested_bytes <= reply_cap) ? static_cast<std::size_t>(req.requested_bytes)
                                           : reply_cap;
    if (max_chars > detail::resmgr_wire::kWireMaxPathBytes) {
      max_chars = detail::resmgr_wire::kWireMaxPathBytes;
    }
    if (max_chars == 0U) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::BufferTooSmall});
    }

    std::array<char, detail::resmgr_wire::kWireMaxPathBytes> target_buf{};
    const auto res = on_readlink(ctx, ResourceNodeCookie{req.node_cookie},
                                 std::span<char>{target_buf.data(), max_chars});
    if (!res.has_value()) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    res.error());
    }
    const std::size_t link_len = (res.value() <= max_chars) ? res.value() : max_chars;
    if (link_len > 0U) {
      const auto wr = server_endpoint_.write_reply_chunk(
          req_event.reply_token, sizeof(detail::resmgr_wire::WireReadReply),
          std::span<const std::uint8_t>{reinterpret_cast<const std::uint8_t*>(target_buf.data()),
                                        link_len});
      if (!wr.has_value()) {
        return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                      wr.error());
      }
    }

    detail::resmgr_wire::WireReadReply rep{};
    populate_reply_header(rep.header, sizeof(rep), wire_hdr, foundation::Status::ok());
    rep.bytes_transferred = static_cast<std::uint32_t>(link_len);
    rep.end_of_file = 1U;
    return send_wire_reply(std::move(req_event.reply_token), req_event.header, rep);
  }

  [[nodiscard]] foundation::Status dispatch_symlink(
      const ResourceCallContext& ctx, ipc::IncomingRpcRequest&& req_event,
      const detail::resmgr_wire::WireRequestHeader& wire_hdr,
      std::span<const std::uint8_t> wire_bytes) noexcept {
    detail::resmgr_wire::WireSymlinkRequest req{};
    if (!decode_fixed_request(wire_bytes, req)) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const std::string_view link_sv = detail::resmgr_wire::bounded_wire_string(
        req.link_name, req.link_name_length, detail::resmgr_wire::kWireMaxNameBytes);
    const std::string_view target_sv = detail::resmgr_wire::bounded_wire_string(
        req.target_path, req.target_path_length, detail::resmgr_wire::kWireMaxPathBytes);
    if (link_sv.empty() || target_sv.empty() || link_sv == "." || link_sv == ".." ||
        link_sv.find('/') != std::string_view::npos) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const auto res =
        on_symlink(ctx, ResourceNodeCookie{req.parent_dir_cookie}, link_sv, target_sv);
    if (!res.has_value()) {
      return send_wire_status_reply(std::move(req_event.reply_token), req_event.header, wire_hdr,
                                    res.error());
    }
    detail::resmgr_wire::WireSymlinkReply rep{};
    populate_reply_header(rep.header, sizeof(rep), wire_hdr, foundation::Status::ok(),
                          res.value().asserted_signals);
    rep.link_node_cookie = res.value().link_node_cookie.raw();
    FileAttributes link_attrs = res.value().attributes;
    link_attrs.kind = NodeKind::SymbolicLink;
    rep.attributes = detail::resmgr_wire::to_wire_attributes(link_attrs);
    return send_wire_reply(std::move(req_event.reply_token), req_event.header, rep);
  }

  ipc::RpcEndpoint server_endpoint_{};
  Path mounted_path_{};
  foundation::StaticString<ResourceMountConfig::kMaxServiceLabelBytes> service_label_{};
  std::atomic<bool> stop_requested_{false};
};

static_assert(static_cast<std::uint16_t>(ResourceOpcode::WalkLookup) == 1U);
static_assert(static_cast<std::uint16_t>(ResourceOpcode::Seek) == 6U);
static_assert(static_cast<std::uint16_t>(ResourceOpcode::SetAttr) == 8U);
static_assert(static_cast<std::uint16_t>(ResourceOpcode::Mkdir) == 10U);
static_assert(static_cast<std::uint16_t>(ResourceOpcode::Unlink) == 11U);
static_assert(static_cast<std::uint16_t>(ResourceOpcode::Rename) == 12U);
static_assert(static_cast<std::uint16_t>(ResourceOpcode::Fsync) == 14U);
static_assert(static_cast<std::uint16_t>(ResourceOpcode::StatFs) == 18U);
static_assert(static_cast<std::uint16_t>(ResourceOpcode::Readlink) == 19U);
static_assert(static_cast<std::uint16_t>(ResourceOpcode::Symlink) == 20U);

}  // namespace gbx::api::storage
