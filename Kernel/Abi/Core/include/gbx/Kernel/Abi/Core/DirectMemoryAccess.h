/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   DirectMemoryAccess.h
 *
 * Physical scatter-gather DMA segment and pinning summary structures
 * returned by GBX_SYSCALL_MEMORY_OBJECT_PIN_DMA.
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Physical scatter-gather DMA pinning segment returned by GBX_SYSCALL_MEMORY_OBJECT_PIN_DMA.
typedef struct GbxPhysicalSegment {
  uintptr_t physical_address;
  size_t length_bytes;
} GbxPhysicalSegment;

#define GBX_MAX_DMA_SCATTER_SEGMENTS 16U

typedef struct GbxDmaPinInfo {
  uint32_t struct_size;
  uint32_t segment_count;
  GbxPhysicalSegment segments[GBX_MAX_DMA_SCATTER_SEGMENTS];
} GbxDmaPinInfo;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(std::is_trivially_copyable_v<GbxPhysicalSegment>);
static_assert(std::is_trivially_copyable_v<GbxDmaPinInfo>);
#endif
