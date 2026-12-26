/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   ResourceManagerProtocol.h
 *
 * QNX-style Resource Manager + Plan 9 9P2000 hybrid wire protocol enabling
 * unprivileged World1 servers to attach IPC channels into a VFS mount tree
 * with kernel-stamped client identity headers.
 */

#pragma once

#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Capabilities.h"
#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/SecurityIdentity.h"
#include "gbx/Kernel/Abi/Core/Status.h"
#include "gbx/Kernel/Abi/Core/WaitSet.h"
#include "gbx/Kernel/Abi/MemoryManagement/MemoryTypes.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/DeviceControl.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/Mount.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/VfsTypes.h"

#ifdef __cplusplus
extern "C" {
#endif

// QNX Neutrino Resource Manager + Plan 9 9P2000 hybrid wire protocol.
// Allows unprivileged World1 resource servers to attach an IPC Channel directly into a VFS mount tree.
#define GBX_RESOURCE_MANAGER_MAGIC 0x524D4752U  // "RMGR"
#define GBX_RESOURCE_MANAGER_VERSION 1U
#define GBX_RESOURCE_MANAGER_MAX_WALK_STEPS 8U

typedef uint64_t GbxResourceTransactionId;
typedef uint64_t GbxResourceNodeCookie;
typedef uint64_t GbxResourceOpenSessionId;

#define GBX_RESOURCE_ROOT_NODE_COOKIE ((GbxResourceNodeCookie)1ULL)
#define GBX_RESOURCE_SESSION_NONE ((GbxResourceOpenSessionId)0ULL)

typedef enum GbxResourceManagerOpcode : uint16_t {
  GBX_RESMGR_OP_NONE = 0,
  GBX_RESMGR_OP_WALK_LOOKUP = 1,  // Plan 9 multi-step walk resolving relative path components
  GBX_RESMGR_OP_OPEN = 2,
  GBX_RESMGR_OP_CREATE = 3,
  GBX_RESMGR_OP_READ = 4,
  GBX_RESMGR_OP_WRITE = 5,
  GBX_RESMGR_OP_SEEK = 6,
  GBX_RESMGR_OP_STAT = 7,
  GBX_RESMGR_OP_SET_ATTR = 8,
  GBX_RESMGR_OP_READ_DIR = 9,
  GBX_RESMGR_OP_MKDIR = 10,
  GBX_RESMGR_OP_UNLINK = 11,
  GBX_RESMGR_OP_RENAME = 12,
  GBX_RESMGR_OP_IOCTL = 13,
  GBX_RESMGR_OP_FSYNC = 14,
  GBX_RESMGR_OP_MAP_VMO = 15,  // Returns sealed/pager VirtualMemoryObject handle for zero-copy mmap
  GBX_RESMGR_OP_CLOSE = 16,
  GBX_RESMGR_OP_CANCEL = 17,   // Plan 9 Tflush / QNX unblock cancelling in-flight transaction_id
  GBX_RESMGR_OP_STAT_FS = 18,
  GBX_RESMGR_OP_READLINK = 19,
  GBX_RESMGR_OP_SYMLINK = 20,
} GbxResourceManagerOpcode;

typedef uint16_t GbxResourceMessageFlags;
#define GBX_RESMGR_MSG_FLAG_NONE ((GbxResourceMessageFlags)0U)
#define GBX_RESMGR_MSG_FLAG_NON_BLOCKING ((GbxResourceMessageFlags)(1U << 0))
#define GBX_RESMGR_MSG_FLAG_HAS_TRANSFER_HANDLE ((GbxResourceMessageFlags)(1U << 1))
#define GBX_RESMGR_MSG_FLAG_REMOVE_DIRECTORY ((GbxResourceMessageFlags)(1U << 2))
#define GBX_RESMGR_MSG_FLAG_METADATA_ONLY_SYNC ((GbxResourceMessageFlags)(1U << 3))

// Common 56-byte authenticated request envelope stamped by World0 Kernel before IPC dispatch
// (World1 clients cannot forge client_process_id, client_security_domain_id, or client_capabilities).
typedef struct GbxResourceRequestHeader {
  uint32_t struct_size;
  uint32_t magic;
  uint16_t protocol_version;
  GbxResourceManagerOpcode opcode;
  GbxResourceMessageFlags flags;
  uint16_t reserved;
  GbxResourceTransactionId transaction_id;
  GbxProcessId client_process_id;
  GbxThreadId client_thread_id;
  GbxSecurityDomainId client_security_domain_id;
  uint32_t reserved2;
  GbxCapabilityMask client_capabilities;
  GbxDeadlineNanoseconds deadline_ns;
} GbxResourceRequestHeader;

// Common 32-byte reply envelope returned by the World1 ResourceManager server.
// `asserted_signals` updates the kernel OpenFileDescription's WaitSet readiness bits atomically.
typedef struct GbxResourceReplyHeader {
  uint32_t struct_size;
  uint32_t magic;
  GbxResourceManagerOpcode opcode;
  GbxResourceMessageFlags flags;
  GbxStatus status;
  GbxResourceTransactionId transaction_id;
  GbxSignalMask asserted_signals;
  uint32_t reserved;
} GbxResourceReplyHeader;

// --- 1. WalkLookup ---
typedef struct GbxResMgrWalkLookupRequest {
  GbxResourceRequestHeader header;
  GbxResourceNodeCookie start_dir_cookie;
  uint32_t component_count;
  uint32_t relative_path_bytes;
  // Slash-delimited normalized relative path (e.g. "channels/primary/inbox")
  char relative_path[GBX_VFS_MAX_PATH_BYTES];
} GbxResMgrWalkLookupRequest;

typedef struct GbxResMgrWalkLookupReply {
  GbxResourceReplyHeader header;
  uint32_t resolved_steps;
  uint32_t cache_ttl_ms;  // 0 = uncached dynamic node; >0 = cacheable in DirectoryEntryCache
  GbxResourceNodeCookie target_node_cookie;
  GbxNodeAttributes attributes;
} GbxResMgrWalkLookupReply;

// --- 2. Open ---
typedef struct GbxResMgrOpenRequest {
  GbxResourceRequestHeader header;
  GbxResourceNodeCookie node_cookie;
  GbxOpenFlags open_flags;
  uint32_t reserved;
} GbxResMgrOpenRequest;

typedef struct GbxResMgrOpenReply {
  GbxResourceReplyHeader header;
  GbxResourceOpenSessionId session_id;
  GbxNodeAttributes attributes;
} GbxResMgrOpenReply;

// --- 3. Create ---
typedef struct GbxResMgrCreateRequest {
  GbxResourceRequestHeader header;
  GbxResourceNodeCookie parent_dir_cookie;
  GbxOpenFlags open_flags;
  GbxNodePermissions permissions;
  uint16_t name_length;
  char name[GBX_VFS_MAX_NAME_BYTES];
} GbxResMgrCreateRequest;

typedef struct GbxResMgrCreateReply {
  GbxResourceReplyHeader header;
  GbxResourceNodeCookie created_node_cookie;
  GbxResourceOpenSessionId session_id;
  GbxNodeAttributes attributes;
} GbxResMgrCreateReply;

// --- 4. Read & 5. Write (payload bytes travel via zero-copy IPC ScatterBuffer segments) ---
typedef struct GbxResMgrReadRequest {
  GbxResourceRequestHeader header;
  GbxResourceNodeCookie node_cookie;
  GbxResourceOpenSessionId session_id;
  uint64_t offset_bytes;
  uint32_t requested_bytes;
  GbxOpenFlags open_flags;
} GbxResMgrReadRequest;

typedef struct GbxResMgrReadReply {
  GbxResourceReplyHeader header;
  uint32_t bytes_transferred;
  uint32_t end_of_file;
} GbxResMgrReadReply;

typedef struct GbxResMgrWriteRequest {
  GbxResourceRequestHeader header;
  GbxResourceNodeCookie node_cookie;
  GbxResourceOpenSessionId session_id;
  uint64_t offset_bytes;
  uint32_t payload_bytes;
  GbxOpenFlags open_flags;
} GbxResMgrWriteRequest;

typedef struct GbxResMgrWriteReply {
  GbxResourceReplyHeader header;
  uint32_t bytes_written;
  uint32_t reserved;
  uint64_t new_file_size_bytes;
} GbxResMgrWriteReply;

// --- 6. Seek ---
typedef struct GbxResMgrSeekRequest {
  GbxResourceRequestHeader header;
  GbxResourceNodeCookie node_cookie;
  GbxResourceOpenSessionId session_id;
  int64_t offset_delta;
  uint64_t current_offset;
  GbxSeekOrigin origin;
  uint8_t reserved[7];
} GbxResMgrSeekRequest;

typedef struct GbxResMgrSeekReply {
  GbxResourceReplyHeader header;
  uint64_t resulting_offset;
} GbxResMgrSeekReply;

// --- 7. Stat & 8. SetAttr ---
typedef struct GbxResMgrStatRequest {
  GbxResourceRequestHeader header;
  GbxResourceNodeCookie node_cookie;
  GbxResourceOpenSessionId session_id;
} GbxResMgrStatRequest;

typedef struct GbxResMgrStatReply {
  GbxResourceReplyHeader header;
  GbxNodeAttributes attributes;
} GbxResMgrStatReply;

typedef struct GbxResMgrSetAttrRequest {
  GbxResourceRequestHeader header;
  GbxResourceNodeCookie node_cookie;
  GbxResourceOpenSessionId session_id;
  GbxSetAttributesRequest changes;
} GbxResMgrSetAttrRequest;

typedef struct GbxResMgrSetAttrReply {
  GbxResourceReplyHeader header;
  GbxNodeAttributes updated_attributes;
} GbxResMgrSetAttrReply;

// --- 9. ReadDir (array of GbxDirectoryEntry written into reply ScatterBuffer) ---
typedef struct GbxResMgrReadDirRequest {
  GbxResourceRequestHeader header;
  GbxResourceNodeCookie dir_node_cookie;
  GbxResourceOpenSessionId session_id;
  uint64_t resume_cookie;
  uint32_t max_entries;
  uint32_t max_reply_bytes;
} GbxResMgrReadDirRequest;

typedef struct GbxResMgrReadDirReply {
  GbxResourceReplyHeader header;
  uint64_t next_resume_cookie;
  uint32_t entry_count;
  uint32_t reached_end;
} GbxResMgrReadDirReply;

// --- 10. Mkdir & 11. Unlink (also handles rmdir via GBX_RESMGR_MSG_FLAG_REMOVE_DIRECTORY) ---
typedef struct GbxResMgrMkdirRequest {
  GbxResourceRequestHeader header;
  GbxResourceNodeCookie parent_dir_cookie;
  GbxNodePermissions permissions;
  uint16_t name_length;
  uint32_t reserved;
  char name[GBX_VFS_MAX_NAME_BYTES];
} GbxResMgrMkdirRequest;

typedef struct GbxResMgrMkdirReply {
  GbxResourceReplyHeader header;
  GbxResourceNodeCookie dir_node_cookie;
  GbxNodeAttributes attributes;
} GbxResMgrMkdirReply;

typedef struct GbxResMgrUnlinkRequest {
  GbxResourceRequestHeader header;
  GbxResourceNodeCookie parent_dir_cookie;
  uint16_t name_length;
  uint16_t reserved[3];
  char name[GBX_VFS_MAX_NAME_BYTES];
} GbxResMgrUnlinkRequest;

// --- 12. Rename ---
typedef struct GbxResMgrRenameRequest {
  GbxResourceRequestHeader header;
  GbxResourceNodeCookie old_parent_cookie;
  GbxResourceNodeCookie new_parent_cookie;
  uint16_t old_name_length;
  uint16_t new_name_length;
  uint32_t flags;
  char old_name[GBX_VFS_MAX_NAME_BYTES];
  char new_name[GBX_VFS_MAX_NAME_BYTES];
} GbxResMgrRenameRequest;

// --- 13. Ioctl (input/output argument buffer travels in companion IPC ScatterBuffer) ---
typedef struct GbxResMgrIoctlRequest {
  GbxResourceRequestHeader header;
  GbxResourceNodeCookie node_cookie;
  GbxResourceOpenSessionId session_id;
  GbxIoctlCommand command;
  uint32_t input_bytes;
  uint32_t max_output_bytes;
  uint32_t reserved;
} GbxResMgrIoctlRequest;

typedef struct GbxResMgrIoctlReply {
  GbxResourceReplyHeader header;
  uint32_t output_bytes;
  uint32_t device_return_value;
} GbxResMgrIoctlReply;

// --- 14. Fsync ---
typedef struct GbxResMgrFsyncRequest {
  GbxResourceRequestHeader header;
  GbxResourceNodeCookie node_cookie;
  GbxResourceOpenSessionId session_id;
} GbxResMgrFsyncRequest;

// --- 15. MapVmo (server transfers a VirtualMemoryObject handle with attenuated rights) ---
typedef struct GbxResMgrMapVmoRequest {
  GbxResourceRequestHeader header;
  GbxResourceNodeCookie node_cookie;
  GbxResourceOpenSessionId session_id;
  uint64_t file_offset_bytes;
  uint32_t length_bytes;
  GbxMemoryProtection requested_protection;
} GbxResMgrMapVmoRequest;

typedef struct GbxResMgrMapVmoReply {
  GbxResourceReplyHeader header;
  GbxHandle transferred_vmo_handle;
  GbxHandleRights granted_rights;
  uint64_t vmo_base_offset_bytes;
} GbxResMgrMapVmoReply;

// --- 16. Close ---
typedef struct GbxResMgrCloseRequest {
  GbxResourceRequestHeader header;
  GbxResourceNodeCookie node_cookie;
  GbxResourceOpenSessionId session_id;
  uint8_t release_node_cookie;  // 1 = final kernel reference dropped (Plan 9 Tclunk)
  uint8_t reserved[7];
} GbxResMgrCloseRequest;

// --- 17. Cancel ---
typedef struct GbxResMgrCancelRequest {
  GbxResourceRequestHeader header;
  GbxResourceTransactionId target_transaction_id;
  GbxResourceOpenSessionId session_id;
} GbxResMgrCancelRequest;

// --- 18. StatFs & 19/20. Symlink ---
typedef struct GbxResMgrStatFsReply {
  GbxResourceReplyHeader header;
  GbxFileSystemStats stats;
} GbxResMgrStatFsReply;

typedef struct GbxResMgrSymlinkRequest {
  GbxResourceRequestHeader header;
  GbxResourceNodeCookie parent_dir_cookie;
  uint16_t link_name_length;
  uint16_t target_path_length;
  uint32_t reserved;
  char link_name[GBX_VFS_MAX_NAME_BYTES];
  char target_path[GBX_VFS_MAX_PATH_BYTES];
} GbxResMgrSymlinkRequest;

typedef struct GbxResMgrSymlinkReply {
  GbxResourceReplyHeader header;
  GbxResourceNodeCookie link_node_cookie;
  GbxNodeAttributes attributes;
} GbxResMgrSymlinkReply;

// Syscall request structure for GBX_SYSCALL_VFS_ATTACH_RESOURCE_MANAGER.
typedef struct GbxResourceManagerAttachRequest {
  uint32_t struct_size;
  GbxHandle server_channel_handle;
  GbxMountBindMode bind_mode;
  GbxNodeType root_node_type;  // Directory (tree server) or ServiceEndpoint / CharacterDevice
  uint16_t max_concurrent_transactions;
  GbxMountFlags mount_flags;
  char service_label[GBX_VFS_MAX_FS_TYPE_NAME_BYTES];
  char mount_path[GBX_VFS_MAX_PATH_BYTES];
} GbxResourceManagerAttachRequest;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>

static_assert(sizeof(GbxResourceRequestHeader) == 56);
static_assert(sizeof(GbxResourceReplyHeader) == 32);

static_assert(std::is_trivially_copyable_v<GbxResourceRequestHeader>);
static_assert(std::is_trivially_copyable_v<GbxResourceReplyHeader>);
static_assert(std::is_trivially_copyable_v<GbxResMgrWalkLookupRequest>);
static_assert(std::is_trivially_copyable_v<GbxResMgrWalkLookupReply>);
static_assert(std::is_trivially_copyable_v<GbxResMgrOpenRequest>);
static_assert(std::is_trivially_copyable_v<GbxResMgrOpenReply>);
static_assert(std::is_trivially_copyable_v<GbxResMgrCreateRequest>);
static_assert(std::is_trivially_copyable_v<GbxResMgrCreateReply>);
static_assert(std::is_trivially_copyable_v<GbxResMgrReadRequest>);
static_assert(std::is_trivially_copyable_v<GbxResMgrReadReply>);
static_assert(std::is_trivially_copyable_v<GbxResMgrWriteRequest>);
static_assert(std::is_trivially_copyable_v<GbxResMgrWriteReply>);
static_assert(std::is_trivially_copyable_v<GbxResMgrSeekRequest>);
static_assert(std::is_trivially_copyable_v<GbxResMgrSeekReply>);
static_assert(std::is_trivially_copyable_v<GbxResMgrStatRequest>);
static_assert(std::is_trivially_copyable_v<GbxResMgrStatReply>);
static_assert(std::is_trivially_copyable_v<GbxResMgrSetAttrRequest>);
static_assert(std::is_trivially_copyable_v<GbxResMgrSetAttrReply>);
static_assert(std::is_trivially_copyable_v<GbxResMgrReadDirRequest>);
static_assert(std::is_trivially_copyable_v<GbxResMgrReadDirReply>);
static_assert(std::is_trivially_copyable_v<GbxResMgrMkdirRequest>);
static_assert(std::is_trivially_copyable_v<GbxResMgrMkdirReply>);
static_assert(std::is_trivially_copyable_v<GbxResMgrUnlinkRequest>);
static_assert(std::is_trivially_copyable_v<GbxResMgrRenameRequest>);
static_assert(std::is_trivially_copyable_v<GbxResMgrIoctlRequest>);
static_assert(std::is_trivially_copyable_v<GbxResMgrIoctlReply>);
static_assert(std::is_trivially_copyable_v<GbxResMgrFsyncRequest>);
static_assert(std::is_trivially_copyable_v<GbxResMgrMapVmoRequest>);
static_assert(std::is_trivially_copyable_v<GbxResMgrMapVmoReply>);
static_assert(std::is_trivially_copyable_v<GbxResMgrCloseRequest>);
static_assert(std::is_trivially_copyable_v<GbxResMgrCancelRequest>);
static_assert(std::is_trivially_copyable_v<GbxResMgrStatFsReply>);
static_assert(std::is_trivially_copyable_v<GbxResMgrSymlinkRequest>);
static_assert(std::is_trivially_copyable_v<GbxResMgrSymlinkReply>);
static_assert(std::is_trivially_copyable_v<GbxResourceManagerAttachRequest>);

namespace gbx::kernel::abi::virtual_file_system {

enum class ResourceManagerOpcode : uint16_t {
  None = GBX_RESMGR_OP_NONE,
  WalkLookup = GBX_RESMGR_OP_WALK_LOOKUP,
  Open = GBX_RESMGR_OP_OPEN,
  Create = GBX_RESMGR_OP_CREATE,
  Read = GBX_RESMGR_OP_READ,
  Write = GBX_RESMGR_OP_WRITE,
  Seek = GBX_RESMGR_OP_SEEK,
  Stat = GBX_RESMGR_OP_STAT,
  SetAttr = GBX_RESMGR_OP_SET_ATTR,
  ReadDir = GBX_RESMGR_OP_READ_DIR,
  Mkdir = GBX_RESMGR_OP_MKDIR,
  Unlink = GBX_RESMGR_OP_UNLINK,
  Rename = GBX_RESMGR_OP_RENAME,
  Ioctl = GBX_RESMGR_OP_IOCTL,
  Fsync = GBX_RESMGR_OP_FSYNC,
  MapVmo = GBX_RESMGR_OP_MAP_VMO,
  Close = GBX_RESMGR_OP_CLOSE,
  Cancel = GBX_RESMGR_OP_CANCEL,
  StatFs = GBX_RESMGR_OP_STAT_FS,
  Readlink = GBX_RESMGR_OP_READLINK,
  Symlink = GBX_RESMGR_OP_SYMLINK,
};

}  // namespace gbx::contracts::virtual_file_system
#endif
