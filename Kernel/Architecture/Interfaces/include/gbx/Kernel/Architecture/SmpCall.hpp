#pragma once

#include <cstddef>
#include <cstdint>

#include "gbx/Foundation/Function.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::kernel::architecture {

using CoreAffinityBitMask = std::uint32_t;
inline constexpr CoreAffinityBitMask kAllOnlineCoresBitMask = 0xFFFFFFFFU;

enum class ShootdownTargetKind : std::uint8_t {
  InstructionCacheRange = 0,
  DataCacheRange = 1,
  ExternalMmuRange = 2,
  WorldProtectionPermissions = 3,
  FullAddressSpace = 4,
};

struct SmpShootdownRequest {
  ShootdownTargetKind kind{ShootdownTargetKind::ExternalMmuRange};
  std::uint32_t address_space_id{0};
  std::uintptr_t virtual_start{0};
  std::size_t length_bytes{0};
};

struct SmpCoordinatorStatistics {
  std::uint64_t cross_core_sync_calls{0};
  std::uint64_t mmu_and_cache_shootdowns{0};
  std::uint64_t flash_xip_park_operations{0};
  std::uint32_t peak_ack_latency_cycles{0};
};

// Synchronous cross-core execution coordinator (used for secondary core bringup, ICACHE/DCACHE/MMU
// shootdowns when unmapping or updating .gbdl/.gbx code pages, and parking Core 1 in IRAM while
// Core 0 erases/programs internal SPI Flash).
class ISmpCoordinator {
 public:
  using SecondaryCoreEntryFn = void (*)(std::uintptr_t argument) noexcept;

  virtual ~ISmpCoordinator() = default;

  [[nodiscard]] virtual std::uint32_t online_core_count() const noexcept = 0;
  [[nodiscard]] virtual bool is_core_online(std::uint8_t core_id) const noexcept = 0;

  [[nodiscard]] virtual foundation::Status boot_secondary_core(
      std::uint8_t core_id, SecondaryCoreEntryFn entry_fn, std::uintptr_t stack_top,
      std::uintptr_t argument) noexcept = 0;

  // Executes `fn` synchronously on `target_core` and blocks until completion acknowledgment.
  [[nodiscard]] virtual foundation::Status call_sync_on_core(
      std::uint8_t target_core, foundation::FunctionView<void()> fn) noexcept = 0;

  // Broadcasts `fn` to all online cores except caller and waits for barrier completion.
  [[nodiscard]] virtual foundation::Status broadcast_sync_other_cores(
      foundation::FunctionView<void()> fn) noexcept = 0;

  // Executes a synchronous MMU / PMS / ICACHE shootdown across `target_cores`.
  [[nodiscard]] virtual foundation::Status execute_shootdown(
      CoreAffinityBitMask target_cores, const SmpShootdownRequest& request) noexcept = 0;

  // Parks non-calling cores inside internal SRAM spin-wait so internal SPI Flash writes/erases
  // cannot collide with concurrent Flash XIP instruction fetches.
  [[nodiscard]] virtual foundation::Status park_other_cores_for_flash_write() noexcept = 0;
  virtual void resume_parked_cores() noexcept = 0;

  [[nodiscard]] virtual SmpCoordinatorStatistics statistics() const noexcept = 0;
};

}  // namespace gbx::kernel::architecture
