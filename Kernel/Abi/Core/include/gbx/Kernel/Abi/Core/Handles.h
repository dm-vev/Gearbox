/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   Handles.h
 *
 * 32-bit generation-tagged kernel handle encoding, pure World0 object types,
 * monotonically attenuable handle rights bitmask, and inline accessors.
 */

#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// 32-bit generation-tagged kernel handle:
//   bits [15:0]  = slot index inside Process HandleTable
//   bits [27:16] = 12-bit monotonic generation (catches use-after-close -> StaleHandle)
//   bits [31:28] = handle flags (e.g. non-inheritable / fixed)
typedef uint32_t GbxHandle;

#define GBX_HANDLE_INVALID ((GbxHandle)0U)
#define GBX_HANDLE_INDEX_MASK 0x0000FFFFU
#define GBX_HANDLE_GEN_SHIFT 16U
#define GBX_HANDLE_GEN_MASK 0x0FFFU
#define GBX_HANDLE_FLAGS_SHIFT 28U

typedef uint32_t GbxKernelObjectId;
typedef uint32_t GbxJobId;
typedef uint32_t GbxProcessId;
typedef uint32_t GbxThreadId;

// Pure World0 Kernel object types. User-space sessions (graphics, networking, radio, audio, etc.)
// are built over Channels, MemoryObjects, Events, and OpenFiles without adding OS types to Kernel.
typedef enum GbxObjectType : uint16_t {
  GBX_OBJ_NONE = 0,
  GBX_OBJ_JOB = 1,
  GBX_OBJ_PROCESS = 2,
  GBX_OBJ_THREAD = 3,
  GBX_OBJ_MEMORY_OBJECT = 4,
  GBX_OBJ_WAIT_SET = 5,
  GBX_OBJ_TIMER = 6,
  GBX_OBJ_CHANNEL = 7,
  GBX_OBJ_PORT = 8,
  GBX_OBJ_OPEN_FILE = 9,
  GBX_OBJ_MOUNT_NAMESPACE = 10,
  GBX_OBJ_RESOURCE_ENDPOINT = 11,
  GBX_OBJ_DYNAMIC_LIBRARY = 12,
  GBX_OBJ_EVENT = 13,
  GBX_OBJ_EVENT_PAIR = 14,
  GBX_OBJ_SEMAPHORE = 15,
  GBX_OBJ_INTERRUPT = 16,
  GBX_OBJ_PAGER = 17,
  GBX_OBJ_FILE_SYSTEM_WATCH = 18,
} GbxObjectType;

// Fine-grained per-handle rights (may only be attenuated on duplicate/transfer, never escalated).
typedef uint32_t GbxHandleRights;

#define GBX_RIGHT_NONE ((GbxHandleRights)0U)
#define GBX_RIGHT_DUPLICATE ((GbxHandleRights)(1U << 0))
#define GBX_RIGHT_TRANSFER ((GbxHandleRights)(1U << 1))
#define GBX_RIGHT_READ ((GbxHandleRights)(1U << 2))
#define GBX_RIGHT_WRITE ((GbxHandleRights)(1U << 3))
#define GBX_RIGHT_EXECUTE ((GbxHandleRights)(1U << 4))
#define GBX_RIGHT_MAP_READ ((GbxHandleRights)(1U << 5))
#define GBX_RIGHT_MAP_WRITE ((GbxHandleRights)(1U << 6))
#define GBX_RIGHT_MAP_EXECUTE ((GbxHandleRights)(1U << 7))
#define GBX_RIGHT_WAIT ((GbxHandleRights)(1U << 8))
#define GBX_RIGHT_SIGNAL ((GbxHandleRights)(1U << 9))
#define GBX_RIGHT_INSPECT ((GbxHandleRights)(1U << 10))
#define GBX_RIGHT_CONTROL ((GbxHandleRights)(1U << 11))
#define GBX_RIGHT_MANAGE_JOB ((GbxHandleRights)(1U << 12))
#define GBX_RIGHT_MANAGE_PROCESS ((GbxHandleRights)(1U << 13))
#define GBX_RIGHT_MANAGE_THREAD ((GbxHandleRights)(1U << 14))
#define GBX_RIGHT_SEAL ((GbxHandleRights)(1U << 15))
#define GBX_RIGHT_PIN_DMA ((GbxHandleRights)(1U << 16))
#define GBX_RIGHT_SAME_RIGHTS ((GbxHandleRights)0xFFFFFFFFU)

typedef struct GbxHandleInfo {
  uint32_t struct_size;
  GbxHandle handle;
  GbxKernelObjectId object_id;
  GbxObjectType object_type;
  uint16_t reserved;
  GbxHandleRights rights;
} GbxHandleInfo;

static inline GbxHandle gbx_handle_make(uint16_t slot_index, uint16_t generation, uint8_t flags) {
  return ((GbxHandle)(flags & 0x0FU) << GBX_HANDLE_FLAGS_SHIFT) |
         ((GbxHandle)(generation & GBX_HANDLE_GEN_MASK) << GBX_HANDLE_GEN_SHIFT) |
         (GbxHandle)slot_index;
}

static inline uint16_t gbx_handle_slot(GbxHandle h) {
  return (uint16_t)(h & GBX_HANDLE_INDEX_MASK);
}

static inline uint16_t gbx_handle_generation(GbxHandle h) {
  return (uint16_t)((h >> GBX_HANDLE_GEN_SHIFT) & GBX_HANDLE_GEN_MASK);
}

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(sizeof(GbxHandle) == 4);
static_assert(sizeof(GbxHandleInfo) == 20);
static_assert(std::is_trivially_copyable_v<GbxHandleInfo>);
#endif
