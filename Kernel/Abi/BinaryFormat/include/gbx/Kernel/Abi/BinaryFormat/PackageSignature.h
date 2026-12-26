/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   PackageSignature.h
 *
 * Optional cryptographic trust tier, Ed25519 signature block, and compact
 * on-device debug symbol table entry formats for .gbx and .gbdl binaries.
 */

#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Optional cryptographic trust & on-device backtrace symbolization sections for .gbx / .gbdl.
typedef enum GbxTrustTier : uint8_t {
  GBX_TRUST_UNSIGNED_USER_IMAGE = 0,  // Restricted capability ceiling (no flash/system/interrupt bits)
  GBX_TRUST_DEVICE_OWNER_SIGNED = 1,
  GBX_TRUST_SYSTEM_SIGNED = 2,        // Platform-signed privileged daemons and system binaries
} GbxTrustTier;

typedef struct GbxPackageSignatureBlock {
  uint32_t magic;  // "SIG1" = 0x31474953U
  GbxTrustTier trust_tier;
  uint8_t algorithm;  // 1 = Ed25519
  uint16_t key_id;
  uint8_t sha256_digest[32];
  uint8_t signature[64];
} GbxPackageSignatureBlock;

// Compact on-device debug symbol entry enabling readable stack traces in CrashMinidump
// without needing a PC debugger.
typedef struct GbxDebugSymbolEntry {
  uint32_t rva_start;
  uint32_t code_length;
  uint32_t name_offset;  // Offset into binary's string table
  uint32_t flags;
} GbxDebugSymbolEntry;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(sizeof(GbxPackageSignatureBlock) == 104);
static_assert(sizeof(GbxDebugSymbolEntry) == 16);
static_assert(std::is_trivially_copyable_v<GbxPackageSignatureBlock>);
static_assert(std::is_trivially_copyable_v<GbxDebugSymbolEntry>);
#endif
