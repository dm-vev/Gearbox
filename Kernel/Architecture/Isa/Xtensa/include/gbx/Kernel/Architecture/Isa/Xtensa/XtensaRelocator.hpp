#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/Abi/Architecture/Xtensa/XtensaIsa.h"
#include "gbx/Kernel/Architecture/BinaryRelocator.hpp"

namespace gbx::kernel::architecture::isa::xtensa
{

// ISA-specific ELF32 relocation bounds checker and applier for Xtensa LX7 targets.
class XtensaRelocator final : public IBinaryRelocator
{
public:
    XtensaRelocator() noexcept = default;

    [[nodiscard]] std::uint16_t supported_elf_machine() const noexcept override;

    [[nodiscard]] foundation::Status
    apply_relocation(std::uint8_t* segmentWritableBase, std::size_t segmentSizeBytes,
                     std::uintptr_t loadBias, std::uintptr_t resolvedSymbolAddress,
                     const RelocationEntry& entry) const noexcept override;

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
