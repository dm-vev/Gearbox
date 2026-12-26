/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   Capabilities.h
 *
 * 64-bit capability mask (kernel mechanism bits [0..31] and opaque user
 * service bits [32..63]), scoped access rules, and process capability profile
 * enforced monotonically by World0 at Call Gate boundaries.
 */

#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// 64-bit capability mask enforced by World0 Kernel at Call Gate boundaries.
//   Bits [0..31]  : Pure Kernel mechanism capabilities.
//   Bits [32..63] : Opaque user-space service capability bits attenuated monotonically by Jobs
//                   and stamped unforgeably on IPC messages without Kernel knowing OS semantics.
typedef uint64_t GbxCapabilityMask;

#define GBX_CAP_NONE ((GbxCapabilityMask)0ULL)
#define GBX_CAP_VFS_READ ((GbxCapabilityMask)(1ULL << 0))
#define GBX_CAP_VFS_WRITE ((GbxCapabilityMask)(1ULL << 1))
#define GBX_CAP_VFS_MOUNT_PRIVATE ((GbxCapabilityMask)(1ULL << 2))
#define GBX_CAP_VFS_RESOURCE_MANAGER ((GbxCapabilityMask)(1ULL << 3))
#define GBX_CAP_FLASH_SYSTEM ((GbxCapabilityMask)(1ULL << 4))
#define GBX_CAP_IPC_ENDPOINT_BIND ((GbxCapabilityMask)(1ULL << 5))
#define GBX_CAP_IPC_ENDPOINT_CONNECT ((GbxCapabilityMask)(1ULL << 6))
#define GBX_CAP_PROCESS_SPAWN ((GbxCapabilityMask)(1ULL << 7))
#define GBX_CAP_PROCESS_INSPECT_ALL ((GbxCapabilityMask)(1ULL << 8))
#define GBX_CAP_PROCESS_DEBUG ((GbxCapabilityMask)(1ULL << 9))
#define GBX_CAP_JOB_MANAGE ((GbxCapabilityMask)(1ULL << 10))
#define GBX_CAP_MEMORY_MAP_EXECUTABLE ((GbxCapabilityMask)(1ULL << 11))
#define GBX_CAP_MEMORY_PIN_DMA ((GbxCapabilityMask)(1ULL << 12))
#define GBX_CAP_HARDWARE_INTERRUPT_BIND ((GbxCapabilityMask)(1ULL << 13))
#define GBX_CAP_HARDWARE_DEVICE_CONTROL ((GbxCapabilityMask)(1ULL << 14))
#define GBX_CAP_CLOCK_SET ((GbxCapabilityMask)(1ULL << 15))
#define GBX_CAP_SYSTEM_CONTROL ((GbxCapabilityMask)(1ULL << 16))

#define GBX_CAP_USER_SERVICE_SHIFT 32U
#define GBX_CAP_USER_SERVICE_BIT(index) ((GbxCapabilityMask)(1ULL << (GBX_CAP_USER_SERVICE_SHIFT + (index))))
#define GBX_CAP_USER_SERVICE_MASK ((GbxCapabilityMask)0xFFFFFFFF00000000ULL)

typedef enum GbxCapabilityScopeKind : uint8_t {
  GBX_SCOPE_NONE = 0,
  GBX_SCOPE_VFS_PATH_PREFIX = 1,    // Canonical VFS subtree prefix
  GBX_SCOPE_IPC_ENDPOINT_NAME = 2,  // Registered bootstrap/IPC endpoint prefix
  GBX_SCOPE_DEVICE_NODE = 3,        // Hardware device node path under /dev
  GBX_SCOPE_USER_DEFINED = 4,       // Opaque scope rule evaluated by user-space services
} GbxCapabilityScopeKind;

#define GBX_CAP_SCOPE_ACCESS_READ (1U << 0)
#define GBX_CAP_SCOPE_ACCESS_WRITE (1U << 1)
#define GBX_CAP_SCOPE_ACCESS_CONNECT (1U << 2)
#define GBX_CAP_SCOPE_ACCESS_BIND (1U << 3)

typedef struct GbxCapabilityRule {
  GbxCapabilityScopeKind kind;
  uint8_t access_flags;
  uint16_t pattern_length;
  char pattern[60];  // UTF-8 null-terminated prefix
} GbxCapabilityRule;

#define GBX_MAX_CAPABILITY_RULES 16U

typedef struct GbxCapabilityProfile {
  uint32_t struct_size;
  uint32_t rule_count;
  GbxCapabilityMask mask;
  GbxCapabilityRule rules[GBX_MAX_CAPABILITY_RULES];
} GbxCapabilityProfile;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(sizeof(GbxCapabilityRule) == 64);
static_assert(std::is_trivially_copyable_v<GbxCapabilityRule>);
static_assert(std::is_trivially_copyable_v<GbxCapabilityProfile>);
#endif
