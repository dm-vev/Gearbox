/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Architecture / ISA / Xtensa)
 * Module: GbxKernelArchitecture
 * File:   XtensaRelocator.cpp
 *
 * Implements bounds-checked ELF32 relocation patching for Xtensa LX7 targets,
 * including DIFF8/16/32 and 32-bit PC-relative fixups. Uses little-endian
 * Foundation helpers to guarantee strict-aliasing safety; zero heap allocation.
 */

#include "gbx/Kernel/Architecture/Isa/Xtensa/XtensaRelocator.hpp"

#include "gbx/Kernel/Architecture/ElfRelocation.hpp"
#include <limits>

#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/CheckedMath.hpp"

namespace gbx::kernel::architecture::isa::xtensa
{

namespace
{

[[nodiscard]] bool NeedsSymbolResolution(std::uint32_t type) noexcept
{
    switch (type)
    {
    case GBX_XTENSA_RELOC_NONE:
    case GBX_XTENSA_RELOC_RTLD:
    case GBX_XTENSA_RELOC_RELATIVE:
    case GBX_XTENSA_RELOC_DIFF8:
    case GBX_XTENSA_RELOC_DIFF16:
    case GBX_XTENSA_RELOC_DIFF32:
        return false;
    default:
        return true;
    }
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

std::uint16_t XtensaRelocator::supported_elf_machine() const noexcept
{
    return GBX_ELF_MACHINE_XTENSA;
}

foundation::Status XtensaRelocator::ApplyDiff(std::uint8_t* base, std::size_t segmentSize,
                                              std::uint32_t offset, std::uint32_t type,
                                              std::int32_t addend) noexcept
{
    const std::int64_t delta = static_cast<std::int64_t>(addend);
    if (type == GBX_XTENSA_RELOC_DIFF8)
    {
        if (!foundation::range_within_bounds(offset, 1U, segmentSize))
        {
            return foundation::StatusCode::OutOfRange;
        }
        const std::int64_t updated = static_cast<std::int64_t>(base[offset]) + delta;
        base[offset] = static_cast<std::uint8_t>(static_cast<std::uint64_t>(updated) & 0xFFU);
        return foundation::Status::ok();
    }
    if (type == GBX_XTENSA_RELOC_DIFF16)
    {
        if (!foundation::range_within_bounds(offset, 2U, segmentSize))
        {
            return foundation::StatusCode::OutOfRange;
        }
        const std::uint16_t current = foundation::read_little_endian_u16(base + offset);
        const std::int64_t updated = static_cast<std::int64_t>(current) + delta;
        foundation::write_little_endian_u16(
            base + offset,
            static_cast<std::uint16_t>(static_cast<std::uint64_t>(updated) & 0xFFFFU));
        return foundation::Status::ok();
    }
    if (!foundation::range_within_bounds(offset, 4U, segmentSize))
    {
        return foundation::StatusCode::OutOfRange;
    }
    const std::uint32_t current = foundation::read_little_endian_u32(base + offset);
    const std::int64_t updated = static_cast<std::int64_t>(current) + delta;
    foundation::write_little_endian_u32(base + offset, static_cast<std::uint32_t>(updated));
    return foundation::Status::ok();
}

foundation::Status XtensaRelocator::apply_relocation(std::uint8_t* segmentWritableBase,
                                                     std::size_t segmentSizeBytes,
                                                     std::uintptr_t loadBias,
                                                     std::uintptr_t resolvedSymbolAddress,
                                                     const RelocationEntry& entry) const noexcept
{
    if (segmentWritableBase == nullptr)
    {
        return foundation::StatusCode::InvalidArgument;
    }

    const std::uint32_t sym = static_cast<std::uint32_t>(resolvedSymbolAddress & 0xFFFFFFFFULL);
    const std::uint32_t bias = static_cast<std::uint32_t>(loadBias & 0xFFFFFFFFULL);
    const std::uint32_t addend = static_cast<std::uint32_t>(entry.addend);

    switch (entry.relocation_type)
    {
    case GBX_XTENSA_RELOC_NONE:
    case GBX_XTENSA_RELOC_RTLD:
        return foundation::Status::ok();
    case GBX_XTENSA_RELOC_32:
    case GBX_XTENSA_RELOC_TLS_DTPOFF:
    case GBX_XTENSA_RELOC_TLS_TPOFF:
        return WriteCheckedU32(segmentWritableBase, segmentSizeBytes, entry.target_offset,
                               sym + addend);
    case GBX_XTENSA_RELOC_GLOB_DAT:
    case GBX_XTENSA_RELOC_JMP_SLOT:
        return WriteCheckedU32(segmentWritableBase, segmentSizeBytes, entry.target_offset, sym);
    case GBX_XTENSA_RELOC_RELATIVE:
        return WriteCheckedU32(segmentWritableBase, segmentSizeBytes, entry.target_offset,
                               bias + addend);
    case GBX_XTENSA_RELOC_32_PCREL:
    {
        // Widen to 64-bit signed arithmetic so overflow beyond int32 is detected cleanly.
        const std::int64_t place =
            static_cast<std::int64_t>(bias) + static_cast<std::int64_t>(entry.target_offset);
        const std::int64_t delta =
            static_cast<std::int64_t>(sym) + static_cast<std::int64_t>(entry.addend) - place;
        if (delta < static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::min()) ||
            delta > static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::max()))
        {
            return foundation::StatusCode::OutOfRange;
        }
        return WriteCheckedU32(segmentWritableBase, segmentSizeBytes, entry.target_offset,
                               static_cast<std::uint32_t>(static_cast<std::int32_t>(delta)));
    }
    case GBX_XTENSA_RELOC_DIFF8:
    case GBX_XTENSA_RELOC_DIFF16:
    case GBX_XTENSA_RELOC_DIFF32:
        return ApplyDiff(segmentWritableBase, segmentSizeBytes, entry.target_offset,
                         entry.relocation_type, entry.addend);
    default:
        return foundation::StatusCode::UnsupportedRelocation;
    }
}

foundation::Status XtensaRelocator::apply_relocation_batch(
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
        if (NeedsSymbolResolution(entry.relocation_type))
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

} // namespace gbx::kernel::architecture::isa::xtensa

namespace gbx::kernel::architecture
{
ElfOperand ClassifyElfOperand(std::uint16_t machine, std::uint32_t type) noexcept
{
    if (machine != GBX_ELF_MACHINE_XTENSA)
        return ElfOperand::Unsupported;
    switch (type)
    {
    case GBX_XTENSA_RELOC_NONE:
        return ElfOperand::None;
    case GBX_XTENSA_RELOC_RELATIVE:
        return ElfOperand::LinkedPointer;
    case GBX_XTENSA_RELOC_32:
    case GBX_XTENSA_RELOC_GLOB_DAT:
    case GBX_XTENSA_RELOC_JMP_SLOT:
    case GBX_XTENSA_RELOC_32_PCREL:
        return ElfOperand::Symbol;
    default:
        return ElfOperand::Unsupported;
    }
}
} // namespace gbx::kernel::architecture
