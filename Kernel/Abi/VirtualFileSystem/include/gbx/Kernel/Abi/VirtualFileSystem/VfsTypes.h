/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   VfsTypes.h
 *
 * Portable VFS limits, media-generation fencing, node types, open flags,
 * permissions, seek origins, 88-byte node attributes, directory entries,
 * filesystem stats, and advisory range locks.
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/Status.h"

#ifdef __cplusplus
extern "C" {
#endif

// Canonical limits for UTF-8 paths and names (full Latin + Cyrillic support on 512 KB SRAM).
#define GBX_VFS_MAX_PATH_BYTES 256U
#define GBX_VFS_MAX_NAME_BYTES 64U
#define GBX_VFS_MAX_FS_TYPE_NAME_BYTES 24U
#define GBX_VFS_MAX_XATTR_NAME_BYTES 48U
#define GBX_VFS_MAX_XATTR_VALUE_BYTES 256U
#define GBX_VFS_MAX_SYMLINK_HOPS 8U

// Canonical built-in kernel filesystem driver family names.
#define GBX_FS_TYPE_FAT_EXFAT "FatExfat"
#define GBX_FS_TYPE_LITTLE_FS "LittleFs"
#define GBX_FS_TYPE_DEVICE_FS "DeviceFs"
#define GBX_FS_TYPE_SYSTEM_FS "SystemFs"
#define GBX_FS_TYPE_SERVICE_FS "ServiceFs"
#define GBX_FS_TYPE_PROCESS_FS "ProcessFs"
#define GBX_FS_TYPE_USER_RESOURCE_MANAGER "UserResourceManager"

typedef uint32_t GbxFileSystemDeviceId;
typedef uint64_t GbxVirtualNodeId;

// Monotonic media epoch incremented whenever removable storage (microSD) is inserted or ejected.
// Used to fence DirectoryEntryCache, OpenFileDescription, and BlockBufferCache against card-swap
// data corruption.
typedef uint32_t GbxMediaGeneration;
#define GBX_MEDIA_GENERATION_NONE ((GbxMediaGeneration)0U)

typedef int32_t GbxFileDescriptor;
#define GBX_FILE_DESCRIPTOR_INVALID ((GbxFileDescriptor)(-1))
#define GBX_FILE_DESCRIPTOR_WORKING_DIRECTORY ((GbxFileDescriptor)(-100))

typedef enum GbxNodeType : uint8_t {
  GBX_NODE_UNKNOWN = 0,
  GBX_NODE_REGULAR_FILE = 1,
  GBX_NODE_DIRECTORY = 2,
  GBX_NODE_SYMBOLIC_LINK = 3,
  GBX_NODE_CHARACTER_DEVICE = 4,
  GBX_NODE_BLOCK_DEVICE = 5,
  GBX_NODE_PIPE_FIFO = 6,
  GBX_NODE_SOCKET_NODE = 7,
  GBX_NODE_SYNTHETIC_SYS_NODE = 8,
  GBX_NODE_SERVICE_ENDPOINT = 9,
} GbxNodeType;

// Bitmask controlling file open behavior, descriptor inheritance, and caching semantics.
typedef uint32_t GbxOpenFlags;
#define GBX_OPEN_NONE ((GbxOpenFlags)0U)
#define GBX_OPEN_READ ((GbxOpenFlags)(1U << 0))
#define GBX_OPEN_WRITE ((GbxOpenFlags)(1U << 1))
#define GBX_OPEN_READ_WRITE ((GbxOpenFlags)(GBX_OPEN_READ | GBX_OPEN_WRITE))
#define GBX_OPEN_EXECUTE ((GbxOpenFlags)(1U << 2))
#define GBX_OPEN_CREATE ((GbxOpenFlags)(1U << 3))
#define GBX_OPEN_EXCLUSIVE ((GbxOpenFlags)(1U << 4))
#define GBX_OPEN_TRUNCATE ((GbxOpenFlags)(1U << 5))
#define GBX_OPEN_APPEND ((GbxOpenFlags)(1U << 6))
#define GBX_OPEN_DIRECTORY_ONLY ((GbxOpenFlags)(1U << 7))
#define GBX_OPEN_NO_FOLLOW_SYMLINKS ((GbxOpenFlags)(1U << 8))
#define GBX_OPEN_NON_BLOCKING ((GbxOpenFlags)(1U << 9))
#define GBX_OPEN_SYNC_DATA ((GbxOpenFlags)(1U << 10))
#define GBX_OPEN_CLOSE_ON_SPAWN ((GbxOpenFlags)(1U << 11))
#define GBX_OPEN_DIRECT_IO ((GbxOpenFlags)(1U << 12))

typedef uint16_t GbxNodePermissions;
#define GBX_PERM_NONE ((GbxNodePermissions)0U)
#define GBX_PERM_WORLD_EXECUTE ((GbxNodePermissions)(1U << 0))
#define GBX_PERM_WORLD_WRITE ((GbxNodePermissions)(1U << 1))
#define GBX_PERM_WORLD_READ ((GbxNodePermissions)(1U << 2))
#define GBX_PERM_SERVICE_EXECUTE ((GbxNodePermissions)(1U << 3))
#define GBX_PERM_SERVICE_WRITE ((GbxNodePermissions)(1U << 4))
#define GBX_PERM_SERVICE_READ ((GbxNodePermissions)(1U << 5))
#define GBX_PERM_OWNER_EXECUTE ((GbxNodePermissions)(1U << 6))
#define GBX_PERM_OWNER_WRITE ((GbxNodePermissions)(1U << 7))
#define GBX_PERM_OWNER_READ ((GbxNodePermissions)(1U << 8))
#define GBX_PERM_IMMUTABLE ((GbxNodePermissions)(1U << 12))
#define GBX_PERM_SYSTEM_HIDDEN ((GbxNodePermissions)(1U << 13))

#define GBX_PERM_DEFAULT_FILE \
  ((GbxNodePermissions)(GBX_PERM_OWNER_READ | GBX_PERM_OWNER_WRITE | GBX_PERM_SERVICE_READ | \
                        GBX_PERM_WORLD_READ))
#define GBX_PERM_DEFAULT_DIRECTORY \
  ((GbxNodePermissions)(GBX_PERM_OWNER_READ | GBX_PERM_OWNER_WRITE | GBX_PERM_OWNER_EXECUTE | \
                        GBX_PERM_SERVICE_READ | GBX_PERM_SERVICE_EXECUTE | GBX_PERM_WORLD_READ | \
                        GBX_PERM_WORLD_EXECUTE))

typedef uint8_t GbxNodeAttributeFlags;
#define GBX_NODE_ATTR_FLAG_NONE ((GbxNodeAttributeFlags)0U)
#define GBX_NODE_ATTR_FLAG_READ_ONLY ((GbxNodeAttributeFlags)(1U << 0))
#define GBX_NODE_ATTR_FLAG_ARCHIVE_DIRTY ((GbxNodeAttributeFlags)(1U << 1))
#define GBX_NODE_ATTR_FLAG_ENCRYPTED ((GbxNodeAttributeFlags)(1U << 2))
#define GBX_NODE_ATTR_FLAG_XIP_ELIGIBLE ((GbxNodeAttributeFlags)(1U << 3))
#define GBX_NODE_ATTR_FLAG_MOUNT_ROOT ((GbxNodeAttributeFlags)(1U << 4))

typedef enum GbxSeekOrigin : uint8_t {
  GBX_SEEK_FROM_START = 0,
  GBX_SEEK_FROM_CURRENT = 1,
  GBX_SEEK_FROM_END = 2,
  GBX_SEEK_NEXT_DATA = 3,
  GBX_SEEK_NEXT_HOLE = 4,
} GbxSeekOrigin;

// Portable 88-byte node metadata record (zero implicit padding across 32-bit Xtensa & 64-bit Host).
typedef struct GbxNodeAttributes {
  uint32_t struct_size;
  GbxFileSystemDeviceId device_id;
  GbxVirtualNodeId node_id;
  GbxNodeType type;
  GbxNodeAttributeFlags attribute_flags;
  GbxNodePermissions permissions;
  uint32_t link_count;
  uint32_t preferred_io_block_bytes;
  GbxMediaGeneration media_generation;
  uint64_t size_bytes;
  uint64_t allocated_bytes;
  uint64_t created_wall_ns;
  uint64_t modified_wall_ns;
  uint64_t accessed_wall_ns;
  uint64_t metadata_changed_wall_ns;
  uint64_t generation;
} GbxNodeAttributes;

typedef uint32_t GbxSetAttributesMask;
#define GBX_SET_ATTR_NONE ((GbxSetAttributesMask)0U)
#define GBX_SET_ATTR_PERMISSIONS ((GbxSetAttributesMask)(1U << 0))
#define GBX_SET_ATTR_FLAGS ((GbxSetAttributesMask)(1U << 1))
#define GBX_SET_ATTR_SIZE_BYTES ((GbxSetAttributesMask)(1U << 2))
#define GBX_SET_ATTR_CREATED_TIME ((GbxSetAttributesMask)(1U << 3))
#define GBX_SET_ATTR_MODIFIED_TIME ((GbxSetAttributesMask)(1U << 4))
#define GBX_SET_ATTR_ACCESSED_TIME ((GbxSetAttributesMask)(1U << 5))

typedef struct GbxSetAttributesRequest {
  uint32_t struct_size;
  GbxSetAttributesMask valid_mask;
  GbxNodePermissions permissions;
  GbxNodeAttributeFlags attribute_flags;
  uint8_t reserved[5];
  uint64_t size_bytes;
  uint64_t created_wall_ns;
  uint64_t modified_wall_ns;
  uint64_t accessed_wall_ns;
} GbxSetAttributesRequest;

typedef uint8_t GbxDirectoryEntryFlags;
#define GBX_DIR_ENTRY_FLAG_NONE ((GbxDirectoryEntryFlags)0U)
#define GBX_DIR_ENTRY_FLAG_MOUNT_POINT ((GbxDirectoryEntryFlags)(1U << 0))
#define GBX_DIR_ENTRY_FLAG_UNION_SHADOWED ((GbxDirectoryEntryFlags)(1U << 1))
#define GBX_DIR_ENTRY_FLAG_HIDDEN ((GbxDirectoryEntryFlags)(1U << 2))

typedef struct GbxDirectoryEntry {
  uint32_t struct_size;
  GbxFileSystemDeviceId device_id;
  GbxVirtualNodeId node_id;
  uint64_t next_cookie;
  uint64_t size_bytes;
  uint64_t modified_wall_ns;
  GbxNodeType type;
  GbxDirectoryEntryFlags entry_flags;
  uint16_t name_length;
  uint32_t reserved;
  char name[GBX_VFS_MAX_NAME_BYTES];  // UTF-8 null-terminated entry basename
} GbxDirectoryEntry;

typedef struct GbxFileSystemStats {
  uint32_t struct_size;
  GbxFileSystemDeviceId device_id;
  uint64_t total_bytes;
  uint64_t free_bytes;
  uint64_t available_bytes;
  uint64_t total_nodes;
  uint64_t free_nodes;
  uint32_t block_size_bytes;
  uint32_t cluster_size_bytes;
  uint32_t mount_flags;
  GbxMediaGeneration media_generation;
  uint32_t max_name_bytes;
  uint32_t reserved;
  char fs_type_name[GBX_VFS_MAX_FS_TYPE_NAME_BYTES];  // e.g. "FatExfat", "LittleFs", "DeviceFs"
} GbxFileSystemStats;

typedef enum GbxAdvisoryLockType : uint8_t {
  GBX_ADVISORY_LOCK_UNLOCK = 0,
  GBX_ADVISORY_LOCK_SHARED_READ = 1,
  GBX_ADVISORY_LOCK_EXCLUSIVE_WRITE = 2,
} GbxAdvisoryLockType;

typedef uint32_t GbxAdvisoryLockFlags;
#define GBX_ADVISORY_LOCK_FLAG_NONE ((GbxAdvisoryLockFlags)0U)
#define GBX_ADVISORY_LOCK_FLAG_NON_BLOCKING ((GbxAdvisoryLockFlags)(1U << 0))

typedef struct GbxAdvisoryLock {
  uint32_t struct_size;
  GbxAdvisoryLockType lock_type;
  uint8_t reserved[3];
  GbxAdvisoryLockFlags flags;
  GbxProcessId owner_process_id;
  uint64_t range_offset_bytes;
  uint64_t range_length_bytes;  // 0 = lock through end-of-file (infinity)
} GbxAdvisoryLock;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>

static_assert(sizeof(GbxNodeAttributes) == 88);
static_assert(sizeof(GbxSetAttributesRequest) == 48);
static_assert(sizeof(GbxDirectoryEntry) == 112);
static_assert(sizeof(GbxFileSystemStats) == 96);
static_assert(sizeof(GbxAdvisoryLock) == 32);

static_assert(std::is_trivially_copyable_v<GbxNodeAttributes>);
static_assert(std::is_trivially_copyable_v<GbxSetAttributesRequest>);
static_assert(std::is_trivially_copyable_v<GbxDirectoryEntry>);
static_assert(std::is_trivially_copyable_v<GbxFileSystemStats>);
static_assert(std::is_trivially_copyable_v<GbxAdvisoryLock>);

namespace gbx::kernel::abi::virtual_file_system {

enum class NodeType : uint8_t {
  Unknown = GBX_NODE_UNKNOWN,
  RegularFile = GBX_NODE_REGULAR_FILE,
  Directory = GBX_NODE_DIRECTORY,
  SymbolicLink = GBX_NODE_SYMBOLIC_LINK,
  CharacterDevice = GBX_NODE_CHARACTER_DEVICE,
  BlockDevice = GBX_NODE_BLOCK_DEVICE,
  PipeFifo = GBX_NODE_PIPE_FIFO,
  SocketNode = GBX_NODE_SOCKET_NODE,
  SyntheticSysNode = GBX_NODE_SYNTHETIC_SYS_NODE,
  ServiceEndpoint = GBX_NODE_SERVICE_ENDPOINT,
};

enum class OpenFlag : uint32_t {
  Read = GBX_OPEN_READ,
  Write = GBX_OPEN_WRITE,
  Execute = GBX_OPEN_EXECUTE,
  Create = GBX_OPEN_CREATE,
  Exclusive = GBX_OPEN_EXCLUSIVE,
  Truncate = GBX_OPEN_TRUNCATE,
  Append = GBX_OPEN_APPEND,
  DirectoryOnly = GBX_OPEN_DIRECTORY_ONLY,
  NoFollowSymlinks = GBX_OPEN_NO_FOLLOW_SYMLINKS,
  NonBlocking = GBX_OPEN_NON_BLOCKING,
  SyncData = GBX_OPEN_SYNC_DATA,
  CloseOnSpawn = GBX_OPEN_CLOSE_ON_SPAWN,
  DirectIo = GBX_OPEN_DIRECT_IO,
};

enum class SeekOrigin : uint8_t {
  FromStart = GBX_SEEK_FROM_START,
  FromCurrent = GBX_SEEK_FROM_CURRENT,
  FromEnd = GBX_SEEK_FROM_END,
  NextData = GBX_SEEK_NEXT_DATA,
  NextHole = GBX_SEEK_NEXT_HOLE,
};

enum class AdvisoryLockType : uint8_t {
  Unlock = GBX_ADVISORY_LOCK_UNLOCK,
  SharedRead = GBX_ADVISORY_LOCK_SHARED_READ,
  ExclusiveWrite = GBX_ADVISORY_LOCK_EXCLUSIVE_WRITE,
};

}  // namespace gbx::contracts::virtual_file_system
#endif
