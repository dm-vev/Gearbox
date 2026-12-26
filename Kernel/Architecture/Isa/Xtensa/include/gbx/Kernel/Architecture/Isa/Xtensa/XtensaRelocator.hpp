/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Architecture / ISA / Xtensa)
 * Module: GbxKernelArchitecture
 * File:   XtensaRelocator.hpp
 *
 * Declares XtensaRelocator, an ISA-specific ELF32 relocation bounds checker and
 * applier for Xtensa LX7 microcontroller targets. Stateless and allocation-free.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/Abi/Architecture/Xtensa/XtensaIsa.h"
#include "gbx/Kernel/Architecture/BinaryRelocator.hpp"

namespace gbx::kernel::architecture::isa::xtensa
{

/// ISA-specific ELF32 relocation bounds checker and applier for Xtensa LX7 targets.
class XtensaRelocator final : public IBinaryRelocator
{
public:
    XtensaRelocator() noexcept = default;

    /// Returns GBX_ELF_MACHINE_XTENSA.
    [[nodiscard]] std::uint16_t supported_elf_machine() const noexcept override;

    /// Applies a single bounds-checked Xtensa ELF32 relocation entry.
    [[nodiscard]] foundation::Status
    apply_relocation(std::uint8_t* segmentWritableBase, std::size_t segmentSizeBytes,
                     std::uintptr_t loadBias, std::uintptr_t resolvedSymbolAddress,
                     const RelocationEntry& entry) const noexcept override;

    /// Applies a batch of Xtensa relocation entries, resolving symbols on demand.
    [[nodiscard]] foundation::Status
    apply_relocation_batch(std::uint8_t* segmentWritableBase, std::size_t segmentSizeBytes,
                           std::uintptr_t loadBias, std::span<const RelocationEntry> entries,
                           SymbolAddressResolver resolver) const noexcept override;

private:
    [[nodiscard]] static foundation::Status ApplyDiff(std::uint8_t* base, std::size_t segmentSize,
                                                      std::uint32_t offset, std::uint32_t type,
                                                      std::int32_t addend) noexcept;
};

} // namespace gbx::kernel::architecture::isa::xtensa
