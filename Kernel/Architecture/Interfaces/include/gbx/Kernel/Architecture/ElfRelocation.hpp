// Layer 1 — classify the address operands required by an ELF32 relocation.
#pragma once
#include <cstdint>
namespace gbx::kernel::architecture
{
enum class ElfOperand : std::uint8_t
{
    None,
    LinkedPointer,
    Symbol,
    Unsupported
};
[[nodiscard]] ElfOperand ClassifyElfOperand(std::uint16_t machine, std::uint32_t type) noexcept;
} // namespace gbx::kernel::architecture
