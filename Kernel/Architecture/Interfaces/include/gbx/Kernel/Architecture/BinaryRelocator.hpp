/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Architecture Interfaces)
 * Module: GbxKernelArchitecture
 * File:   BinaryRelocator.hpp
 *
 * Architecture-independent interface for applying ELF relocations to loaded
 * segments. Keeps ISA-specific relocation encodings isolated inside backend
 * realizations with zero dynamic allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Function.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::kernel::architecture {

/// Architecture-specific binary relocation record passed from ImageLoader to the active CPU backend.
struct RelocationEntry {
  std::uint32_t target_offset{0};
  std::uint32_t relocation_type{0};
  std::uint32_t symbol_index{0};
  std::int32_t addend{0};
};

/// Callback resolving an ELF symbol table index to its runtime virtual address.
using SymbolAddressResolver =
    foundation::FunctionView<foundation::Expected<std::uintptr_t>(std::uint32_t symbol_index)>;

/// Hardware-dependent relocation applier implemented per target CPU architecture.
class IBinaryRelocator {
 public:
  virtual ~IBinaryRelocator() = default;

  [[nodiscard]] virtual std::uint16_t supported_elf_machine() const noexcept = 0;

  [[nodiscard]] virtual foundation::Status apply_relocation(
      std::uint8_t* segment_writable_base, std::size_t segment_size_bytes,
      std::uintptr_t load_bias, std::uintptr_t resolved_symbol_address,
      const RelocationEntry& entry) const noexcept = 0;

  [[nodiscard]] virtual foundation::Status apply_relocation_batch(
      std::uint8_t* segment_writable_base, std::size_t segment_size_bytes,
      std::uintptr_t load_bias, std::span<const RelocationEntry> entries,
      SymbolAddressResolver resolver) const noexcept = 0;
};

}  // namespace gbx::kernel::architecture
