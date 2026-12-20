#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Status.hpp"

namespace gbx::kernel::architecture {

// Hardware coprocessor bitmask (e.g. IEEE-754 FPU + 128-bit SIMD/Vector + DSP extensions).
// Saved and restored lazily on demand rather than on every preemptive context switch.
using CoprocessorMask = std::uint32_t;
inline constexpr CoprocessorMask kCoprocessorNone = 0U;
inline constexpr CoprocessorMask kCoprocessorFloatingPoint = 1U << 0;
inline constexpr CoprocessorMask kCoprocessorVectorSimd = 1U << 1;
inline constexpr CoprocessorMask kCoprocessorDspAccumulator = 1U << 2;

class ICoprocessorContext {
 public:
  virtual ~ICoprocessorContext() = default;

  [[nodiscard]] virtual CoprocessorMask supported_coprocessors() const noexcept = 0;
  [[nodiscard]] virtual std::size_t state_size_bytes(CoprocessorMask mask) const noexcept = 0;
  [[nodiscard]] virtual std::size_t state_alignment_bytes() const noexcept = 0;

  // Disables coprocessor access for a newly scheduled thread until first touch traps into lazy swap.
  virtual void disable_for_lazy_switch() noexcept = 0;
  virtual void enable_coprocessors(CoprocessorMask mask) noexcept = 0;
  [[nodiscard]] virtual CoprocessorMask enabled_coprocessors() const noexcept = 0;

  virtual void initialize_clean_state(CoprocessorMask mask,
                                      std::span<std::uint8_t> save_area) noexcept = 0;
  virtual void save_state(CoprocessorMask mask, std::span<std::uint8_t> save_area) noexcept = 0;
  virtual void restore_state(CoprocessorMask mask,
                             std::span<const std::uint8_t> save_area) noexcept = 0;

  // Services a CoprocessorDisabled exception on `core_id`: spills previous owner's live bank (if
  // non-empty), enables `trapped_coprocessor`, and loads incoming thread's bank.
  [[nodiscard]] virtual foundation::Status handle_lazy_coprocessor_trap(
      std::uint8_t core_id, CoprocessorMask trapped_coprocessor,
      std::span<std::uint8_t> previous_owner_save_area,
      std::span<const std::uint8_t> new_owner_save_area) noexcept = 0;
};

}  // namespace gbx::kernel::architecture
