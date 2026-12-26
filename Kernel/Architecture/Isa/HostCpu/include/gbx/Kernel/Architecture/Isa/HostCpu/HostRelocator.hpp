/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Architecture / ISA / HostCpu)
 * Module: GbxKernelArchitecture
 * File:   HostRelocator.hpp
 *
 * Declares HostRelocator, an ISA-specific ELF relocation bounds checker and
 * applier for x86_64 and AArch64 host targets using strict-aliasing-safe
 * little-endian patching. Stateless except for target machine tag; zero heap.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/Abi/Architecture/HostCpu/HostCpuIsa.h"
#include "gbx/Kernel/Architecture/BinaryRelocator.hpp"

namespace gbx::kernel::architecture::isa::host
{

/// ISA-specific ELF relocation bounds checker and applier for Host CPU targets
/// (x86_64 and AArch64) with strict-aliasing-safe little-endian patching.
class HostRelocator final : public IBinaryRelocator
{
public:
    /// Constructs a relocator bound to the given ELF e_machine value.
    explicit HostRelocator(std::uint16_t elfMachine = DefaultHostMachine()) noexcept;

    /// Returns the compile-time host architecture ELF machine identifier.
    [[nodiscard]] static constexpr std::uint16_t DefaultHostMachine() noexcept
    {
#if defined(__aarch64__)
        return GBX_ELF_MACHINE_AARCH64;
#else
        return GBX_ELF_MACHINE_X86_64;
#endif
    }

    /// Returns the ELF machine identifier accepted by this relocator.
    [[nodiscard]] std::uint16_t supported_elf_machine() const noexcept override;

    /// Applies a single bounds-checked relocation entry to a writable segment.
    [[nodiscard]] foundation::Status
    apply_relocation(std::uint8_t* segmentWritableBase, std::size_t segmentSizeBytes,
                     std::uintptr_t loadBias, std::uintptr_t resolvedSymbolAddress,
                     const RelocationEntry& entry) const noexcept override;

    /// Applies a span of relocation entries, resolving symbols only when needed.
    [[nodiscard]] foundation::Status
    apply_relocation_batch(std::uint8_t* segmentWritableBase, std::size_t segmentSizeBytes,
                           std::uintptr_t loadBias, std::span<const RelocationEntry> entries,
                           SymbolAddressResolver resolver) const noexcept override;

private:
    [[nodiscard]] foundation::Status ApplyX86_64(std::uint8_t* base, std::size_t segmentSize,
                                                 std::uintptr_t loadBias, std::uintptr_t symbolAddr,
                                                 const RelocationEntry& entry) const noexcept;

    [[nodiscard]] foundation::Status ApplyAArch64(std::uint8_t* base, std::size_t segmentSize,
                                                  std::uintptr_t loadBias,
                                                  std::uintptr_t symbolAddr,
                                                  const RelocationEntry& entry) const noexcept;

    std::uint16_t m_elfMachine{DefaultHostMachine()};
};

} // namespace gbx::kernel::architecture::isa::host
