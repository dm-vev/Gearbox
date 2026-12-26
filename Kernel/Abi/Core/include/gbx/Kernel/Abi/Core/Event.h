/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   Event.h
 *
 * WaitSet-multiplexable kernel event flags (manual/auto reset, initial
 * signaled state) and linked event-pair handle descriptors.
 */

#pragma once

#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/WaitSet.h"

#ifdef __cplusplus
extern "C" {
#endif

// WaitSet-multiplexable kernel event and linked event-pair synchronization objects.
typedef uint32_t GbxEventFlags;
#define GBX_EVENT_MANUAL_RESET ((GbxEventFlags)0U)
#define GBX_EVENT_AUTO_RESET ((GbxEventFlags)(1U << 0))
#define GBX_EVENT_INITIAL_SIGNALED ((GbxEventFlags)(1U << 1))

typedef struct GbxEventPairHandles {
  GbxHandle first_peer;
  GbxHandle second_peer;
} GbxEventPairHandles;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(sizeof(GbxEventPairHandles) == 8);
static_assert(std::is_trivially_copyable_v<GbxEventPairHandles>);
#endif
