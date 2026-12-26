/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   SystemControl.h
 *
 * System reboot modes (normal, recovery, OTA slot switch, power off), A/B
 * boot slot identifiers, and bootloader confirmation/rollback telemetry.
 */

#pragma once

#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Status.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum GbxRebootMode : uint8_t {
  GBX_REBOOT_NORMAL = 0,
  GBX_REBOOT_RECOVERY_MODE = 1,   // Boots autonomous Flash Recovery (no SD required)
  GBX_REBOOT_OTA_SWITCH_SLOT = 2, // Switches Bootloader A/B slot on next boot
  GBX_REBOOT_POWER_OFF = 3,       // Deep power down
} GbxRebootMode;

typedef enum GbxBootSlotId : uint8_t {
  GBX_BOOT_SLOT_A = 0,
  GBX_BOOT_SLOT_B = 1,
  GBX_BOOT_SLOT_RECOVERY = 2,
} GbxBootSlotId;

typedef struct GbxOtaStatus {
  uint32_t struct_size;
  GbxBootSlotId running_slot;
  GbxBootSlotId next_boot_slot;
  uint8_t pending_confirmation;  // 1 = must call confirm_boot_healthy() or auto-rollback triggers
  uint8_t failed_boot_count;
  uint8_t max_boot_retries;
  uint8_t reserved[3];
  uint32_t running_kernel_crc32;
  uint32_t standby_kernel_crc32;
} GbxOtaStatus;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(std::is_trivially_copyable_v<GbxOtaStatus>);
#endif
