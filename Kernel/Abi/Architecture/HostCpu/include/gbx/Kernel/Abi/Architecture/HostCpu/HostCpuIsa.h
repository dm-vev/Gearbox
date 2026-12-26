/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   HostCpuIsa.h
 *
 * Host CPU ISA (x86_64 and AArch64) tags, normalized ELF relocation codes,
 * and compact 128-byte register minidump contract for the Linux Host Simulator.
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Host CPU ISA binary contract for Linux Host Simulator (x86_64 and AArch64 native builds).
#define GBX_ISA_TAG_HOST_X86_64 0x34363858U   // "X864"
#define GBX_ISA_TAG_HOST_AARCH64 0x34365241U  // "AR64"
#define GBX_SOC_TAG_HOST_POSIX 0x54534F48U    // "HOST"

#define GBX_ELF_MACHINE_X86_64 62U
#define GBX_ELF_MACHINE_AARCH64 183U

// Normalized ELF relocation codes supported by the Host Simulator binary relocator.
#define GBX_HOST_X86_64_RELOC_NONE 0U
#define GBX_HOST_X86_64_RELOC_64 1U
#define GBX_HOST_X86_64_RELOC_PC32 2U
#define GBX_HOST_X86_64_RELOC_GLOB_DAT 6U
#define GBX_HOST_X86_64_RELOC_JUMP_SLOT 7U
#define GBX_HOST_X86_64_RELOC_RELATIVE 8U
#define GBX_HOST_X86_64_RELOC_32 10U

#define GBX_HOST_AARCH64_RELOC_NONE 0U
#define GBX_HOST_AARCH64_RELOC_ABS64 257U
#define GBX_HOST_AARCH64_RELOC_ABS32 258U
#define GBX_HOST_AARCH64_RELOC_GLOB_DAT 1025U
#define GBX_HOST_AARCH64_RELOC_JUMP_SLOT 1026U
#define GBX_HOST_AARCH64_RELOC_RELATIVE 1027U

// Compact 128-byte Host CPU register dump fitting inside GbxCrashMinidump::arch_register_bytes.
typedef struct GbxHostCpuMinidumpRegisters {
  uint32_t struct_size;
  uint32_t isa_tag;
  uint64_t instruction_pointer;
  uint64_t stack_pointer;
  uint64_t frame_pointer;
  uint64_t thread_local_base;
  uint64_t fault_address;
  uint64_t status_flags;
  uint64_t general_purpose[9];
} GbxHostCpuMinidumpRegisters;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(sizeof(GbxHostCpuMinidumpRegisters) == 128);
static_assert(std::is_trivially_copyable_v<GbxHostCpuMinidumpRegisters>);
#endif
