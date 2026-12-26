/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   FileSystemWatch.h
 *
 * Filesystem change and media-lifecycle watch event kinds, bitmasks, and
 * fixed 168-byte event record multiplexed via WaitSet.
 */

#pragma once

#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Status.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/VfsTypes.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum GbxFileSystemWatchEventKind : uint16_t {
  GBX_FS_WATCH_EVENT_NONE = 0,
  GBX_FS_WATCH_EVENT_CREATED = 1,
  GBX_FS_WATCH_EVENT_MODIFIED = 2,
  GBX_FS_WATCH_EVENT_DELETED = 3,
  GBX_FS_WATCH_EVENT_RENAMED = 4,
  GBX_FS_WATCH_EVENT_MOUNTED = 5,
  GBX_FS_WATCH_EVENT_UNMOUNTED = 6,
  GBX_FS_WATCH_EVENT_MEDIA_SURPRISE_REMOVED = 7,
} GbxFileSystemWatchEventKind;

typedef uint32_t GbxFileSystemWatchMask;
#define GBX_FS_WATCH_MASK_NONE ((GbxFileSystemWatchMask)0U)
#define GBX_FS_WATCH_MASK_CREATED ((GbxFileSystemWatchMask)(1U << 1))
#define GBX_FS_WATCH_MASK_MODIFIED ((GbxFileSystemWatchMask)(1U << 2))
#define GBX_FS_WATCH_MASK_DELETED ((GbxFileSystemWatchMask)(1U << 3))
#define GBX_FS_WATCH_MASK_RENAMED ((GbxFileSystemWatchMask)(1U << 4))
#define GBX_FS_WATCH_MASK_MOUNTED ((GbxFileSystemWatchMask)(1U << 5))
#define GBX_FS_WATCH_MASK_UNMOUNTED ((GbxFileSystemWatchMask)(1U << 6))
#define GBX_FS_WATCH_MASK_MEDIA_SURPRISE_REMOVED ((GbxFileSystemWatchMask)(1U << 7))
#define GBX_FS_WATCH_MASK_ALL ((GbxFileSystemWatchMask)0x000000FEU)

// Fixed-size filesystem change & media-lifecycle notification readable from a watch handle
// multiplexed via WaitSet (GBX_SIGNAL_READABLE).
typedef struct GbxFileSystemWatchEvent {
  uint32_t struct_size;
  uint32_t watch_id;
  GbxFileSystemWatchEventKind event_kind;
  GbxNodeType node_type;
  uint8_t reserved;
  GbxFileSystemDeviceId device_id;
  GbxMediaGeneration media_generation;
  uint32_t rename_cookie;
  GbxVirtualNodeId node_id;
  GbxMonotonicNanoseconds timestamp_ns;
  char relative_path[128];  // Null-terminated UTF-8 path relative to watched directory
} GbxFileSystemWatchEvent;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>

static_assert(sizeof(GbxFileSystemWatchEvent) == 168);
static_assert(std::is_trivially_copyable_v<GbxFileSystemWatchEvent>);

namespace gbx::kernel::abi::virtual_file_system {

enum class FileSystemWatchEventKind : uint16_t {
  None = GBX_FS_WATCH_EVENT_NONE,
  Created = GBX_FS_WATCH_EVENT_CREATED,
  Modified = GBX_FS_WATCH_EVENT_MODIFIED,
  Deleted = GBX_FS_WATCH_EVENT_DELETED,
  Renamed = GBX_FS_WATCH_EVENT_RENAMED,
  Mounted = GBX_FS_WATCH_EVENT_MOUNTED,
  Unmounted = GBX_FS_WATCH_EVENT_UNMOUNTED,
  MediaSurpriseRemoved = GBX_FS_WATCH_EVENT_MEDIA_SURPRISE_REMOVED,
};

}  // namespace gbx::kernel::abi::virtual_file_system
#endif
