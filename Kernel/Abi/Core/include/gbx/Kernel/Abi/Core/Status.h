/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   Status.h
 *
 * Binary status code contract (0 = OK, negative domain-encoded error),
 * frozen ABI version descriptor, and monotonic/deadline nanosecond aliases.
 */

#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Binary status code: 0 = OK, negative = -((domain << 16) | specific_code).
// Mirrors gbx::foundation::StatusCode 1:1 across World0 <-> World1.
typedef int32_t GbxStatus;

#define GBX_STATUS_OK ((GbxStatus)0)

typedef struct GbxAbiVersion {
  uint16_t major;
  uint16_t minor;
  uint16_t patch;
  uint16_t flags;
} GbxAbiVersion;

#define GBX_ABI_VERSION_MAJOR 1U
#define GBX_ABI_VERSION_MINOR 0U
#define GBX_ABI_VERSION_PATCH 0U

typedef uint64_t GbxMonotonicNanoseconds;
typedef uint64_t GbxDeadlineNanoseconds;

#define GBX_DEADLINE_IMMEDIATE ((GbxDeadlineNanoseconds)0ULL)
#define GBX_DEADLINE_INFINITE ((GbxDeadlineNanoseconds)0xFFFFFFFFFFFFFFFFULL)

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(sizeof(GbxAbiVersion) == 8);
static_assert(std::is_trivially_copyable_v<GbxAbiVersion>);
#endif
