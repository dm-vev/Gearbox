/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   ProcessTypes.h
 *
 * Process and thread lifecycle states, core affinity, priority band constants,
 * Job policy ceiling, and process/thread inspection snapshots.
 */

#pragma once

#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Capabilities.h"
#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/Status.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum GbxProcessState : uint8_t {
  GBX_PROCESS_CREATED = 0,
  GBX_PROCESS_STARTING = 1,
  GBX_PROCESS_ACTIVE = 2,
  GBX_PROCESS_BACKGROUND = 3,
  GBX_PROCESS_SUSPENDING = 4,
  GBX_PROCESS_SUSPENDED_CHECKPOINTED = 5,
  GBX_PROCESS_RESUMING = 6,
  GBX_PROCESS_EXITING = 7,
  GBX_PROCESS_ZOMBIE = 8,
  GBX_PROCESS_FAULTED = 9,
} GbxProcessState;

typedef enum GbxThreadState : uint8_t {
  GBX_THREAD_CREATED = 0,
  GBX_THREAD_READY = 1,
  GBX_THREAD_RUNNING = 2,
  GBX_THREAD_BLOCKED_MUTEX = 3,
  GBX_THREAD_BLOCKED_IPC_SEND = 4,
  GBX_THREAD_BLOCKED_IPC_RECEIVE = 5,
  GBX_THREAD_BLOCKED_IPC_REPLY = 6,
  GBX_THREAD_BLOCKED_WAITSET = 7,
  GBX_THREAD_SLEEPING = 8,
  GBX_THREAD_SUSPENDED = 9,
  GBX_THREAD_DEAD = 10,
} GbxThreadState;

typedef enum GbxCoreAffinity : uint8_t {
  GBX_CORE_ANY = 0,
  GBX_CORE_0_REALTIME = 1,
  GBX_CORE_1_GENERAL = 2,
} GbxCoreAffinity;

#define GBX_PRIORITY_IDLE 0U
#define GBX_PRIORITY_BACKGROUND 4U
#define GBX_PRIORITY_NORMAL 12U
#define GBX_PRIORITY_INTERACTIVE 18U
#define GBX_PRIORITY_DAEMON_HIGH 22U
#define GBX_PRIORITY_ISOCHRONOUS_DMA 26U
#define GBX_PRIORITY_HARD_REALTIME 30U
#define GBX_PRIORITY_MAX 31U

typedef struct GbxJobPolicy {
  uint32_t struct_size;
  GbxCapabilityMask capability_ceiling;
  uint32_t max_psram_bytes;
  uint16_t max_processes;
  uint16_t max_threads;
  uint16_t max_handles;
  uint8_t oom_protected;
  uint8_t reserved;
} GbxJobPolicy;

typedef struct GbxProcessInfo {
  uint32_t struct_size;
  GbxProcessId process_id;
  GbxJobId parent_job_id;
  GbxProcessState state;
  uint8_t is_privileged_daemon;
  uint16_t thread_count;
  uint32_t psram_used_bytes;
  uint32_t psram_quota_bytes;
  uint32_t handle_count;
  int32_t exit_code;
  GbxMonotonicNanoseconds start_time_ns;
  GbxMonotonicNanoseconds last_active_ns;
  char image_identifier[32];
} GbxProcessInfo;

typedef struct GbxThreadInfo {
  uint32_t struct_size;
  GbxThreadId thread_id;
  GbxProcessId owner_process_id;
  GbxThreadState state;
  GbxCoreAffinity affinity;
  uint8_t base_priority;
  uint8_t effective_priority;  // Reflects active Priority Inheritance boost
  uint32_t stack_size_bytes;
  uint32_t stack_high_water_bytes;
  GbxMonotonicNanoseconds cpu_time_ns;
  char name[24];
} GbxThreadInfo;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(std::is_trivially_copyable_v<GbxJobPolicy>);
static_assert(std::is_trivially_copyable_v<GbxProcessInfo>);
static_assert(std::is_trivially_copyable_v<GbxThreadInfo>);
#endif
