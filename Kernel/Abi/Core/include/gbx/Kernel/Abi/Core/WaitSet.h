/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   WaitSet.h
 *
 * Unified readiness signal mask, wait registration flags, WaitItem input
 * descriptor, and WaitEvent output record for heterogeneous multiplexing.
 */

#pragma once

#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/Status.h"

#ifdef __cplusplus
extern "C" {
#endif

// Unified readiness signal bits observed via WaitSet across heterogeneous kernel objects
// (Channels, Ports, OpenFiles, Sockets, Timers, Processes, MemoryPressure, InputQueue).
typedef uint32_t GbxSignalMask;

#define GBX_SIGNAL_NONE ((GbxSignalMask)0U)
#define GBX_SIGNAL_READABLE ((GbxSignalMask)(1U << 0))
#define GBX_SIGNAL_WRITABLE ((GbxSignalMask)(1U << 1))
#define GBX_SIGNAL_PEER_CLOSED ((GbxSignalMask)(1U << 2))
#define GBX_SIGNAL_ERROR ((GbxSignalMask)(1U << 3))
#define GBX_SIGNAL_EXPIRED ((GbxSignalMask)(1U << 4))
#define GBX_SIGNAL_TERMINATED ((GbxSignalMask)(1U << 5))
#define GBX_SIGNAL_SUSPEND_REQUESTED ((GbxSignalMask)(1U << 6))
#define GBX_SIGNAL_MEMORY_PRESSURE_LOW ((GbxSignalMask)(1U << 7))
#define GBX_SIGNAL_MEMORY_PRESSURE_CRITICAL ((GbxSignalMask)(1U << 8))
#define GBX_SIGNAL_FRAME_COMPLETE ((GbxSignalMask)(1U << 9))
#define GBX_SIGNAL_RADIO_PACKET_READY ((GbxSignalMask)(1U << 10))
#define GBX_SIGNAL_USER_0 ((GbxSignalMask)(1U << 24))
#define GBX_SIGNAL_USER_1 ((GbxSignalMask)(1U << 25))
#define GBX_SIGNAL_USER_2 ((GbxSignalMask)(1U << 26))
#define GBX_SIGNAL_USER_3 ((GbxSignalMask)(1U << 27))

typedef uint32_t GbxWaitFlags;
#define GBX_WAIT_FLAG_NONE ((GbxWaitFlags)0U)
#define GBX_WAIT_FLAG_ONESHOT ((GbxWaitFlags)(1U << 0))
#define GBX_WAIT_FLAG_EDGE_TRIGGERED ((GbxWaitFlags)(1U << 1))

typedef struct GbxWaitItem {
  GbxHandle handle;
  GbxSignalMask watched_signals;
  GbxWaitFlags flags;
  uint32_t reserved;
  uint64_t user_key;  // Coroutine handle or dispatcher tag echoed back in GbxWaitEvent
} GbxWaitItem;

typedef struct GbxWaitEvent {
  GbxHandle handle;
  GbxSignalMask observed_signals;
  GbxObjectType object_type;
  uint16_t pulse_code;  // Non-zero when triggered by a QNX-style non-blocking Pulse
  uint32_t pulse_value;
  uint64_t user_key;
  GbxMonotonicNanoseconds timestamp_ns;
} GbxWaitEvent;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(sizeof(GbxWaitItem) == 24);
static_assert(sizeof(GbxWaitEvent) == 32);
static_assert(std::is_trivially_copyable_v<GbxWaitItem>);
static_assert(std::is_trivially_copyable_v<GbxWaitEvent>);
#endif
