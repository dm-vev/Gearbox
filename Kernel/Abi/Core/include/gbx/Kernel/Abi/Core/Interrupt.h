/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   Interrupt.h
 *
 * Hardware and virtual IRQ trigger modes, wake/auto-mask flags, and creation
 * options allowing authorized processes to bind IRQs into a WaitSet.
 */

#pragma once

#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/Status.h"

#ifdef __cplusplus
extern "C" {
#endif

// Allows authorized processes holding GBX_CAP_HARDWARE_INTERRUPT_BIND to bind a hardware IRQ line
// directly into a WaitSet without busy-polling.
typedef enum GbxInterruptTriggerMode : uint8_t {
  GBX_IRQ_TRIGGER_RISING_EDGE = 0,
  GBX_IRQ_TRIGGER_FALLING_EDGE = 1,
  GBX_IRQ_TRIGGER_BOTH_EDGES = 2,
  GBX_IRQ_TRIGGER_LEVEL_HIGH = 3,
  GBX_IRQ_TRIGGER_LEVEL_LOW = 4,
  GBX_IRQ_TRIGGER_VIRTUAL = 5,  // Software-triggered IRQ for Host Simulator & testing
} GbxInterruptTriggerMode;

typedef uint32_t GbxInterruptFlags;
#define GBX_IRQ_FLAG_NONE ((GbxInterruptFlags)0U)
#define GBX_IRQ_FLAG_WAKE_FROM_SLEEP ((GbxInterruptFlags)(1U << 0))
#define GBX_IRQ_FLAG_AUTO_MASK_UNTIL_ACK ((GbxInterruptFlags)(1U << 1))

typedef struct GbxInterruptCreateOptions {
  uint32_t struct_size;
  uint32_t hardware_irq_number;
  GbxInterruptTriggerMode trigger_mode;
  uint8_t reserved[3];
  GbxInterruptFlags flags;
} GbxInterruptCreateOptions;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(std::is_trivially_copyable_v<GbxInterruptCreateOptions>);
#endif
