/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   Diagnostics.h
 *
 * Fixed 32-byte lock-free kernel trace event records, trace categories/phases,
 * log severity levels, and structured kernel log ring entries.
 */

#pragma once

#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/Status.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum GbxTraceCategory : uint16_t {
  GBX_TRACE_SCHEDULER = 1,
  GBX_TRACE_INTERRUPT = 2,
  GBX_TRACE_SYSCALL = 3,
  GBX_TRACE_IPC = 4,
  GBX_TRACE_MEMORY = 5,
  GBX_TRACE_VFS = 6,
  GBX_TRACE_SPI_ARBITER = 7,
  GBX_TRACE_RADIO = 8,
  GBX_TRACE_POWER = 9,
  GBX_TRACE_USER = 100,
} GbxTraceCategory;

typedef enum GbxTracePhase : uint8_t {
  GBX_TRACE_INSTANT = 0,
  GBX_TRACE_BEGIN = 1,
  GBX_TRACE_END = 2,
  GBX_TRACE_COUNTER = 3,
} GbxTracePhase;

// Fixed 32-byte lock-free kernel trace record (for Terminal profiler / performance auditing).
typedef struct GbxTraceEvent {
  GbxMonotonicNanoseconds timestamp_ns;
  GbxTraceCategory category;
  GbxTracePhase phase;
  uint8_t core_id;
  uint32_t event_id;
  GbxThreadId thread_id;
  uint32_t arg0;
  uint64_t arg1;
} GbxTraceEvent;

typedef enum GbxKernelLogLevel : uint8_t {
  GBX_LOG_TRACE = 0,
  GBX_LOG_DEBUG = 1,
  GBX_LOG_INFO = 2,
  GBX_LOG_WARNING = 3,
  GBX_LOG_ERROR = 4,
  GBX_LOG_CRITICAL = 5,
} GbxKernelLogLevel;

typedef struct GbxKernelLogEntry {
  GbxMonotonicNanoseconds timestamp_ns;
  uint32_t sequence_number;
  GbxProcessId source_process_id;
  GbxKernelLogLevel level;
  uint8_t core_id;
  uint16_t message_length;
  char subsystem[16];
  char message[96];
} GbxKernelLogEntry;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(sizeof(GbxTraceEvent) == 32);
static_assert(std::is_trivially_copyable_v<GbxTraceEvent>);
static_assert(std::is_trivially_copyable_v<GbxKernelLogEntry>);
#endif
