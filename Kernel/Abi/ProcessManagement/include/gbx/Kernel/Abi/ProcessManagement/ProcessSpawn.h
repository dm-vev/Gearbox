/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   ProcessSpawn.h
 *
 * Initial handle slot assignments, spawn flags, capability-attenuated process
 * spawn request, and returned process/thread handle pair.
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Capabilities.h"
#include "gbx/Kernel/Abi/Core/Handles.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GBX_SPAWN_MAX_INITIAL_HANDLES 8U

typedef enum GbxInitialHandleSlot : uint16_t {
  GBX_INIT_HANDLE_BOOTSTRAP_CHANNEL = 0,
  GBX_INIT_HANDLE_STDIN = 1,
  GBX_INIT_HANDLE_STDOUT = 2,
  GBX_INIT_HANDLE_STDERR = 3,
  GBX_INIT_HANDLE_WORKING_DIR = 4,
  GBX_INIT_HANDLE_MOUNT_NAMESPACE = 5,
  GBX_INIT_HANDLE_USER_0 = 16,
} GbxInitialHandleSlot;

typedef struct GbxInitialHandleTransfer {
  GbxHandle source_handle;
  GbxHandleRights attenuated_rights;
  GbxInitialHandleSlot target_slot;
  uint16_t reserved;
} GbxInitialHandleTransfer;

typedef uint32_t GbxSpawnFlags;
#define GBX_SPAWN_FLAG_NONE ((GbxSpawnFlags)0U)
#define GBX_SPAWN_FLAG_START_SUSPENDED ((GbxSpawnFlags)(1U << 0))  // For debugger attachment
#define GBX_SPAWN_FLAG_RESUME_CHECKPOINT ((GbxSpawnFlags)(1U << 1))
#define GBX_SPAWN_FLAG_ISOLATED_NAMESPACE ((GbxSpawnFlags)(1U << 2))

typedef struct GbxProcessSpawnRequest {
  uint32_t struct_size;
  GbxHandle target_job;               // GBX_HANDLE_INVALID = caller's Job
  GbxHandle package_file_handle;      // Optional open VFS handle; if invalid, use package_path
  const char* package_path;           // e.g. "/sd/apps/Terminal/app.gbx"
  const char* working_directory;      // e.g. "/sd/notes"
  const char* packed_argv;            // Null-separated argv strings
  uint32_t argv_count;
  uint32_t argv_total_bytes;
  const char* packed_envp;            // Null-separated "KEY=VALUE" strings
  uint32_t envp_count;
  uint32_t envp_total_bytes;
  GbxSpawnFlags flags;
  uint32_t initial_handle_count;
  GbxInitialHandleTransfer initial_handles[GBX_SPAWN_MAX_INITIAL_HANDLES];
  GbxCapabilityMask capability_attenuation_mask;  // Further restricts manifest capabilities
} GbxProcessSpawnRequest;

typedef struct GbxProcessSpawnResult {
  uint32_t struct_size;
  GbxHandle process_handle;
  GbxHandle main_thread_handle;
  GbxProcessId process_id;
  GbxThreadId main_thread_id;
} GbxProcessSpawnResult;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(std::is_trivially_copyable_v<GbxInitialHandleTransfer>);
static_assert(std::is_trivially_copyable_v<GbxProcessSpawnRequest>);
static_assert(std::is_trivially_copyable_v<GbxProcessSpawnResult>);
#endif
