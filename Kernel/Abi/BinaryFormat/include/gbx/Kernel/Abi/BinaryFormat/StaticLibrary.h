/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   StaticLibrary.h
 *
 * Gearbox6 Static Library (.gbsl) archive format v1: build-flag fingerprint,
 * member descriptors, hashed symbol index, and archive header layout.
 */

#pragma once

#include <stdint.h>

#include "gbx/Kernel/Abi/BinaryFormat/DynamicLibrary.h"
#include "gbx/Kernel/Abi/Core/Status.h"

#ifdef __cplusplus
extern "C" {
#endif

// Gearbox6 Static Library (.gbsl) archive format v1 (replaces legacy Unix `ar` `.a`).
#define GBX_STATIC_LIBRARY_MAGIC 0x4C534247U  // "GBSL"
#define GBX_STATIC_LIBRARY_FORMAT_VERSION 1U

typedef uint32_t GbxBuildFlagsFingerprint;
#define GBX_BUILD_FLAG_CXX20 (1U << 0)
#define GBX_BUILD_FLAG_NO_EXCEPTIONS (1U << 1)
#define GBX_BUILD_FLAG_NO_RTTI (1U << 2)
#define GBX_BUILD_FLAG_PIC_XIP (1U << 3)
#define GBX_BUILD_FLAG_LONG_CALLS (1U << 4)
#define GBX_BUILD_FLAG_SANITIZERS (1U << 5)

typedef struct GbxStaticLibraryMember {
  char object_name[48];
  uint32_t data_offset;
  uint32_t data_size_bytes;
  uint32_t object_crc32;
  uint32_t flags;
} GbxStaticLibraryMember;

typedef struct GbxStaticSymbolIndexEntry {
  uint64_t symbol_hash64;
  uint32_t member_index;
  uint32_t name_offset;
} GbxStaticSymbolIndexEntry;

typedef struct GbxStaticLibraryHeader {
  uint32_t magic;
  uint16_t format_version;
  uint16_t target_elf_machine;
  GbxBuildFlagsFingerprint build_flags;
  GbxAbiVersion target_kernel_abi;
  GbxSemanticVersion library_version;
  char library_id[32];

  uint32_t members_offset;
  uint32_t member_count;
  uint32_t symbol_index_offset;
  uint32_t symbol_count;
  uint32_t dynamic_deps_offset;
  uint32_t dynamic_dep_count;
  uint32_t string_table_offset;
  uint32_t string_table_bytes;

  uint32_t header_crc32;
  uint32_t archive_crc32;
} GbxStaticLibraryHeader;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(sizeof(GbxStaticLibraryMember) == 64);
static_assert(sizeof(GbxStaticSymbolIndexEntry) == 16);
static_assert(std::is_trivially_copyable_v<GbxStaticLibraryHeader>);
#endif
