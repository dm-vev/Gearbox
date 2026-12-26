/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   Pulse.h
 *
 * Fixed 16-byte non-blocking priority Pulse notification ABI, kernel-reserved
 * pulse code partitioning, queue telemetry, and inline builder helpers.
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/Status.h"
#include "gbx/Kernel/Abi/Core/WaitSet.h"

#ifdef __cplusplus
extern "C" {
#endif

// Sentinel priority value requesting that the kernel substitute the sending thread's
// current effective_priority() (including any active Priority Inheritance boost).
#define GBX_PULSE_PRIORITY_INHERIT_CALLER ((uint8_t)0xFFU)

// Sentinel sender_id stamped by World0 when a pulse originates from an ISR, timer, or kernel hook.
#define GBX_PULSE_SENDER_KERNEL ((GbxProcessId)0U)

// Partitioning of the 16-bit GbxPulse::code space:
//   0x0000         : Invalid / empty pulse slot
//   0x0001..0x7FFF : User-space protocol pulse codes
//   0x8000..0xFFFF : Kernel-reserved system pulse codes (unforgeable from World1)
#define GBX_PULSE_CODE_NONE ((uint16_t)0x0000U)
#define GBX_PULSE_CODE_USER_MIN ((uint16_t)0x0001U)
#define GBX_PULSE_CODE_USER_MAX ((uint16_t)0x7FFFU)
#define GBX_PULSE_CODE_KERNEL_BASE ((uint16_t)0x8000U)

// Kernel-generated pulse codes delivered to SynchronousEndpoints, Ports, and WaitSets.
typedef enum GbxSystemPulseCode : uint16_t {
  GBX_PULSE_CODE_CLIENT_UNBLOCK = 0x8001U,
  GBX_PULSE_CODE_PEER_DISCONNECT = 0x8002U,
  GBX_PULSE_CODE_PROCESS_DEATH = 0x8003U,
  GBX_PULSE_CODE_TIMER_EXPIRED = 0x8004U,
  GBX_PULSE_CODE_INTERRUPT_EVENT = 0x8005U,
  GBX_PULSE_CODE_MEMORY_PRESSURE = 0x8006U,
  GBX_PULSE_CODE_SYSTEM_SLEEP_TRANSITION = 0x8007U,
} GbxSystemPulseCode;

typedef uint8_t GbxPulseFlags;
#define GBX_PULSE_FLAG_NONE ((GbxPulseFlags)0U)
#define GBX_PULSE_FLAG_FROM_KERNEL ((GbxPulseFlags)(1U << 0))
#define GBX_PULSE_FLAG_FROM_INTERRUPT ((GbxPulseFlags)(1U << 1))
#define GBX_PULSE_FLAG_COALESCE_BY_CODE ((GbxPulseFlags)(1U << 2))
#define GBX_PULSE_FLAG_WAKE_FROM_LIGHT_SLEEP ((GbxPulseFlags)(1U << 3))

// Fixed 16-byte non-blocking priority notification packet.
typedef struct GbxPulse {
  uint8_t priority;       // Dequeue & scheduling boost priority (0..31, or GBX_PULSE_PRIORITY_INHERIT_CALLER)
  GbxPulseFlags flags;    // Origin and coalescing flags (FROM_KERNEL/FROM_INTERRUPT stamped by World0)
  uint16_t code;          // 0x0001..0x7FFF user codes; 0x8000..0xFFFF GbxSystemPulseCode
  GbxProcessId sender_id; // Stamped by World0: 0 for Kernel/ISR, or sending process GbxProcessId
  uint64_t value64;       // 64-bit opaque payload (GbxReplyToken, cookie, or sequence)
} GbxPulse;

typedef struct GbxPulseQueueStats {
  uint32_t struct_size;
  uint32_t capacity_pulses;
  uint32_t queued_pulses;
  uint32_t peak_queued_pulses;
  uint64_t total_enqueued_pulses;
  uint64_t total_dequeued_pulses;
  uint64_t coalesced_pulses;
  uint64_t dropped_overflow_pulses;
} GbxPulseQueueStats;

static inline uint8_t gbx_pulse_is_kernel_code(uint16_t pulse_code) {
  return (pulse_code >= GBX_PULSE_CODE_KERNEL_BASE) ? 1U : 0U;
}

static inline GbxPulse gbx_pulse_make_user(uint8_t priority, uint16_t code, uint64_t value64,
                                           GbxPulseFlags flags) {
  GbxPulse pulse;
  pulse.priority = priority;
  pulse.flags = (GbxPulseFlags)(flags & (GbxPulseFlags)(~(GBX_PULSE_FLAG_FROM_KERNEL |
                                                          GBX_PULSE_FLAG_FROM_INTERRUPT)));
  pulse.code = code;
  pulse.sender_id = GBX_PULSE_SENDER_KERNEL;
  pulse.value64 = value64;
  return pulse;
}

static inline GbxPulse gbx_pulse_make_kernel(uint8_t priority, uint16_t system_code,
                                             uint64_t value64, uint8_t from_interrupt) {
  GbxPulse pulse;
  pulse.priority = priority;
  pulse.flags = (GbxPulseFlags)(GBX_PULSE_FLAG_FROM_KERNEL |
                                (from_interrupt != 0U ? GBX_PULSE_FLAG_FROM_INTERRUPT : 0U));
  pulse.code = system_code;
  pulse.sender_id = GBX_PULSE_SENDER_KERNEL;
  pulse.value64 = value64;
  return pulse;
}

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(sizeof(GbxPulse) == 16);
static_assert(offsetof(GbxPulse, priority) == 0);
static_assert(offsetof(GbxPulse, flags) == 1);
static_assert(offsetof(GbxPulse, code) == 2);
static_assert(offsetof(GbxPulse, sender_id) == 4);
static_assert(offsetof(GbxPulse, value64) == 8);
static_assert(sizeof(GbxPulseQueueStats) == 48);
static_assert(std::is_trivially_copyable_v<GbxPulse>);
static_assert(std::is_trivially_copyable_v<GbxPulseQueueStats>);
#endif
