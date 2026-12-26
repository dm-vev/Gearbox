/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   ResourceAccounting.h
 *
 * Thread scheduling disciplines (round-robin, FIFO, EDF, idle), deadline
 * budget parameters, per-process resource limits, and I/O accounting.
 */

#pragma once

#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Status.h"

#ifdef __cplusplus
extern "C" {
#endif

// Thread scheduling disciplines supporting hard-realtime FIFO, timesliced round-robin, and
// periodic deadline scheduling (EDF).
typedef enum GbxSchedulingPolicy : uint8_t {
  GBX_SCHED_FIXED_PRIORITY_ROUND_ROBIN = 0,
  GBX_SCHED_FIXED_PRIORITY_FIFO = 1,
  GBX_SCHED_EARLIEST_DEADLINE_FIRST = 2,
  GBX_SCHED_IDLE_BACKGROUND = 3,
} GbxSchedulingPolicy;

typedef struct GbxDeadlineScheduleParams {
  uint64_t runtime_budget_ns;
  uint64_t period_ns;
  uint64_t relative_deadline_ns;
} GbxDeadlineScheduleParams;

// Per-Process kernel resource limits preventing SRAM/PSRAM/DMA/IPC starvation.
typedef struct GbxResourceLimits {
  uint32_t struct_size;
  uint32_t max_user_heap_bytes;
  uint32_t max_mapped_vmo_bytes;
  uint32_t max_pinned_dma_bytes;
  uint32_t max_ipc_queued_bytes;
  uint16_t max_handles;
  uint16_t max_open_files;
  uint16_t max_threads;
  uint16_t cpu_bandwidth_permille;  // 1..1000
} GbxResourceLimits;

// Per-Process pure kernel CPU, memory-fault, DMA, IPC, and VFS I/O accounting counters.
typedef struct GbxProcessIoAccounting {
  uint32_t struct_size;
  GbxMonotonicNanoseconds cpu_active_time_ns;
  uint64_t dma_bytes_transferred;
  uint64_t vfs_bytes_read;
  uint64_t vfs_bytes_written;
  uint64_t ipc_messages_sent;
  uint64_t ipc_bytes_transferred;
  uint32_t page_fault_count;
  uint32_t context_switch_count;
} GbxProcessIoAccounting;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(std::is_trivially_copyable_v<GbxDeadlineScheduleParams>);
static_assert(std::is_trivially_copyable_v<GbxResourceLimits>);
static_assert(std::is_trivially_copyable_v<GbxProcessIoAccounting>);
#endif
