#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "gbx/Kernel/Abi/MemoryManagement/MemoryTypes.h"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"

namespace gbx::memory {

// Real O(1) Two-Level Segregated Fit (TLSF) allocator interface for isolated per-app PSRAM arenas.
// Supports immediate coalescing on free, hard manifest quota enforcement, fragmentation telemetry,
// and O(1) arena teardown when a World1 process exits or faults.
class TlsfAllocator {
 public:
  static constexpr std::size_t kFirstLevelIndexCount = 24;   // Up to 16 MB arenas
  static constexpr std::size_t kSecondLevelIndexLog2 = 4;    // 16 linear subdivisions per FL
  static constexpr std::size_t kSecondLevelIndexCount = 1U << kSecondLevelIndexLog2;
  static constexpr std::size_t kMinimumAlignment = 8;

  TlsfAllocator() noexcept = default;
  TlsfAllocator(const TlsfAllocator&) = delete;
  TlsfAllocator& operator=(const TlsfAllocator&) = delete;

  [[nodiscard]] foundation::Status initialize(std::uint8_t* initial_pool, std::size_t pool_bytes,
                                              std::size_t hard_quota_bytes) noexcept;
  [[nodiscard]] foundation::Status add_memory_pool(std::uint8_t* pool,
                                                   std::size_t pool_bytes) noexcept;

  [[nodiscard]] void* allocate(std::size_t bytes,
                               std::size_t alignment = kMinimumAlignment) noexcept;
  [[nodiscard]] void* reallocate(void* ptr, std::size_t new_bytes) noexcept;
  [[nodiscard]] foundation::Status deallocate(void* ptr) noexcept;

  // Resets all metadata in O(1); underlying 64 KB frames are reclaimed by PhysicalFrameAllocator.
  void revoke_all() noexcept;

  [[nodiscard]] GbxHeapStats stats() const noexcept;
  [[nodiscard]] foundation::Status verify_integrity() const noexcept;

 private:
  struct BlockHeader {
    BlockHeader* prev_physical{nullptr};
    std::size_t size_and_flags{0};  // Bit 0: block is free, Bit 1: prev physical is free
    BlockHeader* next_free{nullptr};
    BlockHeader* prev_free{nullptr};
  };

  mutable foundation::SpinLock lock_{};
  std::uint32_t first_level_bitmap_{0};
  std::array<std::uint32_t, kFirstLevelIndexCount> second_level_bitmaps_{};
  std::array<std::array<BlockHeader*, kSecondLevelIndexCount>, kFirstLevelIndexCount> blocks_{};
  GbxHeapStats stats_{sizeof(GbxHeapStats), 0, 0, 0, 0, 0, 0, 0};
};

}  // namespace gbx::memory
