/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   Esp32S3SoC.h
 *
 * Espressif ESP32-S3 SoC silicon constants, External Memory MMU geometry,
 * canonical 16 MB Flash partition offsets, GDMA/PMS limits, interrupt matrix
 * source IDs, RTC wakeup masks, and compact crash minidump register records.
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "gbx/Kernel/Abi/Architecture/Xtensa/XtensaIsa.h"

#ifdef __cplusplus
extern "C" {
#endif

// Espressif ESP32-S3 SoC (Architecture Realization) silicon constants and binary dump contracts.
// Captures SoC-level blocks around the dual Xtensa LX7 cores: 64 KB External Memory MMU,
// World0/World1 PMS Controller, GDMA channels, Interrupt Matrix, and RTC Power/Wakeup domains.
#define GBX_SOC_TAG_ESPRESSIF_ESP32S3 0x33533233U  // "32S3"
#define GBX_ESP32S3_CPU_CORE_COUNT 2U
#define GBX_ESP32S3_DEFAULT_CPU_HZ 240000000U
#define GBX_ESP32S3_LOW_POWER_CPU_HZ 80000000U

// Cache & External Memory MMU geometry (512 entries * 64 KB = 32 MB virtual window).
#define GBX_ESP32S3_ICACHE_LINE_BYTES 32U
#define GBX_ESP32S3_DCACHE_LINE_BYTES 32U
#define GBX_ESP32S3_MMU_PAGE_SIZE_BYTES 65536U
#define GBX_ESP32S3_MMU_TABLE_ENTRY_COUNT 512U
#define GBX_ESP32S3_IROM_HARDWARE_WINDOW_BASE 0x42000000U
#define GBX_ESP32S3_DROM_HARDWARE_WINDOW_BASE 0x3C000000U
#define GBX_ESP32S3_IROM_VIRTUAL_BASE 0x42400000U
#define GBX_ESP32S3_IROM_VIRTUAL_SIZE_BYTES 0x01C00000U
#define GBX_ESP32S3_DROM_VIRTUAL_BASE 0x3C400000U
#define GBX_ESP32S3_DROM_VIRTUAL_SIZE_BYTES 0x01C00000U

// Internal SRAM & RTC memory ranges (World0 kernel exclusive unless granted via PMS).
#define GBX_ESP32S3_INTERNAL_IRAM_BASE 0x40370000U
#define GBX_ESP32S3_INTERNAL_IRAM_LIMIT 0x403E0000U
#define GBX_ESP32S3_INTERNAL_DRAM_BASE 0x3FC88000U
#define GBX_ESP32S3_INTERNAL_DRAM_LIMIT 0x3FCF0000U
#define GBX_ESP32S3_RTC_FAST_MEM_BYTES 8192U
#define GBX_ESP32S3_RTC_SLOW_MEM_BYTES 8192U

// 16 MB Internal SPI Flash canonical partition offsets (see ARCHITECTURE.md section 3.2).
#define GBX_ESP32S3_FLASH_TOTAL_BYTES (16U * 1024U * 1024U)
#define GBX_ESP32S3_FLASH_BOOTLOADER_OFFSET 0x000000U
#define GBX_ESP32S3_FLASH_BOOTLOADER_BYTES 0x010000U
#define GBX_ESP32S3_FLASH_BOOT_META_OFFSET 0x010000U
#define GBX_ESP32S3_FLASH_BOOT_META_BYTES 0x010000U
#define GBX_ESP32S3_FLASH_KERNEL_SLOT_A_OFFSET 0x020000U
#define GBX_ESP32S3_FLASH_KERNEL_SLOT_A_BYTES 0x200000U
#define GBX_ESP32S3_FLASH_KERNEL_SLOT_B_OFFSET 0x220000U
#define GBX_ESP32S3_FLASH_KERNEL_SLOT_B_BYTES 0x200000U
#define GBX_ESP32S3_FLASH_RECOVERY_OFFSET 0x420000U
#define GBX_ESP32S3_FLASH_RECOVERY_BYTES 0x100000U
#define GBX_ESP32S3_FLASH_LITTLEFS_OFFSET 0x520000U
#define GBX_ESP32S3_FLASH_LITTLEFS_BYTES 0x200000U
#define GBX_ESP32S3_FLASH_XIP_CACHE_OFFSET 0x720000U
#define GBX_ESP32S3_FLASH_XIP_CACHE_BYTES 0x8E0000U

// External Memory MMU table entry bits.
#define GBX_ESP32S3_MMU_PAGE_NUMBER_MASK 0x3FFFU
#define GBX_ESP32S3_MMU_ENTRY_VALID_BIT (1U << 14)
#define GBX_ESP32S3_MMU_TARGET_PSRAM_BIT (1U << 15)
#define GBX_ESP32S3_MMU_SENSITIVE_BIT (1U << 16)

// GDMA & World0/World1 Permission Management System (PMS) limits.
#define GBX_ESP32S3_GDMA_CHANNEL_COUNT 5U
#define GBX_ESP32S3_GDMA_MAX_DESCRIPTOR_BYTES 4092U
#define GBX_ESP32S3_GDMA_PSRAM_ALIGNMENT_BYTES 16U
#define GBX_ESP32S3_PMS_WORLD1_REGION_COUNT 8U
#define GBX_ESP32S3_WORLD_CONTROLLER_ENTRY_COUNT 14U

// ESP32-S3 Interrupt Matrix peripheral source IDs used by World0 kernel & drivers.
#define GBX_ESP32S3_INTR_SOURCE_WIFI_MAC 0U
#define GBX_ESP32S3_INTR_SOURCE_GPIO_PRO 16U
#define GBX_ESP32S3_INTR_SOURCE_SPI2_GP 29U
#define GBX_ESP32S3_INTR_SOURCE_SPI3_GP 30U
#define GBX_ESP32S3_INTR_SOURCE_I2S0 32U
#define GBX_ESP32S3_INTR_SOURCE_I2S1 33U
#define GBX_ESP32S3_INTR_SOURCE_UART0 34U
#define GBX_ESP32S3_INTR_SOURCE_UART1 35U
#define GBX_ESP32S3_INTR_SOURCE_UART2 36U
#define GBX_ESP32S3_INTR_SOURCE_I2C_EXT0 47U
#define GBX_ESP32S3_INTR_SOURCE_I2C_EXT1 48U
#define GBX_ESP32S3_INTR_SOURCE_RTC_CORE 51U
#define GBX_ESP32S3_INTR_SOURCE_SYSTIMER_TARGET0 57U
#define GBX_ESP32S3_INTR_SOURCE_SYSTIMER_TARGET1 58U
#define GBX_ESP32S3_INTR_SOURCE_GDMA_IN_CH0 66U
#define GBX_ESP32S3_INTR_SOURCE_GDMA_OUT_CH0 71U
#define GBX_ESP32S3_INTR_SOURCE_FROM_CPU0 79U
#define GBX_ESP32S3_INTR_SOURCE_FROM_CPU1 80U
#define GBX_ESP32S3_INTR_SOURCE_USB_OTG 96U

// RTC Light/Deep Sleep wakeup cause bitmask (RTC_CNTL_WAKEUP_STATE_REG).
#define GBX_ESP32S3_RTC_WAKE_EXT0 (1U << 0)
#define GBX_ESP32S3_RTC_WAKE_EXT1 (1U << 1)
#define GBX_ESP32S3_RTC_WAKE_GPIO (1U << 2)
#define GBX_ESP32S3_RTC_WAKE_TIMER (1U << 3)
#define GBX_ESP32S3_RTC_WAKE_WIFI (1U << 5)
#define GBX_ESP32S3_RTC_WAKE_UART0 (1U << 6)
#define GBX_ESP32S3_RTC_WAKE_UART1 (1U << 7)
#define GBX_ESP32S3_RTC_WAKE_TOUCHPAD (1U << 8)
#define GBX_ESP32S3_RTC_WAKE_ULP (1U << 9)
#define GBX_ESP32S3_RTC_WAKE_USB (1U << 14)

// World Controller / PMS violation snapshot captured when unprivileged World1 faults.
typedef struct GbxEsp32S3PmsFaultRecord {
  uint32_t struct_size;
  uint32_t violation_address;
  uint32_t pms_status_register;
  uint32_t cache_mmu_fault_status;
  uint8_t core_id;
  uint8_t active_world;
  uint8_t attempted_access_mask;
  uint8_t reserved;
} GbxEsp32S3PmsFaultRecord;

// Compact 128-byte ESP32-S3 register + PMS/MMU crash payload fitting directly inside
// GbxCrashMinidump::arch_register_bytes (GBX_CRASH_MAX_ARCH_REGISTER_BYTES == 128).
typedef struct GbxEsp32S3MinidumpRegisters {
  GbxXtensaIsaRegisters isa;          // 96 bytes
  uint32_t windowbase;                // 4 bytes
  uint32_t windowstart;               // 4 bytes
  uint32_t pms_violation_address;     // 4 bytes
  uint32_t pms_violation_status;      // 4 bytes
  uint32_t cache_mmu_fault_status;    // 4 bytes
  uint32_t threadptr_tls;             // 4 bytes
  uint32_t active_world_and_core;     // 4 bytes (bit 0..7 core, bit 8..15 world)
  uint32_t soc_reset_reason;          // 4 bytes
} GbxEsp32S3MinidumpRegisters;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(sizeof(GbxEsp32S3PmsFaultRecord) == 20);
static_assert(sizeof(GbxEsp32S3MinidumpRegisters) == 128);
static_assert(std::is_trivially_copyable_v<GbxEsp32S3PmsFaultRecord>);
static_assert(std::is_trivially_copyable_v<GbxEsp32S3MinidumpRegisters>);
#endif
