#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Kernel/Abi/BinaryFormat/Elf32.h"
#include "gbx/Kernel/Abi/MemoryManagement/MemoryTypes.h"

namespace gbx::kernel::loader
{

struct ValidatedSegmentInfo
{
    std::uint32_t virtualAddress{0U};
    std::uint32_t fileOffset{0U};
    std::uint32_t fileSize{0U};
    std::uint32_t memorySize{0U};
    std::uint32_t alignment{0U};
    std::uint32_t elfFlags{0U};
    GbxMemoryProtection protection{GBX_MEM_PROT_NONE};
};

struct ValidatedElfSummary
{
    GbxElf32Header header{};
    std::size_t loadSegmentCount{0U};
    bool hasDynamic{false};
    bool hasTls{false};
    bool entryPointExecutable{false};
};

// Architecture-neutral ELF32 validator enforcing ET_DYN, strict W^X, overflow-safe
// file/virtual bounds, alignment congruence, non-overlapping PT_LOAD segments, and
// executable entry-point containment.
class ElfSegmentValidator
{
public:
    static constexpr std::size_t kMaxProgramHeaders = 32U;
    static constexpr std::size_t kMaxSectionHeaders = 128U;

    [[nodiscard]] static GbxMemoryProtection TranslateFlags(std::uint32_t elfFlags) noexcept;

    [[nodiscard]] static foundation::Expected<GbxElf32Header>
    ValidateHeader(std::span<const std::uint8_t> elfBytes,
                   std::uint16_t expectedMachine = 0U) noexcept;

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
