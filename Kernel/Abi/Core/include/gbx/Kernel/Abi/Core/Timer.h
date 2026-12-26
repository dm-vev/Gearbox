/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   Timer.h
 *
 * Kernel timer flags (periodic, wake-from-sleep), coalescing slack policies,
 * arming parameters, and per-thread watchdog configuration.
 */

#pragma once

#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Clock.h"
#include "gbx/Kernel/Abi/Core/Status.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef uint32_t GbxTimerFlags;
#define GBX_TIMER_FLAG_NONE ((GbxTimerFlags)0U)
#define GBX_TIMER_FLAG_PERIODIC ((GbxTimerFlags)(1U << 0))
#define GBX_TIMER_FLAG_WAKE_FROM_SLEEP ((GbxTimerFlags)(1U << 1))  // Arms RTC wakeup in Light Sleep

typedef enum GbxTimerSlackPolicy : uint8_t {
  GBX_SLACK_EXACT = 0,     // Audio / radio protocol timing
  GBX_SLACK_LATE = 1,      // Coalesce up to +slack_ns to reduce CPU wakeups
  GBX_SLACK_CENTER = 2,    // Coalesce +/- slack_ns
} GbxTimerSlackPolicy;

typedef struct GbxTimerCreateOptions {
  uint32_t struct_size;
  GbxClockId clock_id;
  GbxTimerSlackPolicy slack_policy;
  uint16_t reserved;
  GbxTimerFlags flags;
} GbxTimerCreateOptions;

typedef struct GbxTimerArmParams {
  GbxDeadlineNanoseconds deadline_ns;
  uint64_t period_ns;  // Non-zero when GBX_TIMER_FLAG_PERIODIC is set
  uint64_t slack_ns;
} GbxTimerArmParams;

typedef struct GbxWatchdogConfig {
  uint32_t struct_size;
  uint32_t timeout_ms;
  uint8_t kill_on_timeout;  // 1 = trigger GBX_FAULT_WATCHDOG_TIMEOUT on expiry
  uint8_t reserved[3];
} GbxWatchdogConfig;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(std::is_trivially_copyable_v<GbxTimerCreateOptions>);
static_assert(std::is_trivially_copyable_v<GbxTimerArmParams>);
static_assert(std::is_trivially_copyable_v<GbxWatchdogConfig>);
#endif
