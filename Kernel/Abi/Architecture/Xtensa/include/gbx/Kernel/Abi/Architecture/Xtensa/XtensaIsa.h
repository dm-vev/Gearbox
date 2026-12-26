/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   XtensaIsa.h
 *
 * Pure Xtensa ISA binary contract definitions: ELF32 relocations, PS bits,
 * EXCCAUSE/DEBUGCAUSE codes, register snapshots, FPU/PIE SIMD state, and
 * hardware debug unit layout (independent of any specific SoC).
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Pure Xtensa Instruction Set Architecture (ISA) binary contract definitions.
// Independent of any specific SoC (reusable across ESP32 LX6, ESP32-S2 LX7, ESP32-S3 dual LX7).
#define GBX_ISA_TAG_XTENSA 0x41535458U  // "XTSA"
#define GBX_ELF_MACHINE_XTENSA 94U

// Xtensa ELF32 relocation codes (System V Xtensa ABI).
#define GBX_XTENSA_RELOC_NONE 0U
#define GBX_XTENSA_RELOC_32 1U
#define GBX_XTENSA_RELOC_RTLD 2U
#define GBX_XTENSA_RELOC_GLOB_DAT 3U
#define GBX_XTENSA_RELOC_JMP_SLOT 4U
#define GBX_XTENSA_RELOC_RELATIVE 5U
#define GBX_XTENSA_RELOC_PLT 6U
#define GBX_XTENSA_RELOC_OP0 8U
#define GBX_XTENSA_RELOC_OP1 9U
#define GBX_XTENSA_RELOC_OP2 10U
#define GBX_XTENSA_RELOC_ASM_EXPAND 11U
#define GBX_XTENSA_RELOC_ASM_SIMPLIFY 12U
#define GBX_XTENSA_RELOC_32_PCREL 14U
#define GBX_XTENSA_RELOC_DIFF8 17U
#define GBX_XTENSA_RELOC_DIFF16 18U
#define GBX_XTENSA_RELOC_DIFF32 19U
#define GBX_XTENSA_RELOC_SLOT0_OP 20U
#define GBX_XTENSA_RELOC_TLS_DTPOFF 53U
#define GBX_XTENSA_RELOC_TLS_TPOFF 54U

// Xtensa Processor State (PS) architectural bitfields.
#define GBX_XTENSA_PS_INTLEVEL_MASK 0x0000000FU
#define GBX_XTENSA_PS_EXCM_BIT (1U << 4)
#define GBX_XTENSA_PS_UM_BIT (1U << 5)
#define GBX_XTENSA_PS_RING_SHIFT 6U
#define GBX_XTENSA_PS_RING_MASK (0x3U << 6)
#define GBX_XTENSA_PS_OWB_SHIFT 8U
#define GBX_XTENSA_PS_OWB_MASK (0xFU << 8)
#define GBX_XTENSA_PS_CALLINC_SHIFT 16U
#define GBX_XTENSA_PS_CALLINC_MASK (0x3U << 16)
#define GBX_XTENSA_PS_WOE_BIT (1U << 18)

// Xtensa EXCCAUSE architectural exception codes.
typedef enum GbxXtensaExceptionCause : uint32_t {
  GBX_XTENSA_EXCCAUSE_ILLEGAL_INSTRUCTION = 0U,
  GBX_XTENSA_EXCCAUSE_SYSCALL = 1U,
  GBX_XTENSA_EXCCAUSE_INSTRUCTION_FETCH_ERROR = 2U,
  GBX_XTENSA_EXCCAUSE_LOAD_STORE_ERROR = 3U,
  GBX_XTENSA_EXCCAUSE_LEVEL1_INTERRUPT = 4U,
  GBX_XTENSA_EXCCAUSE_ALLOCA_WINDOW_CHECK = 5U,
  GBX_XTENSA_EXCCAUSE_INTEGER_DIVIDE_BY_ZERO = 6U,
  GBX_XTENSA_EXCCAUSE_PRIVILEGED_INSTRUCTION = 8U,
  GBX_XTENSA_EXCCAUSE_LOAD_STORE_ALIGNMENT = 9U,
  GBX_XTENSA_EXCCAUSE_INSTR_PIF_DATA_ERROR = 12U,
  GBX_XTENSA_EXCCAUSE_LOAD_STORE_PIF_DATA_ERROR = 13U,
  GBX_XTENSA_EXCCAUSE_INSTR_PIF_ADDR_ERROR = 14U,
  GBX_XTENSA_EXCCAUSE_LOAD_STORE_PIF_ADDR_ERROR = 15U,
  GBX_XTENSA_EXCCAUSE_INST_TLB_MISS = 16U,
  GBX_XTENSA_EXCCAUSE_INST_FETCH_PROHIBITED = 20U,
  GBX_XTENSA_EXCCAUSE_LOAD_STORE_TLB_MISS = 24U,
  GBX_XTENSA_EXCCAUSE_LOAD_PROHIBITED = 28U,
  GBX_XTENSA_EXCCAUSE_STORE_PROHIBITED = 29U,
  GBX_XTENSA_EXCCAUSE_COPROCESSOR_0_DISABLED = 32U,
  GBX_XTENSA_EXCCAUSE_COPROCESSOR_1_DISABLED = 33U,
  GBX_XTENSA_EXCCAUSE_COPROCESSOR_2_DISABLED = 34U,
  GBX_XTENSA_EXCCAUSE_COPROCESSOR_3_DISABLED = 35U,
} GbxXtensaExceptionCause;

