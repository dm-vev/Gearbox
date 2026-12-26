/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   Clock.h
 *
 * Kernel clock domain identifiers (monotonic, boottime, wall UTC, CPU time),
 * time synchronization sources, wall-time snapshot, and timezone metadata.
 */

#pragma once

#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Status.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum GbxClockId : uint8_t {
  GBX_CLOCK_MONOTONIC = 0,          // Active CPU uptime excluding deep sleep
  GBX_CLOCK_BOOTTIME = 1,           // Continuous monotonic counter including sleep intervals
  GBX_CLOCK_WALL_UTC = 2,           // Unix epoch UTC wall clock
  GBX_CLOCK_PROCESS_CPU_TIME = 3,   // Per-process cumulative CPU execution time
  GBX_CLOCK_THREAD_CPU_TIME = 4,    // Per-thread cumulative CPU execution time
} GbxClockId;

typedef enum GbxTimeSyncSource : uint8_t {
  GBX_TIME_UNSYNCED = 0,
  GBX_TIME_RTC_BACKUP = 1,
  GBX_TIME_MANUAL = 2,
  GBX_TIME_EXTERNAL_RADIO = 3,
  GBX_TIME_NETWORK = 4,
  GBX_TIME_GNSS_PPS = 5,
} GbxTimeSyncSource;

typedef struct GbxWallTime {
  int64_t unix_seconds;
  uint32_t nanoseconds;
  GbxTimeSyncSource sync_source;
  uint8_t reserved[3];
  uint32_t estimated_drift_ms;
  uint32_t reserved2;
} GbxWallTime;

typedef struct GbxTimezoneInfo {
  int32_t utc_offset_seconds;
  int32_t dst_offset_seconds;
  uint8_t is_dst_active;
  uint8_t reserved[3];
  char name[32];  // IANA or fixed UTC offset identifier
} GbxTimezoneInfo;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(sizeof(GbxWallTime) == 24);
static_assert(std::is_trivially_copyable_v<GbxWallTime>);
static_assert(std::is_trivially_copyable_v<GbxTimezoneInfo>);
#endif
