/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   MemoryTypes.h
 *
 * Portable memory geometry, W^X-enforced protection bits, monotonic sealing
 * flags, backing/cache/XIP policies, pressure levels, and arena heap stats.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Handles.h"

#ifdef __cplusplus
extern "C" {
#endif

// Portable memory geometry queried at runtime from the active Architecture backend
// (e.g. 65536-byte MMU pages on ESP32-S3, 4096-byte pages on Linux Host Simulator).
typedef struct GbxMemoryGeometry {
  uint32_t struct_size;
  uint32_t page_size_bytes;
  uintptr_t user_code_window_base;
  uintptr_t user_data_window_base;
  uint32_t external_ram_frame_count;
  uint32_t xip_cache_slot_count;
} GbxMemoryGeometry;

typedef uint32_t GbxMemoryProtection;
#define GBX_MEM_PROT_NONE ((GbxMemoryProtection)0U)
#define GBX_MEM_PROT_READ ((GbxMemoryProtection)(1U << 0))
#define GBX_MEM_PROT_WRITE ((GbxMemoryProtection)(1U << 1))
#define GBX_MEM_PROT_EXECUTE ((GbxMemoryProtection)(1U << 2))

static inline bool gbx_memory_protection_violates_wx(GbxMemoryProtection protection) {
  return ((protection & GBX_MEM_PROT_WRITE) != 0U) && ((protection & GBX_MEM_PROT_EXECUTE) != 0U);
}

// Monotonic sealing flags preventing mutation, resizing, or executable remapping before zero-copy
// handoff across untrusted World1 processes.
typedef uint32_t GbxMemorySealFlags;
#define GBX_MEM_SEAL_NONE ((GbxMemorySealFlags)0U)
#define GBX_MEM_SEAL_WRITE ((GbxMemorySealFlags)(1U << 0))
#define GBX_MEM_SEAL_SHRINK ((GbxMemorySealFlags)(1U << 1))
#define GBX_MEM_SEAL_GROW ((GbxMemorySealFlags)(1U << 2))
#define GBX_MEM_SEAL_EXECUTABLE_MAPPING ((GbxMemorySealFlags)(1U << 3))
#define GBX_MEM_SEAL_FUTURE_SEAL ((GbxMemorySealFlags)(1U << 4))
#define GBX_MEM_SEAL_ALL_IMMUTABLE                                                   \
  ((GbxMemorySealFlags)(GBX_MEM_SEAL_WRITE | GBX_MEM_SEAL_SHRINK | GBX_MEM_SEAL_GROW | \
                        GBX_MEM_SEAL_EXECUTABLE_MAPPING | GBX_MEM_SEAL_FUTURE_SEAL))

#define GBX_MEM_OBJ_FLAG_NONE 0U
#define GBX_MEM_OBJ_FLAG_RESIZABLE (1U << 0)
#define GBX_MEM_OBJ_FLAG_ZERO_ON_COMMIT (1U << 1)
#define GBX_MEM_OBJ_FLAG_EVICTABLE_CACHE (1U << 2)

typedef enum GbxCachePolicy : uint8_t {
  GBX_CACHE_WRITE_BACK = 0,
  GBX_CACHE_WRITE_THROUGH = 1,
  GBX_CACHE_UNCACHED_DMA = 2,
} GbxCachePolicy;

typedef enum GbxXipPlacement : uint8_t {
  GBX_XIP_RAM = 0,          // Zero flash wear; default for dynamic apps
  GBX_XIP_FLASH_CACHE = 1,  // LRU Flash XIP partition for hot shared libraries/services
  GBX_XIP_AUTO_POLICY = 2,
} GbxXipPlacement;

typedef enum GbxMemoryBackingKind : uint8_t {
  GBX_BACKING_PSRAM_PAGED = 0,
  GBX_BACKING_PSRAM_CONTIGUOUS_DMA = 1,
  GBX_BACKING_FLASH_XIP_SLOT = 2,
  GBX_BACKING_SLICE_CLONE = 3,
  GBX_BACKING_PAGER_EVICTABLE = 4,  // Demand-paged / LRU-evictable VFS file (ROMs, maps, books)
  GBX_BACKING_PHYSICAL_MMIO = 5,
  GBX_BACKING_COPY_ON_WRITE = 6,    // Private CoW clone sharing immutable parent frames until write
} GbxMemoryBackingKind;

typedef enum GbxMemoryPressureLevel : uint8_t {
  GBX_PRESSURE_NORMAL = 0,
  GBX_PRESSURE_WARNING = 1,
  GBX_PRESSURE_CRITICAL = 2,
} GbxMemoryPressureLevel;

typedef struct GbxMemoryObjectCreateOptions {
  uint32_t struct_size;
  uint32_t size_bytes;
  GbxMemoryBackingKind backing_kind;
  GbxCachePolicy cache_policy;
  uint16_t flags;
} GbxMemoryObjectCreateOptions;

typedef struct GbxMemoryObjectInfo {
  uint32_t struct_size;
  GbxKernelObjectId object_id;
  uint32_t size_bytes;
  uint32_t committed_pages;
  GbxMemoryBackingKind backing_kind;
  GbxCachePolicy cache_policy;
  uint8_t is_sealed;
  uint8_t is_pinned;
} GbxMemoryObjectInfo;

typedef struct GbxMemoryMappingInfo {
  uint32_t struct_size;
  uintptr_t virtual_address;
  uint32_t size_bytes;
  uint32_t object_offset;
  GbxMemoryProtection protection;
  GbxKernelObjectId memory_object_id;
} GbxMemoryMappingInfo;

typedef struct GbxHeapStats {
  uint32_t struct_size;
  uint32_t quota_bytes;
  uint32_t used_bytes;
  uint32_t peak_used_bytes;
  uint32_t free_bytes;
  uint32_t largest_free_block_bytes;
  uint32_t allocation_count;
  uint32_t allocation_failures;
} GbxHeapStats;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(std::is_trivially_copyable_v<GbxMemoryGeometry>);
static_assert(std::is_trivially_copyable_v<GbxMemoryObjectCreateOptions>);
static_assert(std::is_trivially_copyable_v<GbxMemoryObjectInfo>);
static_assert(std::is_trivially_copyable_v<GbxMemoryMappingInfo>);
static_assert(std::is_trivially_copyable_v<GbxHeapStats>);
#endif
