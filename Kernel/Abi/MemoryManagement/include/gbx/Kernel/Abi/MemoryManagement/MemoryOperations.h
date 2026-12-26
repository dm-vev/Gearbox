/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   MemoryOperations.h
 *
 * Memory commit/cache operations, address-space map flags, CoW slice/clone
 * options, DMA pinning requests, pressure events, and 3-stage OOM reclaim
 * escalation report structures.
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/MemoryManagement/MemoryTypes.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum GbxMemoryCommitOp : uint8_t {
  GBX_MEM_OP_COMMIT = 1,            // Ensure physical frames back [offset, offset + length)
  GBX_MEM_OP_DECOMMIT = 2,          // Release backing frames (e.g. trim tile/image cache on Warning)
  GBX_MEM_OP_ZERO = 3,              // Zero memory range securely
  GBX_MEM_OP_CACHE_CLEAN = 4,       // Flush CPU data cache to RAM before DMA TX
  GBX_MEM_OP_CACHE_INVALIDATE = 5,  // Invalidate CPU data cache after DMA RX
  GBX_MEM_OP_CACHE_CLEAN_INV = 6,
} GbxMemoryCommitOp;

typedef uint32_t GbxMemoryMapFlags;
#define GBX_MEM_MAP_AUTO_PLACE ((GbxMemoryMapFlags)0U)
#define GBX_MEM_MAP_SPECIFIC_VADDR ((GbxMemoryMapFlags)(1U << 0))
#define GBX_MEM_MAP_GUARD_BELOW ((GbxMemoryMapFlags)(1U << 1))
#define GBX_MEM_MAP_GUARD_ABOVE ((GbxMemoryMapFlags)(1U << 2))
#define GBX_MEM_MAP_RANDOMIZE_ASLR ((GbxMemoryMapFlags)(1U << 3))
#define GBX_MEM_MAP_COPY_ON_WRITE ((GbxMemoryMapFlags)(1U << 4))
#define GBX_MEM_MAP_NO_OVERWRITE ((GbxMemoryMapFlags)(1U << 5))

#define GBX_MEM_SLICE_FLAG_SHARED 0U
#define GBX_MEM_SLICE_FLAG_COPY_ON_WRITE (1U << 0)
#define GBX_MEM_SLICE_FLAG_RESIZABLE_CLONE (1U << 1)

typedef struct GbxMemorySliceOptions {
  uint32_t struct_size;
  GbxHandle parent_memory_object;
  uint32_t offset_bytes;
  uint32_t length_bytes;
  uint32_t flags;  // GBX_MEM_SLICE_FLAG_*
} GbxMemorySliceOptions;

typedef struct GbxMemoryCloneCowOptions {
  uint32_t struct_size;
  GbxHandle source_memory_object;
  uint32_t offset_bytes;
  uint32_t length_bytes;
  uint32_t flags;
} GbxMemoryCloneCowOptions;

typedef uint32_t GbxDmaPinFlags;
#define GBX_DMA_PIN_DEVICE_TO_MEMORY ((GbxDmaPinFlags)(1U << 0))
#define GBX_DMA_PIN_MEMORY_TO_DEVICE ((GbxDmaPinFlags)(1U << 1))
#define GBX_DMA_PIN_CONTIGUOUS_REQUIRED ((GbxDmaPinFlags)(1U << 2))

typedef struct GbxDmaPinRequest {
  uint32_t struct_size;
  GbxHandle memory_object;
  uint32_t offset_bytes;
  uint32_t length_bytes;
  uint32_t required_alignment_bytes;
  uint32_t max_scatter_segments;
  GbxDmaPinFlags flags;
} GbxDmaPinRequest;

typedef struct GbxMemoryMapRequest {
  uint32_t struct_size;
  GbxHandle memory_object;
  uintptr_t desired_vaddr;  // Ignored unless GBX_MEM_MAP_SPECIFIC_VADDR is set
  uint32_t object_offset_bytes;
  uint32_t length_bytes;
  GbxMemoryProtection protection;
  GbxMemoryMapFlags flags;
} GbxMemoryMapRequest;

typedef struct GbxMemoryCommitRequest {
  uint32_t struct_size;
  GbxHandle memory_object;
  uint32_t offset_bytes;
  uint32_t length_bytes;
  GbxMemoryCommitOp operation;
  uint8_t reserved[3];
} GbxMemoryCommitRequest;

typedef struct GbxMemoryPressureEvent {
  GbxMemoryPressureLevel level;
  uint8_t reserved[3];
  uint32_t free_ram_bytes;
  uint32_t target_reclaim_bytes;
} GbxMemoryPressureEvent;

// 3-stage deterministic OOM reclamation escalation ladder:
//   Stage 1: PageFrameReclaimer evicts clean/writeback demand-paged & unpinned XIP frames
//   Stage 2: Broadcasts cache-trim pressure signal to active/background World1 applications
//   Stage 3: Checkpoints LRU background Process to /sd/sys/state/<app_id>.chk & frees PSRAM arena
typedef enum GbxOomReclaimStage : uint8_t {
  GBX_OOM_STAGE_NONE = 0,
  GBX_OOM_STAGE_PAGE_FRAME_RECLAIMER = 1,
  GBX_OOM_STAGE_APP_CACHE_TRIM_SIGNAL = 2,
  GBX_OOM_STAGE_LRU_PROCESS_CHECKPOINT = 3,
} GbxOomReclaimStage;

typedef struct GbxOomReclaimReport {
  uint32_t struct_size;
  GbxOomReclaimStage highest_stage_reached;
  uint8_t reserved[3];
  uint32_t evicted_page_frames;
  uint32_t trim_signaled_processes;
  uint32_t checkpointed_processes;
  uint32_t total_freed_bytes;
} GbxOomReclaimReport;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(std::is_trivially_copyable_v<GbxMemorySliceOptions>);
static_assert(std::is_trivially_copyable_v<GbxMemoryCloneCowOptions>);
static_assert(std::is_trivially_copyable_v<GbxDmaPinRequest>);
static_assert(std::is_trivially_copyable_v<GbxMemoryMapRequest>);
static_assert(std::is_trivially_copyable_v<GbxMemoryCommitRequest>);
static_assert(std::is_trivially_copyable_v<GbxMemoryPressureEvent>);
static_assert(std::is_trivially_copyable_v<GbxOomReclaimReport>);
#endif
