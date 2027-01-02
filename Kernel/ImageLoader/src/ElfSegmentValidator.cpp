/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (ImageLoader)
 * Module: GbxKernelImageLoader
 * File:   ElfSegmentValidator.cpp
 *
 * Implements ELF32 header and program-header validation using memcpy for
 * alignment safety and checked arithmetic for overflow protection. Zero heap.
 */

#include "gbx/Kernel/ImageLoader/ElfSegmentValidator.hpp"

#include <cstring>

#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/CheckedMath.hpp"

namespace gbx::kernel::loader
{

GbxMemoryProtection ElfSegmentValidator::TranslateFlags(std::uint32_t elfFlags) noexcept
{
    GbxMemoryProtection prot = GBX_MEM_PROT_NONE;
    if ((elfFlags & GBX_ELF_PF_R) != 0U)
    {
        prot |= GBX_MEM_PROT_READ;
    }
    if ((elfFlags & GBX_ELF_PF_W) != 0U)
    {
        prot |= GBX_MEM_PROT_WRITE;
    }
    if ((elfFlags & GBX_ELF_PF_X) != 0U)
    {
        prot |= GBX_MEM_PROT_EXECUTE;
    }
    return prot;
}

bool ElfSegmentValidator::RangesOverlap(std::uint32_t startA, std::uint32_t sizeA,
                                        std::uint32_t startB, std::uint32_t sizeB) noexcept
{
    if (sizeA == 0U || sizeB == 0U)
    {
        return false;
    }
    const std::uint64_t endA = static_cast<std::uint64_t>(startA) + sizeA;
    const std::uint64_t endB = static_cast<std::uint64_t>(startB) + sizeB;
    return static_cast<std::uint64_t>(startA) < endB && static_cast<std::uint64_t>(startB) < endA;
}

foundation::Expected<GbxElf32Header>
ElfSegmentValidator::ValidateHeader(std::span<const std::uint8_t> elfBytes,
                                    std::uint16_t expectedMachine) noexcept
{
    if (elfBytes.size() < sizeof(GbxElf32Header))
    {
        return foundation::Status{foundation::StatusCode::InvalidElfHeader};
    }

    GbxElf32Header header{};
    std::memcpy(&header, elfBytes.data(), sizeof(header));

    if (header.ident[0] != GBX_ELF_MAGIC0 || header.ident[1] != GBX_ELF_MAGIC1 ||
        header.ident[2] != GBX_ELF_MAGIC2 || header.ident[3] != GBX_ELF_MAGIC3 ||
        header.ident[4] != GBX_ELF_CLASS_32 || header.ident[5] != GBX_ELF_DATA_LSB ||
        header.ident[6] != 1U || header.version != 1U || header.type != GBX_ELF_TYPE_DYN)
    {
        return foundation::Status{foundation::StatusCode::InvalidElfHeader};
    }
    if (expectedMachine != 0U && header.machine != expectedMachine)
    {
        return foundation::Status{foundation::StatusCode::InvalidElfHeader};
    }
    if (header.ehsize != sizeof(GbxElf32Header) ||
        header.phentsize != sizeof(GbxElf32ProgramHeader) || header.phnum == 0U ||
        header.phnum > kMaxProgramHeaders)
    {
        return foundation::Status{foundation::StatusCode::InvalidElfHeader};
    }

    const auto phBytes = foundation::checked_mul<std::size_t>(header.phnum, header.phentsize);
    if (!phBytes.has_value() ||
        !foundation::range_within_bounds(header.phoff, phBytes.value(), elfBytes.size()))
    {
        return foundation::Status{foundation::StatusCode::InvalidElfHeader};
    }

    if (header.shnum > 0U)
    {
        if (header.shnum > kMaxSectionHeaders || header.shentsize != sizeof(GbxElf32SectionHeader))
        {
            return foundation::Status{foundation::StatusCode::InvalidElfHeader};
        }
        const auto shBytes = foundation::checked_mul<std::size_t>(header.shnum, header.shentsize);
        if (!shBytes.has_value() ||
            !foundation::range_within_bounds(header.shoff, shBytes.value(), elfBytes.size()))
        {
            return foundation::Status{foundation::StatusCode::InvalidElfHeader};
        }
    }

    return header;
}

foundation::Status
ElfSegmentValidator::ValidateSingleLoadSegment(const GbxElf32ProgramHeader& ph, std::size_t elfSize,
                                               ValidatedSegmentInfo& outInfo) noexcept
{
    const GbxMemoryProtection prot = TranslateFlags(ph.flags);
    if (gbx_memory_protection_violates_wx(prot))
    {
        return foundation::StatusCode::WriteXorExecuteViolation;
    }
    if (ph.filesz > ph.memsz || ph.memsz == 0U)
    {
        return foundation::StatusCode::InvalidElfHeader;
    }
    if (!foundation::range_within_bounds(ph.offset, ph.filesz, elfSize))
    {
        return foundation::StatusCode::OutOfRange;
    }
    const auto vaddrEnd = foundation::checked_add<std::uint32_t>(ph.vaddr, ph.memsz);
    if (!vaddrEnd.has_value())
    {
        return foundation::StatusCode::OutOfRange;
    }
    if (ph.align != 0U)
    {
        if (!foundation::is_power_of_two(ph.align))
        {
            return foundation::StatusCode::InvalidAlignment;
        }
        if (ph.align > 1U && (ph.offset % ph.align) != (ph.vaddr % ph.align))
        {
            // ELF requires file offset and vaddr to be congruent modulo p_align.
            return foundation::StatusCode::InvalidAlignment;
        }
    }

    outInfo =
        ValidatedSegmentInfo{ph.vaddr, ph.offset, ph.filesz, ph.memsz, ph.align, ph.flags, prot};
    return foundation::Status::ok();
}

namespace
{

[[nodiscard]] foundation::Status ProcessProgramHeader(
    const GbxElf32ProgramHeader& ph, const GbxElf32Header& header, std::size_t elfSize,
    std::span<ValidatedSegmentInfo> outLoadSegments, ValidatedElfSummary& summary,
    foundation::Status (*validateSingle)(const GbxElf32ProgramHeader&, std::size_t,
                                         ValidatedSegmentInfo&),
    bool (*overlaps)(std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t)) noexcept
{
    if (ph.type == GBX_ELF_PT_DYNAMIC)
    {
        if (summary.hasDynamic || !ph.filesz || ph.filesz > ph.memsz ||
            ph.filesz % sizeof(GbxElf32Dynamic) ||
            !foundation::range_within_bounds(ph.offset, ph.filesz, elfSize))
            return foundation::StatusCode::InvalidElfHeader;
        summary.hasDynamic = true;
        return foundation::Status::ok();
    }
    if (ph.type == GBX_ELF_PT_TLS)
    {
        summary.hasTls = true;
        return foundation::Status::ok();
    }
    if (ph.type == GBX_ELF_PT_GNU_STACK)
    {
        return (ph.flags & GBX_ELF_PF_X) != 0U
                   ? foundation::Status{foundation::StatusCode::WriteXorExecuteViolation}
                   : foundation::Status::ok();
    }
    if (ph.type != GBX_ELF_PT_LOAD)
    {
        return foundation::Status::ok();
    }
    if (summary.loadSegmentCount >= outLoadSegments.size())
    {
        return foundation::Status{foundation::StatusCode::BufferTooSmall};
    }

    ValidatedSegmentInfo info{};
    if (const foundation::Status st = validateSingle(ph, elfSize, info); !st.is_ok())
    {
        return st;
    }
    for (std::size_t prev = 0U; prev < summary.loadSegmentCount; ++prev)
    {
        if (overlaps(outLoadSegments[prev].virtualAddress, outLoadSegments[prev].memorySize,
                     info.virtualAddress, info.memorySize))
        {
            return foundation::Status{foundation::StatusCode::RegionOverlap};
        }
    }
    if ((info.protection & GBX_MEM_PROT_EXECUTE) != 0U)
    {
        const std::uint64_t segEnd =
            static_cast<std::uint64_t>(info.virtualAddress) + info.fileSize;
        if (header.entry >= info.virtualAddress &&
            static_cast<std::uint64_t>(header.entry) < segEnd)
        {
            summary.entryPointExecutable = true;
        }
    }
    outLoadSegments[summary.loadSegmentCount] = info;
    ++summary.loadSegmentCount;
    return foundation::Status::ok();
}

} // namespace

foundation::Expected<ValidatedElfSummary>
ElfSegmentValidator::ValidateSegments(std::span<const std::uint8_t> elfBytes,
                                      const GbxElf32Header& header,
                                      std::span<ValidatedSegmentInfo> outLoadSegments) noexcept
{
    if (header.phentsize != sizeof(GbxElf32ProgramHeader) || header.phnum == 0U ||
        header.phnum > kMaxProgramHeaders)
    {
        return foundation::Status{foundation::StatusCode::InvalidElfHeader};
    }
    const auto phBytes = foundation::checked_mul<std::size_t>(header.phnum, header.phentsize);
    if (!phBytes.has_value() ||
        !foundation::range_within_bounds(header.phoff, phBytes.value(), elfBytes.size()))
    {
        return foundation::Status{foundation::StatusCode::InvalidElfHeader};
    }

    ValidatedElfSummary summary{};
    summary.header = header;

    for (std::uint16_t i = 0U; i < header.phnum; ++i)
    {
        GbxElf32ProgramHeader ph{};
        const std::size_t entryOffset = static_cast<std::size_t>(header.phoff) +
                                        static_cast<std::size_t>(i) * sizeof(GbxElf32ProgramHeader);
        std::memcpy(&ph, elfBytes.data() + entryOffset, sizeof(ph));

        const foundation::Status st = ProcessProgramHeader(
            ph, header, elfBytes.size(), outLoadSegments, summary,
            &ElfSegmentValidator::ValidateSingleLoadSegment, &ElfSegmentValidator::RangesOverlap);
        if (!st.is_ok())
        {
            return st;
        }
    }

    if (summary.loadSegmentCount == 0U || !summary.entryPointExecutable)
    {
        return foundation::Status{foundation::StatusCode::InvalidElfHeader};
    }
    return summary;
}

} // namespace gbx::kernel::loader
