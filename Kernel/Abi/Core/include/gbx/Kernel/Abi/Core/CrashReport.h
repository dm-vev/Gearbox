/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   CrashReport.h
 *
 * Portable fault classification and crash minidump container pairing
 * architecture-neutral metadata and backtrace frames with an opaque 128-byte
 * architecture-specific register payload.
 */

#pragma once

#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/Status.h"

#ifdef __cplusplus
extern "C" {
#endif

// Portable fault classification (zero CPU-architecture coupling).
typedef enum GbxFaultReason : uint32_t {
  GBX_FAULT_UNKNOWN = 0,
  GBX_FAULT_MEMORY_PROTECTION_VIOLATION = 1,
  GBX_FAULT_ILLEGAL_INSTRUCTION = 2,
  GBX_FAULT_BUS_OR_ACCESS_ERROR = 3,
  GBX_FAULT_UNALIGNED_ACCESS = 4,
  GBX_FAULT_ARITHMETIC_ERROR = 5,
  GBX_FAULT_STACK_OVERFLOW = 6,
  GBX_FAULT_WATCHDOG_TIMEOUT = 7,
  GBX_FAULT_ASSERTION_PANIC = 8,
} GbxFaultReason;

#define GBX_CRASH_MINIDUMP_MAGIC 0x48535243U  // "CRSH"
#define GBX_CRASH_MAX_BACKTRACE 16U
#define GBX_CRASH_MAX_ARCH_REGISTER_BYTES 128U

// Portable crash report containing normalized fault metadata plus an opaque architecture-specific
// register payload (decoded via Contracts/Architecture/<Arch>/* by crash tools).
typedef struct GbxCrashMinidump {
  uint32_t struct_size;
  uint32_t magic;
  GbxProcessId process_id;
  GbxThreadId thread_id;
  GbxFaultReason reason;
  uint32_t core_id;
  GbxMonotonicNanoseconds timestamp_ns;
  uint64_t instruction_pointer;
  uint64_t stack_pointer;
  uint64_t fault_address;
  char process_name[32];
  uint32_t backtrace_depth;
  uint32_t reserved;
  uint64_t backtrace_addresses[GBX_CRASH_MAX_BACKTRACE];
  uint32_t architecture_tag;        // e.g. GBX_ESP32S3_ARCH_TAG ("32S3") or Host tag
  uint32_t arch_register_size;
  uint8_t arch_register_bytes[GBX_CRASH_MAX_ARCH_REGISTER_BYTES];
} GbxCrashMinidump;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(std::is_trivially_copyable_v<GbxCrashMinidump>);
#endif
