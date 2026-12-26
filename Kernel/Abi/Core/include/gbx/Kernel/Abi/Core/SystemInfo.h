/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   SystemInfo.h
 *
 * Runtime hardware geometry, SRAM/PSRAM/Flash XIP memory statistics, and
 * per-core scheduler/idle accounting snapshots.
 */

#pragma once

#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Status.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct GbxHardwareInfo {
  uint32_t struct_size;
  GbxAbiVersion kernel_abi_version;
  uint32_t cpu_core_count;
  uint32_t cpu_frequency_mhz;
  uint32_t sram_total_bytes;
  uint32_t psram_total_bytes;
  uint32_t flash_total_bytes;
  uint32_t mmu_page_size_bytes;  // 65536 on ESP32-S3
  uint16_t display_width;        // 320
  uint16_t display_height;       // 240
  char board_name[32];           // "LilyGO T-Deck Plus" or "Gearbox6 Host Simulator"
} GbxHardwareInfo;

typedef struct GbxMemoryStats {
  uint32_t struct_size;
  uint32_t sram_free_bytes;
  uint32_t sram_slab_used_bytes;
  uint32_t psram_total_frames;
  uint32_t psram_free_frames;
  uint32_t flash_xip_total_slots;
  uint32_t flash_xip_used_slots;
  uint32_t flash_xip_cache_hits;
  uint32_t flash_xip_cache_misses;
} GbxMemoryStats;

typedef struct GbxCoreStats {
  uint32_t struct_size;
  uint32_t core_id;
  uint64_t idle_time_ns;
  uint64_t active_time_ns;
  uint64_t context_switches;
  uint64_t interrupt_count;
  uint64_t light_sleep_entries;
} GbxCoreStats;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(std::is_trivially_copyable_v<GbxHardwareInfo>);
static_assert(std::is_trivially_copyable_v<GbxMemoryStats>);
static_assert(std::is_trivially_copyable_v<GbxCoreStats>);
#endif