// Xtensa DEBUGCAUSE bit definitions for hardware breakpoints, watchpoints, and single-stepping.
#define GBX_XTENSA_DEBUGCAUSE_ICOUNT_BIT (1U << 0)
#define GBX_XTENSA_DEBUGCAUSE_IBREAK_BIT (1U << 1)
#define GBX_XTENSA_DEBUGCAUSE_DBREAK_BIT (1U << 2)
#define GBX_XTENSA_DEBUGCAUSE_BREAK_INSTR_BIT (1U << 3)
#define GBX_XTENSA_DEBUGCAUSE_BREAK_N_INSTR_BIT (1U << 4)
#define GBX_XTENSA_DEBUGCAUSE_DEBUG_INT_BIT (1U << 5)
#define GBX_XTENSA_DEBUGCAUSE_DBREAK_NUM_SHIFT 8U
#define GBX_XTENSA_DEBUGCAUSE_DBREAK_NUM_MASK (0xFU << 8)

// Hardware data watchpoint control bits in DBREAKCn.
#define GBX_XTENSA_DBREAKC_LOAD_BREAK_BIT (1U << 30)
#define GBX_XTENSA_DBREAKC_STORE_BREAK_BIT (1U << 31)

// Hardware breakpoint & watchpoint slot limits on Xtensa LX7.
#define GBX_XTENSA_MAX_IBREAK_SLOTS 2U
#define GBX_XTENSA_MAX_DBREAK_SLOTS 2U

// Architectural general-purpose & special register snapshot for Xtensa windowed core.
typedef struct GbxXtensaIsaRegisters {
  uint32_t pc;
  uint32_t ps;
  uint32_t sar;
  uint32_t lbeg;
  uint32_t lend;
  uint32_t lcount;
  uint32_t exccause;
  uint32_t excvaddr;
  uint32_t a[16];
} GbxXtensaIsaRegisters;

// Windowed register ABI base/extra stack spill area saved below/above SP across window overflows.
typedef struct GbxXtensaWindowSpillRecord {
  uint32_t base_save[4];   // a0..a3
  uint32_t extra_save[8];  // a4..a11 for Call8/Call12 frames
} GbxXtensaWindowSpillRecord;

// Lazy-switched IEEE-754 Single-Precision FPU (Coprocessor 0) register bank.
typedef struct GbxXtensaFpuState {
  uint32_t struct_size;
  uint32_t fcr;
  uint32_t fsr;
  uint32_t reserved;
  uint32_t f[16];
} GbxXtensaFpuState;

// Lazy-switched Xtensa LX7 128-bit Processor Instruction Extensions (PIE / Coprocessor 3) SIMD bank
// used by audio codecs, cryptography, and neural/DSP routines on ESP32-S3.
typedef struct GbxXtensaPieSimdState {
  uint32_t struct_size;
  uint32_t sar_byte;
  uint32_t accx_low;
  uint32_t accx_high;
  uint8_t ua_state[16];
  uint8_t q[8][16];  // Eight 128-bit vector registers Q0..Q7
} GbxXtensaPieSimdState;

// Hardware debug unit snapshot (2 instruction breakpoints + 2 data watchpoints + ICOUNT step).
typedef struct GbxXtensaDebugState {
  uint32_t struct_size;
  uint32_t debugcause;
  uint32_t ibreakenable;
  uint32_t icount;
  uint32_t icountlevel;
  uint32_t reserved;
  uint32_t ibreaka[GBX_XTENSA_MAX_IBREAK_SLOTS];
  uint32_t dbreaka[GBX_XTENSA_MAX_DBREAK_SLOTS];
  uint32_t dbreakc[GBX_XTENSA_MAX_DBREAK_SLOTS];
} GbxXtensaDebugState;

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(sizeof(GbxXtensaIsaRegisters) == 96);
static_assert(sizeof(GbxXtensaWindowSpillRecord) == 48);
static_assert(sizeof(GbxXtensaFpuState) == 80);
static_assert(sizeof(GbxXtensaPieSimdState) == 160);
static_assert(sizeof(GbxXtensaDebugState) == 48);
static_assert(std::is_trivially_copyable_v<GbxXtensaIsaRegisters>);
static_assert(std::is_trivially_copyable_v<GbxXtensaWindowSpillRecord>);
static_assert(std::is_trivially_copyable_v<GbxXtensaFpuState>);
static_assert(std::is_trivially_copyable_v<GbxXtensaPieSimdState>);
static_assert(std::is_trivially_copyable_v<GbxXtensaDebugState>);
#endif
