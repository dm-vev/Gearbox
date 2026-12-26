/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   Mount.h
 *
 * Per-process private namespace and union directory bind modes, mount and
 * unmount flags, and mount table entry descriptors.
 */

#pragma once

#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/SecurityIdentity.h"
#include "gbx/Kernel/Abi/Core/Status.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/VfsTypes.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef uint32_t GbxMountId;
#define GBX_MOUNT_ID_INVALID ((GbxMountId)0U)

// Per-process private namespace & union directory binding modes:
//   - Replace:         replaces all existing bindings at the target mount path.
//   - UnionBefore:     prepends to the union directory list (searched first on lookup).
//   - UnionAfter:      appends to the union directory list (fallback layer on lookup).
//   - UnionCreateHere: prepends/attaches and designates this branch as the target for create/mkdir.
typedef enum GbxMountBindMode : uint8_t {
  GBX_MOUNT_BIND_REPLACE = 0,
  GBX_MOUNT_BIND_UNION_BEFORE = 1,
  GBX_MOUNT_BIND_UNION_AFTER = 2,
  GBX_MOUNT_BIND_UNION_CREATE_HERE = 3,
} GbxMountBindMode;

typedef uint32_t GbxMountFlags;
#define GBX_MOUNT_FLAG_NONE ((GbxMountFlags)0U)
#define GBX_MOUNT_FLAG_READ_ONLY ((GbxMountFlags)(1U << 0))
#define GBX_MOUNT_FLAG_NO_EXECUTE ((GbxMountFlags)(1U << 1))
#define GBX_MOUNT_FLAG_NO_DEVICES ((GbxMountFlags)(1U << 2))
#define GBX_MOUNT_FLAG_SYNCHRONOUS ((GbxMountFlags)(1U << 3))
#define GBX_MOUNT_FLAG_DOMAIN_ISOLATED ((GbxMountFlags)(1U << 4))
#define GBX_MOUNT_FLAG_UNION_CREATE_ELIGIBLE ((GbxMountFlags)(1U << 5))
#define GBX_MOUNT_FLAG_REMOVABLE_MEDIA ((GbxMountFlags)(1U << 6))

typedef uint32_t GbxUnmountFlags;
#define GBX_UNMOUNT_FLAG_GRACEFUL ((GbxUnmountFlags)0U)
#define GBX_UNMOUNT_FLAG_DETACH_LAZY ((GbxUnmountFlags)(1U << 0))
#define GBX_UNMOUNT_FLAG_FORCE_SURPRISE_REMOVAL ((GbxUnmountFlags)(1U << 1))

typedef struct GbxBindMountRequest {
  uint32_t struct_size;
  GbxMountBindMode bind_mode;
  uint8_t reserved[3];
  GbxMountFlags mount_flags;
  uint32_t reserved2;
  char source_path[GBX_VFS_MAX_PATH_BYTES];
  char target_path[GBX_VFS_MAX_PATH_BYTES];
} GbxBindMountRequest;

typedef struct GbxFileSystemMountRequest {
  uint32_t struct_size;
  GbxMountBindMode bind_mode;
  uint8_t reserved[3];
  GbxMountFlags mount_flags;
  GbxHandle backing_handle;  // Block device or World1 ResourceManager Channel handle
  char fs_type_name[GBX_VFS_MAX_FS_TYPE_NAME_BYTES];
  char source_path[GBX_VFS_MAX_PATH_BYTES];
  char target_path[GBX_VFS_MAX_PATH_BYTES];
} GbxFileSystemMountRequest;

typedef struct GbxMountEntryInfo {
  uint32_t struct_size;
  GbxMountId mount_id;
  GbxFileSystemDeviceId device_id;
  GbxMediaGeneration media_generation;
  GbxMountBindMode bind_mode;
  uint8_t reserved;
  uint16_t union_order_index;
  GbxSecurityDomainId security_domain_id;
  GbxMountFlags mount_flags;
  char fs_type_name[GBX_VFS_MAX_FS_TYPE_NAME_BYTES];
  char source_root_path[GBX_VFS_MAX_PATH_BYTES];
  char target_mount_path[GBX_VFS_MAX_PATH_BYTES];
} GbxMountEntryInfo;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>

static_assert(sizeof(GbxBindMountRequest) == 528);
static_assert(sizeof(GbxFileSystemMountRequest) == 552);
static_assert(sizeof(GbxMountEntryInfo) == 564);

static_assert(std::is_trivially_copyable_v<GbxBindMountRequest>);
static_assert(std::is_trivially_copyable_v<GbxFileSystemMountRequest>);
static_assert(std::is_trivially_copyable_v<GbxMountEntryInfo>);

namespace gbx::kernel::abi::virtual_file_system {

enum class MountBindMode : uint8_t {
  Replace = GBX_MOUNT_BIND_REPLACE,
  UnionBefore = GBX_MOUNT_BIND_UNION_BEFORE,
  UnionAfter = GBX_MOUNT_BIND_UNION_AFTER,
  UnionCreateHere = GBX_MOUNT_BIND_UNION_CREATE_HERE,
};

enum class MountFlag : uint32_t {
  ReadOnly = GBX_MOUNT_FLAG_READ_ONLY,
  NoExecute = GBX_MOUNT_FLAG_NO_EXECUTE,
  NoDevices = GBX_MOUNT_FLAG_NO_DEVICES,
  Synchronous = GBX_MOUNT_FLAG_SYNCHRONOUS,
  DomainIsolated = GBX_MOUNT_FLAG_DOMAIN_ISOLATED,
  UnionCreateEligible = GBX_MOUNT_FLAG_UNION_CREATE_ELIGIBLE,
  RemovableMedia = GBX_MOUNT_FLAG_REMOVABLE_MEDIA,
};

}  // namespace gbx::kernel::abi::virtual_file_system
#endif
