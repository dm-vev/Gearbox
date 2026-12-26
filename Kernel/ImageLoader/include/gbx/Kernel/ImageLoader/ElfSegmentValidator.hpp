/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (ImageLoader)
 * Module: GbxKernelImageLoader
 * File:   ElfSegmentValidator.hpp
 *
 * Declares ElfSegmentValidator, an architecture-neutral ELF32 validator
 * enforcing ET_DYN, strict W^X, overflow-safe bounds, alignment congruence,
 * non-overlapping PT_LOAD segments, and executable entry-point containment.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Kernel/Abi/BinaryFormat/Elf32.h"
#include "gbx/Kernel/Abi/MemoryManagement/MemoryTypes.h"

namespace gbx::kernel::loader
{

/// Validated metadata for a single PT_LOAD ELF32 segment.
struct ValidatedSegmentInfo
{
    std::uint32_t virtualAddress{0U};                  ///< Segment virtual base address.
    std::uint32_t fileOffset{0U};                      ///< Offset of segment bytes in ELF image.
    std::uint32_t fileSize{0U};                        ///< Number of file-backed bytes.
    std::uint32_t memorySize{0U};                      ///< Total mapped size including BSS.
    std::uint32_t alignment{0U};                       ///< Requested power-of-two alignment.
    std::uint32_t elfFlags{0U};                        ///< Raw ELF PF_R/PF_W/PF_X flags.
    GbxMemoryProtection protection{GBX_MEM_PROT_NONE}; ///< Translated W^X-checked mask.
};

/// Summary produced by ElfSegmentValidator::ValidateSegments.
struct ValidatedElfSummary
{
    GbxElf32Header header{};          ///< Validated ELF32 header copy.
    std::size_t loadSegmentCount{0U}; ///< Number of PT_LOAD entries written.
    bool hasDynamic{false};           ///< True if a PT_DYNAMIC segment was seen.
    bool hasTls{false};               ///< True if a PT_TLS segment was seen.
    bool entryPointExecutable{false}; ///< True if entry falls in an executable segment.
};

/// Architecture-neutral ELF32 validator enforcing ET_DYN, strict W^X, overflow-safe
/// file/virtual bounds, alignment congruence, non-overlapping PT_LOAD segments, and
/// executable entry-point containment.
class ElfSegmentValidator
{
public:
    static constexpr std::size_t kMaxProgramHeaders = 32U;
    static constexpr std::size_t kMaxSectionHeaders = 128U;

    /// Converts ELF PF_R/PF_W/PF_X flags into a GbxMemoryProtection bitmask.
    [[nodiscard]] static GbxMemoryProtection TranslateFlags(std::uint32_t elfFlags) noexcept;

    /// Validates ELF32 magic, class, endianness, ET_DYN type, and table bounds.
    [[nodiscard]] static foundation::Expected<GbxElf32Header>
    ValidateHeader(std::span<const std::uint8_t> elfBytes,
                   std::uint16_t expectedMachine = 0U) noexcept;

    /// Validates program headers, W^X policy, non-overlap, and entry-point containment.
    [[nodiscard]] static foundation::Expected<ValidatedElfSummary>
    ValidateSegments(std::span<const std::uint8_t> elfBytes, const GbxElf32Header& header,
                     std::span<ValidatedSegmentInfo> outLoadSegments) noexcept;

private:
    [[nodiscard]] static foundation::Status
    ValidateSingleLoadSegment(const GbxElf32ProgramHeader& ph, std::size_t elfSize,
                              ValidatedSegmentInfo& outInfo) noexcept;

    [[nodiscard]] static bool RangesOverlap(std::uint32_t startA, std::uint32_t sizeA,
                                            std::uint32_t startB, std::uint32_t sizeB) noexcept;
};

} // namespace gbx::kernel::loader
