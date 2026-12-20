#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Function.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::kernel::architecture {

// Architecture-specific binary relocation record passed from ImageLoader to the active CPU backend.
struct RelocationEntry {
  std::uint32_t target_offset{0};
  std::uint32_t relocation_type{0};
  std::uint32_t symbol_index{0};
  std::int32_t addend{0};
};

using SymbolAddressResolver =
    foundation::FunctionView<foundation::Expected<std::uintptr_t>(std::uint32_t symbol_index)>;

// Hardware-dependent relocation applier (Xtensa on ESP32-S3, x86_64/arm64 on HostSimulator).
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
