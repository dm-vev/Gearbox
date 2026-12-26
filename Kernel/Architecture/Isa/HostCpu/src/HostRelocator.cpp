/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Architecture / ISA / HostCpu)
 * Module: GbxKernelArchitecture
 * File:   HostRelocator.cpp
 *
 * Implements overflow- and bounds-checked ELF relocation patching for x86_64
 * and AArch64 host targets. Uses Foundation byte-order and checked-math helpers
 * to avoid UB and unaligned accesses; zero heap allocation.
 */

#include "gbx/Kernel/Architecture/Isa/HostCpu/HostRelocator.hpp"

#include <limits>

#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/CheckedMath.hpp"

namespace gbx::kernel::architecture::isa::host
{

namespace
{

[[nodiscard]] bool FitsSigned32(std::int64_t value) noexcept
{
    return value >= static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::min()) &&
           value <= static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::max());
}

[[nodiscard]] bool FitsUnsigned32(std::uint64_t value) noexcept
{
    return value <= static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max());
}

[[nodiscard]] bool NeedsSymbolResolution(std::uint16_t machine, std::uint32_t type) noexcept
{
    if (machine == GBX_ELF_MACHINE_X86_64)
    {
        return type != GBX_HOST_X86_64_RELOC_NONE && type != GBX_HOST_X86_64_RELOC_RELATIVE;
    }
    if (machine == GBX_ELF_MACHINE_AARCH64)
    {
        return type != GBX_HOST_AARCH64_RELOC_NONE && type != GBX_HOST_AARCH64_RELOC_RELATIVE;
    }
    return false;
}

[[nodiscard]] foundation::Status WriteCheckedU64(std::uint8_t* base, std::size_t segmentSize,
                                                 std::uint32_t offset, std::uint64_t value) noexcept
{
    if (!foundation::range_within_bounds(offset, sizeof(std::uint64_t), segmentSize))
    {
        return foundation::StatusCode::OutOfRange;
    }
    foundation::write_little_endian_u64(base + offset, value);
    return foundation::Status::ok();
}

[[nodiscard]] foundation::Status WriteCheckedU32(std::uint8_t* base, std::size_t segmentSize,
                                                 std::uint32_t offset, std::uint32_t value) noexcept
{
    if (!foundation::range_within_bounds(offset, sizeof(std::uint32_t), segmentSize))
    {
        return foundation::StatusCode::OutOfRange;
    }
    foundation::write_little_endian_u32(base + offset, value);
    return foundation::Status::ok();
}

} // namespace

HostRelocator::HostRelocator(std::uint16_t elfMachine) noexcept
    : m_elfMachine(elfMachine)
{
}

std::uint16_t HostRelocator::supported_elf_machine() const noexcept
{
    return m_elfMachine;
}

foundation::Status HostRelocator::ApplyX86_64(std::uint8_t* base, std::size_t segmentSize,
                                              std::uintptr_t loadBias, std::uintptr_t symbolAddr,
                                              const RelocationEntry& entry) const noexcept
{
    const std::int64_t addend = static_cast<std::int64_t>(entry.addend);
    const std::uint64_t sym = static_cast<std::uint64_t>(symbolAddr);
    const std::uint64_t bias = static_cast<std::uint64_t>(loadBias);
    const std::uint64_t place = bias + static_cast<std::uint64_t>(entry.target_offset);

    switch (entry.relocation_type)
    {
    case GBX_HOST_X86_64_RELOC_NONE:
        return foundation::Status::ok();
    case GBX_HOST_X86_64_RELOC_64:
        return WriteCheckedU64(base, segmentSize, entry.target_offset,
                               sym + static_cast<std::uint64_t>(addend));
    case GBX_HOST_X86_64_RELOC_RELATIVE:
        return WriteCheckedU64(base, segmentSize, entry.target_offset,
                               bias + static_cast<std::uint64_t>(addend));
    case GBX_HOST_X86_64_RELOC_GLOB_DAT:
    case GBX_HOST_X86_64_RELOC_JUMP_SLOT:
        return WriteCheckedU64(base, segmentSize, entry.target_offset, sym);
    case GBX_HOST_X86_64_RELOC_32:
    {
        if (addend > 0 &&
            static_cast<std::uint64_t>(addend) > (std::numeric_limits<std::uint64_t>::max() - sym))
        {
            return foundation::StatusCode::OutOfRange;
        }
        if (addend < 0 && static_cast<std::uint64_t>(-addend) > sym)
        {
            return foundation::StatusCode::OutOfRange;
        }
        const std::uint64_t val = (addend >= 0) ? (sym + static_cast<std::uint64_t>(addend))
                                                : (sym - static_cast<std::uint64_t>(-addend));
        if (!FitsUnsigned32(val))
        {
            return foundation::StatusCode::OutOfRange;
        }
        return WriteCheckedU32(base, segmentSize, entry.target_offset,
                               static_cast<std::uint32_t>(val));
    }
    case GBX_HOST_X86_64_RELOC_PC32:
    {
        // Compute (sym - place) via unsigned magnitude to avoid signed overflow UB.
        const std::uint64_t absDiff = (sym >= place) ? (sym - place) : (place - sym);
        const std::uint64_t maxMag =
            static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
        if (absDiff > maxMag)
        {
            return foundation::StatusCode::OutOfRange;
        }
        const std::int64_t signedDiff = (sym >= place) ? static_cast<std::int64_t>(absDiff)
                                                       : -static_cast<std::int64_t>(absDiff);
        if ((addend > 0 && signedDiff > (std::numeric_limits<std::int64_t>::max() - addend)) ||
            (addend < 0 && signedDiff < (std::numeric_limits<std::int64_t>::min() - addend)))
        {
            return foundation::StatusCode::OutOfRange;
        }
        const std::int64_t delta = signedDiff + addend;
        if (!FitsSigned32(delta))
        {
            return foundation::StatusCode::OutOfRange;
        }
        return WriteCheckedU32(base, segmentSize, entry.target_offset,
                               static_cast<std::uint32_t>(static_cast<std::int32_t>(delta)));
    }
    default:
        return foundation::StatusCode::UnsupportedRelocation;
    }
}

