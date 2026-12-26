/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   ThreadControl.h
 *
 * Thread creation options (target process, stack size, affinity, priority)
 * and startup parameters (entry point, stack top, TLS base, arguments).
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/ProcessManagement/ProcessTypes.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct GbxThreadCreateOptions {
  uint32_t struct_size;
  GbxHandle target_process;  // GBX_HANDLE_INVALID = current process
  uint32_t stack_size_bytes;
  GbxCoreAffinity affinity;
  uint8_t base_priority;
  uint16_t flags;
  char name[24];
} GbxThreadCreateOptions;

typedef struct GbxThreadStartParams {
  uint32_t struct_size;
  uintptr_t entry_address;
  uintptr_t stack_top_address;  // 0 = kernel allocates stack inside process heap/aspace
  uintptr_t tls_base_address;   // Thread-Local Storage block pointer for C++20 thread_local
  uintptr_t argument0;
  uintptr_t argument1;
} GbxThreadStartParams;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(std::is_trivially_copyable_v<GbxThreadCreateOptions>);
static_assert(std::is_trivially_copyable_v<GbxThreadStartParams>);
#endif
