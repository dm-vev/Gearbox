/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   DynamicLibrary.h
 *
 * Gearbox6 Dynamic Library (.gbdl) portable binary container v1: semantic
 * versioning, dependency descriptors, exported/imported symbol tables,
 * file header layout, and loaded library runtime metadata.
 */

#pragma once

#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Capabilities.h"
#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/Status.h"
#include "gbx/Kernel/Abi/MemoryManagement/MemoryTypes.h"

#ifdef __cplusplus
extern "C" {
#endif

// Gearbox6 Dynamic Library (.gbdl) portable binary container v1.
#define GBX_DYNAMIC_LIBRARY_MAGIC 0x4C444247U  // "GBDL"
#define GBX_DYNAMIC_LIBRARY_FORMAT_VERSION 1U
#define GBX_MAX_LIBRARY_DEPENDENCIES 16U

typedef struct GbxSemanticVersion {
  uint16_t major;
  uint16_t minor;
  uint16_t patch;
  uint16_t min_compatible_minor;
} GbxSemanticVersion;

typedef struct GbxLibraryDependency {
  char library_id[32];
  GbxSemanticVersion required_version;
  uint32_t flags;
} GbxLibraryDependency;

#define GBX_LIB_DEP_FLAG_OPTIONAL (1U << 0)

typedef enum GbxSymbolKind : uint8_t {
  GBX_SYMBOL_FUNCTION = 1,
  GBX_SYMBOL_DATA = 2,
  GBX_SYMBOL_VTABLE = 3,
} GbxSymbolKind;

typedef struct GbxExportedSymbol {
  uint64_t symbol_hash64;  // FNV-1a 64-bit hash for fast lookup
  uint32_t ordinal;        // Stable numeric ordinal
  uint32_t rva;
  uint32_t name_offset;
  GbxSymbolKind kind;
  uint8_t flags;
  uint16_t reserved;
} GbxExportedSymbol;

typedef struct GbxImportedSymbol {
  uint16_t dependency_index;  // 0xFFFF = Kernel SystemCallGate
  uint16_t flags;             // Bit 0: weak import
  uint32_t ordinal;           // 0 = bind by symbol_hash64
  uint64_t symbol_hash64;
  uint32_t got_slot_rva;
  uint32_t name_offset;
} GbxImportedSymbol;

typedef struct GbxDynamicLibraryHeader {
  uint32_t magic;
  uint16_t format_version;
  uint16_t target_elf_machine;  // Verified by Architecture::IBinaryRelocator
  GbxAbiVersion min_kernel_abi;
  GbxSemanticVersion library_version;
  char library_id[32];
  uint64_t content_hash64;
  GbxXipPlacement preferred_xip;
  uint8_t reserved0[3];
  GbxCapabilityMask max_capabilities;

  uint32_t code_file_offset;
  uint32_t code_size_bytes;
  uint32_t data_template_offset;
  uint32_t data_template_bytes;
  uint32_t bss_size_bytes;
  uint32_t got_offset_in_data;
  uint32_t got_entry_count;

  uint32_t dependencies_offset;
  uint32_t dependency_count;
  uint32_t exports_offset;
  uint32_t export_count;
  uint32_t imports_offset;
  uint32_t import_count;
  uint32_t relocations_offset;
  uint32_t relocation_count;
  uint32_t string_table_offset;
  uint32_t string_table_bytes;

  uint32_t init_rva;
  uint32_t fini_rva;
  uint32_t header_crc32;
  uint32_t payload_crc32;
} GbxDynamicLibraryHeader;

typedef struct GbxLoadedLibraryInfo {
  uint32_t struct_size;
  GbxKernelObjectId object_id;
  GbxSemanticVersion library_version;
  uint64_t content_hash64;
  uintptr_t code_base_vaddr;
  uintptr_t data_base_vaddr;
  uint32_t code_size_bytes;
  uint32_t private_data_bytes;
  uint32_t shared_process_refcount;
  GbxXipPlacement active_xip;
  uint8_t reserved[3];
  char library_id[32];
} GbxLoadedLibraryInfo;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(sizeof(GbxSemanticVersion) == 8);
static_assert(sizeof(GbxLibraryDependency) == 44);
static_assert(sizeof(GbxExportedSymbol) == 24);
static_assert(sizeof(GbxImportedSymbol) == 24);
static_assert(std::is_trivially_copyable_v<GbxDynamicLibraryHeader>);
static_assert(std::is_trivially_copyable_v<GbxLoadedLibraryInfo>);
#endif