foundation::Status HostRelocator::ApplyAArch64(std::uint8_t* base, std::size_t segmentSize,
                                               std::uintptr_t loadBias, std::uintptr_t symbolAddr,
                                               const RelocationEntry& entry) const noexcept
{
    const std::int64_t addend = static_cast<std::int64_t>(entry.addend);
    const std::uint64_t sym = static_cast<std::uint64_t>(symbolAddr);
    const std::uint64_t bias = static_cast<std::uint64_t>(loadBias);

    switch (entry.relocation_type)
    {
    case GBX_HOST_AARCH64_RELOC_NONE:
        return foundation::Status::ok();
    case GBX_HOST_AARCH64_RELOC_ABS64:
        return WriteCheckedU64(base, segmentSize, entry.target_offset,
                               sym + static_cast<std::uint64_t>(addend));
    case GBX_HOST_AARCH64_RELOC_RELATIVE:
        return WriteCheckedU64(base, segmentSize, entry.target_offset,
                               bias + static_cast<std::uint64_t>(addend));
    case GBX_HOST_AARCH64_RELOC_GLOB_DAT:
    case GBX_HOST_AARCH64_RELOC_JUMP_SLOT:
        return WriteCheckedU64(base, segmentSize, entry.target_offset, sym);
    case GBX_HOST_AARCH64_RELOC_ABS32:
    {
        if (addend > 0 &&
            static_cast<std::uint64_t>(addend) > (std::numeric_limits<std::uint64_t>::max() - sym))
        {
            return foundation::StatusCode::OutOfRange;
        }
        if (addend < 0 && static_cast<std::uint64_t>(-addend) > sym)
        {
            return foundation::StatusCode::OutOfRange;
        }
        const std::uint64_t val = (addend >= 0) ? (sym + static_cast<std::uint64_t>(addend))
                                                : (sym - static_cast<std::uint64_t>(-addend));
        if (!FitsUnsigned32(val))
        {
            return foundation::StatusCode::OutOfRange;
        }
        return WriteCheckedU32(base, segmentSize, entry.target_offset,
                               static_cast<std::uint32_t>(val));
    }
    default:
        return foundation::StatusCode::UnsupportedRelocation;
    }
}

foundation::Status HostRelocator::apply_relocation(std::uint8_t* segmentWritableBase,
                                                   std::size_t segmentSizeBytes,
                                                   std::uintptr_t loadBias,
                                                   std::uintptr_t resolvedSymbolAddress,
                                                   const RelocationEntry& entry) const noexcept
{
    if (segmentWritableBase == nullptr)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (m_elfMachine == GBX_ELF_MACHINE_X86_64)
    {
        return ApplyX86_64(segmentWritableBase, segmentSizeBytes, loadBias, resolvedSymbolAddress,
                           entry);
    }
    if (m_elfMachine == GBX_ELF_MACHINE_AARCH64)
    {
        return ApplyAArch64(segmentWritableBase, segmentSizeBytes, loadBias, resolvedSymbolAddress,
                            entry);
    }
    return foundation::StatusCode::NotSupported;
}

foundation::Status HostRelocator::apply_relocation_batch(
    std::uint8_t* segmentWritableBase, std::size_t segmentSizeBytes, std::uintptr_t loadBias,
    std::span<const RelocationEntry> entries, SymbolAddressResolver resolver) const noexcept
{
    if (segmentWritableBase == nullptr && !entries.empty())
    {
        return foundation::StatusCode::InvalidArgument;
    }
    for (const RelocationEntry& entry : entries)
    {
        std::uintptr_t symAddr = 0U;
        if (NeedsSymbolResolution(m_elfMachine, entry.relocation_type))
        {
            if (!resolver)
            {
                return foundation::StatusCode::InvalidArgument;
            }
            const foundation::Expected<std::uintptr_t> resolved = resolver(entry.symbol_index);
            if (!resolved.has_value())
            {
                return resolved.error();
            }
            symAddr = resolved.value();
        }
        const foundation::Status status =
            apply_relocation(segmentWritableBase, segmentSizeBytes, loadBias, symAddr, entry);
        if (!status.is_ok())
        {
            return status;
        }
    }
    return foundation::Status::ok();
}

} // namespace gbx::kernel::architecture::isa::host
