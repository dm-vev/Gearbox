/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   Debugging.h
 *
 * Hierarchical exception routing scopes (Thread -> Process -> Job),
 * resolution dispositions, exception message envelope, and remote memory
 * transfer descriptor.
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "gbx/Kernel/Abi/Core/CrashReport.h"
#include "gbx/Kernel/Abi/Core/Handles.h"

#ifdef __cplusplus
extern "C" {
#endif

// Hierarchical exception handling (Zircon model: Thread -> Process -> Job -> KernelCrashLog).
typedef enum GbxExceptionScope : uint8_t {
  GBX_EXCEPTION_SCOPE_THREAD = 1,
  GBX_EXCEPTION_SCOPE_PROCESS = 2,
  GBX_EXCEPTION_SCOPE_JOB = 3,
} GbxExceptionScope;

typedef enum GbxExceptionDisposition : uint8_t {
  GBX_EXCEPTION_PASS_TO_NEXT = 0,  // Escalate to parent scope (Thread -> Process -> Job)
  GBX_EXCEPTION_RESUME_THREAD = 1, // Debugger handled breakpoint/fault; resume execution
  GBX_EXCEPTION_TERMINATE_PROCESS = 2,
} GbxExceptionDisposition;

typedef struct GbxExceptionMessage {
  uint32_t struct_size;
  GbxExceptionScope delivered_scope;
  uint8_t reserved[3];
  GbxHandle exception_token;  // Reply with GbxExceptionDisposition to resolve suspended thread
  GbxCrashMinidump minidump;
} GbxExceptionMessage;

typedef struct GbxProcessMemoryTransferRequest {
  uint32_t struct_size;
  GbxHandle target_process;
  uintptr_t remote_virtual_address;
  void* local_buffer;
  size_t length_bytes;
} GbxProcessMemoryTransferRequest;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(std::is_trivially_copyable_v<GbxExceptionMessage>);
static_assert(std::is_trivially_copyable_v<GbxProcessMemoryTransferRequest>);
#endif
