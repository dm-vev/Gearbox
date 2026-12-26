/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   ExecutableImage.h
 *
 * Gearbox6 Executable Image (.gbx) portable binary container v1: kernel-level
 * execution, memory quota, XIP placement, and capability policy manifest
 * plus the World1 entrypoint function signature.
 */

#pragma once

#include <stdint.h>

#include "gbx/Kernel/Abi/BinaryFormat/DynamicLibrary.h"
#include "gbx/Kernel/Abi/Core/Capabilities.h"
#include "gbx/Kernel/Abi/Core/Status.h"
#include "gbx/Kernel/Abi/Core/SystemCallGate.h"
#include "gbx/Kernel/Abi/MemoryManagement/MemoryTypes.h"

#ifdef __cplusplus
extern "C" {
#endif

// Gearbox6 Executable Image (.gbx) portable binary container v1.
// Contains only kernel-level execution, memory, and capability policy metadata.
// User-space UI labels, icons, shortcuts, and intents live in user-space package metadata.
#define GBX_PACKAGE_MAGIC 0x36584247U  // "GBX6"
#define GBX_PACKAGE_FORMAT_VERSION 1U

typedef struct GbxExecutableImageManifest {
  uint32_t struct_size;
  char image_identifier[32];
  uint8_t is_privileged_daemon;
  uint8_t supports_checkpoint;
  GbxXipPlacement preferred_xip;
  uint8_t default_priority;
  uint32_t user_heap_quota_bytes;
  uint32_t main_stack_bytes;
  uint32_t flags;
  GbxCapabilityProfile capabilities;
} GbxExecutableImageManifest;

typedef struct GbxPackageHeader {
  uint32_t magic;
  uint16_t format_version;
  uint16_t target_elf_machine;  // Verified by Architecture::IBinaryRelocator
  GbxAbiVersion min_kernel_abi;
  uint64_t content_hash64;
  uint32_t elf_offset;
  uint32_t elf_size;
  uint32_t dependencies_offset;
  uint32_t dependency_count;
  uint32_t imports_offset;
  uint32_t import_count;
  uint32_t header_crc32;
  uint32_t payload_crc32;
  GbxExecutableImageManifest manifest;
} GbxPackageHeader;

typedef int32_t (*GbxExecutableEntryFn)(const GbxSystemCallTableV1* system_calls,
                                        GbxProcessId process_id,
                                        GbxHandle bootstrap_channel);

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(std::is_trivially_copyable_v<GbxExecutableImageManifest>);
static_assert(std::is_trivially_copyable_v<GbxPackageHeader>);
#endif
