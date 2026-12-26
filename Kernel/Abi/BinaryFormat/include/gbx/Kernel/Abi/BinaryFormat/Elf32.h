/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Frozen C2x Kernel ABI (World1 <-> World0)
 * Module: GbxKernelAbi
 * File:   Elf32.h
 *
 * Architecture-neutral ELF32 binary structures, program/section header
 * constants, dynamic table tags (DT_*), and inline relocation helpers
 * (target-specific relocation codes live under Kernel/Abi/Architecture/).
 */

#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Architecture-neutral ELF32 binary structures (zero CPU-specific relocation constants here;
// target relocation codes live in Contracts/Architecture/<Arch>/ and Kernel/Architecture/<Arch>/).
#define GBX_ELF_MAGIC0 0x7FU
#define GBX_ELF_MAGIC1 'E'
#define GBX_ELF_MAGIC2 'L'
#define GBX_ELF_MAGIC3 'F'
#define GBX_ELF_CLASS_32 1U
#define GBX_ELF_DATA_LSB 1U
#define GBX_ELF_TYPE_DYN 3U

#define GBX_ELF_PT_LOAD 1U
#define GBX_ELF_PT_DYNAMIC 2U
#define GBX_ELF_PT_NOTE 4U
#define GBX_ELF_PT_TLS 7U
#define GBX_ELF_PT_GNU_STACK 0x6474E551U
#define GBX_ELF_PT_GNU_RELRO 0x6474E552U
#define GBX_ELF_PF_X 1U
#define GBX_ELF_PF_W 2U
#define GBX_ELF_PF_R 4U

// Architecture-neutral ELF32 dynamic table tags (DT_*).
#define GBX_ELF_DT_NULL 0
#define GBX_ELF_DT_NEEDED 1
#define GBX_ELF_DT_PLTRELSZ 2
#define GBX_ELF_DT_PLTGOT 3
#define GBX_ELF_DT_HASH 4
#define GBX_ELF_DT_STRTAB 5
#define GBX_ELF_DT_SYMTAB 6
#define GBX_ELF_DT_RELA 7
#define GBX_ELF_DT_RELASZ 8
#define GBX_ELF_DT_RELAENT 9
#define GBX_ELF_DT_STRSZ 10
#define GBX_ELF_DT_SYMENT 11
#define GBX_ELF_DT_INIT 12
#define GBX_ELF_DT_FINI 13
#define GBX_ELF_DT_REL 17
#define GBX_ELF_DT_RELSZ 18
#define GBX_ELF_DT_RELENT 19
#define GBX_ELF_DT_PLTREL 20
#define GBX_ELF_DT_BIND_NOW 24
#define GBX_ELF_DT_INIT_ARRAY 25
#define GBX_ELF_DT_FINI_ARRAY 26
#define GBX_ELF_DT_INIT_ARRAYSZ 27
#define GBX_ELF_DT_FINI_ARRAYSZ 28
#define GBX_ELF_DT_FLAGS 30

typedef struct GbxElf32Header {
  uint8_t ident[16];
  uint16_t type;
  uint16_t machine;
  uint32_t version;
  uint32_t entry;
  uint32_t phoff;
  uint32_t shoff;
  uint32_t flags;
  uint16_t ehsize;
  uint16_t phentsize;
  uint16_t phnum;
  uint16_t shentsize;
  uint16_t shnum;
  uint16_t shstrndx;
} GbxElf32Header;

typedef struct GbxElf32ProgramHeader {
  uint32_t type;
  uint32_t offset;
  uint32_t vaddr;
  uint32_t paddr;
  uint32_t filesz;
  uint32_t memsz;
  uint32_t flags;
  uint32_t align;
} GbxElf32ProgramHeader;

typedef struct GbxElf32Dynamic {
  int32_t tag;
  uint32_t value;
} GbxElf32Dynamic;

typedef struct GbxElf32Rela {
  uint32_t offset;
  uint32_t info;
  int32_t addend;
} GbxElf32Rela;

typedef struct GbxElf32Rel {
  uint32_t offset;
  uint32_t info;
} GbxElf32Rel;

typedef struct GbxElf32SectionHeader {
  uint32_t name;
  uint32_t type;
  uint32_t flags;
  uint32_t addr;
  uint32_t offset;
  uint32_t size;
  uint32_t link;
  uint32_t info;
  uint32_t addralign;
  uint32_t entsize;
} GbxElf32SectionHeader;

typedef struct GbxElf32Symbol {
  uint32_t name;
  uint32_t value;
  uint32_t size;
  uint8_t info;
  uint8_t other;
  uint16_t shndx;
} GbxElf32Symbol;

static inline uint32_t gbx_elf32_reloc_symbol(uint32_t reloc_info) {
  return reloc_info >> 8U;
}

static inline uint32_t gbx_elf32_reloc_type(uint32_t reloc_info) {
  return reloc_info & 0xFFU;
}

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>
static_assert(sizeof(GbxElf32Header) == 52);
static_assert(sizeof(GbxElf32ProgramHeader) == 32);
static_assert(sizeof(GbxElf32Dynamic) == 8);
static_assert(sizeof(GbxElf32Rela) == 12);
static_assert(sizeof(GbxElf32Rel) == 8);
static_assert(sizeof(GbxElf32SectionHeader) == 40);
static_assert(sizeof(GbxElf32Symbol) == 16);
static_assert(std::is_trivially_copyable_v<GbxElf32Header>);
static_assert(std::is_trivially_copyable_v<GbxElf32ProgramHeader>);
static_assert(std::is_trivially_copyable_v<GbxElf32Dynamic>);
static_assert(std::is_trivially_copyable_v<GbxElf32Rela>);
static_assert(std::is_trivially_copyable_v<GbxElf32Rel>);
static_assert(std::is_trivially_copyable_v<GbxElf32SectionHeader>);
static_assert(std::is_trivially_copyable_v<GbxElf32Symbol>);
#endif
