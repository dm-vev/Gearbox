/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   Checkpoint.h
 *
 * Deterministic suspend-to-storage checkpoint container (.chk) format:
 * section kinds, integrity-checked header, and resume validation result.
 */

#pragma once

#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/Status.h"

#ifdef __cplusplus
extern "C" {
#endif

// Deterministic suspend-to-SD checkpoint container (/sd/sys/state/<app_id>.chk)
// triggered automatically under PSRAM OOM pressure or user task switch.
#define GBX_CHECKPOINT_MAGIC 0x504B4843U  // "CHKP"
#define GBX_CHECKPOINT_VERSION 1U
#define GBX_CHECKPOINT_DIRECTORY_PATH "/sd/sys/state"
#define GBX_CHECKPOINT_FILE_EXTENSION ".chk"
#define GBX_CHECKPOINT_MAX_SECTIONS 16U
#define GBX_CHECKPOINT_MAX_TOTAL_PAYLOAD_BYTES (2U * 1024U * 1024U)

typedef enum GbxCheckpointSectionKind : uint16_t {
  GBX_CHKP_SEC_APP_STATE = 1,       // App-serialized domain state (cursor, draft, scroll)
  GBX_CHKP_SEC_UI_NAVIGATION = 2,   // UI navigation stack snapshot
  GBX_CHKP_SEC_OPEN_HANDLES = 3,    // Re-openable VFS paths / service subscriptions
  GBX_CHKP_SEC_COROUTINE_STATE = 4, // Serialized stackless actor/coroutine state machines
  GBX_CHKP_SEC_TIMER_STATE = 5,     // Relative deadlines of suspended app timers
  GBX_CHKP_SEC_MEMORY_SUMMARY = 6,  // Arena quota & diagnostic watermark snapshot
  GBX_CHKP_SEC_CUSTOM = 100,
} GbxCheckpointSectionKind;

typedef struct GbxCheckpointHeader {
  uint32_t magic;
  uint16_t version;
  uint16_t section_count;
  GbxAbiVersion kernel_abi;
  uint64_t package_content_hash64;  // Refuses resume if .gbx binary changed on SD
  GbxMonotonicNanoseconds saved_at_ns;
  uint32_t total_payload_bytes;
  uint32_t payload_crc32;
  char app_id[32];
} GbxCheckpointHeader;

typedef struct GbxCheckpointSectionHeader {
  GbxCheckpointSectionKind kind;
  uint16_t flags;
  uint32_t offset_bytes;
  uint32_t length_bytes;
  uint32_t crc32;
} GbxCheckpointSectionHeader;

typedef struct GbxCheckpointValidationResult {
  uint32_t struct_size;
  GbxStatus validation_status;
  uint64_t saved_package_hash64;
  GbxMonotonicNanoseconds saved_at_ns;
  uint32_t total_payload_bytes;
  uint16_t section_count;
  uint8_t abi_compatible;
  uint8_t integrity_verified;
} GbxCheckpointValidationResult;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(std::is_trivially_copyable_v<GbxCheckpointHeader>);
static_assert(sizeof(GbxCheckpointSectionHeader) == 16);
static_assert(std::is_trivially_copyable_v<GbxCheckpointSectionHeader>);
static_assert(std::is_trivially_copyable_v<GbxCheckpointValidationResult>);
#endif
