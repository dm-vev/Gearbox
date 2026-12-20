#pragma once

#include <cstddef>
#include <new>
#include <utility>

#include "gbx/MemoryManagement/SlabCache.hpp"

namespace gbx::memory {

// Typed deterministic SRAM object pool for KernelObjects (Process, Thread, Channel, VirtualNode)
// with zero fragmentation, high-watermark telemetry, and explicit lifetime destruction.
template <typename T, std::size_t Capacity>
class KernelObjectPool {
 public:
  static constexpr std::size_t kAlignedSlotSize =
      ((sizeof(T) + alignof(std::max_align_t) - 1) / alignof(std::max_align_t)) *
      alignof(std::max_align_t);

  KernelObjectPool() noexcept = default;
  KernelObjectPool(const KernelObjectPool&) = delete;
  KernelObjectPool& operator=(const KernelObjectPool&) = delete;

  template <typename... Args>
  [[nodiscard]] T* create(Args&&... args) noexcept {
    void* raw = slab_.allocate();
    if (raw == nullptr) {
      return nullptr;
    }
    return ::new (raw) T(std::forward<Args>(args)...);
  }

  [[nodiscard]] foundation::Status destroy(T* instance) noexcept {
    if (instance == nullptr || !slab_.owns(instance)) {
      return foundation::StatusCode::InvalidArgument;
    }
    instance->~T();
    return slab_.deallocate(instance);
  }

  [[nodiscard]] SlabCacheTelemetry telemetry() const noexcept { return slab_.telemetry(); }

 private:
  SlabCache<kAlignedSlotSize, Capacity> slab_{};
};

// Multi-size-class World0 SRAM general slab allocator (32B .. 2048B, zero unbounded heap).
class KernelSlabAllocator {
 public:
  KernelSlabAllocator() noexcept = default;
  KernelSlabAllocator(const KernelSlabAllocator&) = delete;
  KernelSlabAllocator& operator=(const KernelSlabAllocator&) = delete;

  [[nodiscard]] void* allocate_bytes(std::size_t bytes) noexcept {
    if (bytes == 0) return nullptr;
    if (bytes <= 32) return slab32_.allocate();
    if (bytes <= 64) return slab64_.allocate();
    if (bytes <= 128) return slab128_.allocate();
    if (bytes <= 256) return slab256_.allocate();
    if (bytes <= 512) return slab512_.allocate();
    if (bytes <= 1024) return slab1024_.allocate();
    if (bytes <= 2048) return slab2048_.allocate();
    return nullptr;
  }

  [[nodiscard]] foundation::Status deallocate_bytes(void* ptr) noexcept {
    if (ptr == nullptr) return foundation::StatusCode::InvalidArgument;
    if (slab32_.owns(ptr)) return slab32_.deallocate(ptr);
    if (slab64_.owns(ptr)) return slab64_.deallocate(ptr);
    if (slab128_.owns(ptr)) return slab128_.deallocate(ptr);
    if (slab256_.owns(ptr)) return slab256_.deallocate(ptr);
    if (slab512_.owns(ptr)) return slab512_.deallocate(ptr);
    if (slab1024_.owns(ptr)) return slab1024_.deallocate(ptr);
    if (slab2048_.owns(ptr)) return slab2048_.deallocate(ptr);
    return foundation::StatusCode::OutOfRange;
  }

 private:
  SlabCache<32, 256> slab32_{};
  SlabCache<64, 256> slab64_{};
  SlabCache<128, 128> slab128_{};
  SlabCache<256, 64> slab256_{};
  SlabCache<512, 32> slab512_{};
  SlabCache<1024, 16> slab1024_{};
  SlabCache<2048, 8> slab2048_{};
};

}  // namespace gbx::memory
