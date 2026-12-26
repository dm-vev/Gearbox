/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   Semaphore.h
 *
 * WaitSet-multiplexable kernel counting semaphore creation options with
 * bounded initial and maximum counts.
 */

#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// WaitSet-multiplexable kernel counting semaphore options.
typedef struct GbxSemaphoreCreateOptions {
  uint32_t struct_size;
  uint32_t initial_count;
  uint32_t maximum_count;
  uint32_t flags;
} GbxSemaphoreCreateOptions;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(std::is_trivially_copyable_v<GbxSemaphoreCreateOptions>);
#endif
