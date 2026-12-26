/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Memory Management)
 * Module: GbxKernelMemory
 * File:   MemoryManager.hpp
 *
 * Hardware-independent memory orchestrator managing physical frames, VMO
 * lifecycle, Copy-on-Write cloning, sealing, DMA pinning quotas, W^X/ASLR
 * mapping, demand-paging faults, and the 3-stage OOM reclamation pipeline.
 */

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "gbx/Kernel/Abi/Core/CrashReport.h"
#include "gbx/Kernel/Abi/Core/SystemInfo.h"
#include "gbx/Kernel/Abi/MemoryManagement/MemoryOperations.h"
#include "gbx/Kernel/Abi/MemoryManagement/MemoryTypes.h"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Kernel/Architecture/AddressSpaceHardware.hpp"
#include "gbx/Kernel/MemoryManagement/AddressSpace.hpp"
#include "gbx/Kernel/MemoryManagement/FlashXipCache.hpp"
#include "gbx/Kernel/MemoryManagement/MemoryPager.hpp"
#include "gbx/Kernel/MemoryManagement/VirtualMemoryObject.hpp"
#include "gbx/MemoryManagement/PhysicalFrameAllocator.hpp"

namespace gbx::kernel::memory {

struct PageFaultContext {
  GbxProcessId process_id{0};
  GbxThreadId thread_id{0};
  std::uintptr_t fault_address{0};
  GbxMemoryProtection attempted_access{GBX_MEM_PROT_NONE};
};

/// Downward-decoupled hook implemented by ProcessManagement::CheckpointManager so MemoryManager
/// can drive Stage 2 (app cache-trim signal) and Stage 3 (LRU Process SD checkpointing) without
/// introducing an upward dependency from MemoryManagement onto ProcessManagement.
class IOomReclamationDelegate {
 public:
  virtual ~IOomReclamationDelegate() = default;

  /// Stage 2: Signals World1 processes to trim decommittable caches (map tiles, decoded images).
  /// Returns the number of processes signaled.
  [[nodiscard]] virtual std::size_t broadcast_cache_trim_signal(
      GbxMemoryPressureLevel level, std::size_t target_reclaim_bytes) noexcept = 0;

  /// Stage 3: Selects the least-recently-used background Process and checkpoints it to
  /// /sd/sys/state/<app_id>.chk, returning the number of PSRAM bytes reclaimed.
  [[nodiscard]] virtual foundation::Expected<std::size_t> checkpoint_lru_process_to_sd(
      std::size_t target_reclaim_bytes) noexcept = 0;
};

struct DmaPinGlobalLimits {
  std::size_t max_system_pinned_bytes{2U * 1024U * 1024U};
  std::size_t default_process_pinned_bytes{512U * 1024U};
  std::size_t minimum_dma_alignment_bytes{4};
};

/// Hardware-independent MemoryManager orchestrating physical frames, VMO creation, Copy-on-Write
/// (`clone_cow`), shared memory sealing, DMA scatter-gather pinning quotas, W^X & ASLR address
/// space placement, demand-paging, and 3-stage OOM reclamation.
class MemoryManager {
 public:
  MemoryManager(gbx::memory::PhysicalFrameAllocator<128>& ram_frames,
                FlashXipCache& xip_cache,
                architecture::IAddressSpaceHardware& address_space_hw) noexcept
      : ram_frames_(ram_frames), xip_cache_(xip_cache), address_space_hw_(address_space_hw) {}
  MemoryManager(const MemoryManager&) = delete;
  MemoryManager& operator=(const MemoryManager&) = delete;

  void register_oom_delegate(IOomReclamationDelegate* delegate) noexcept {
    oom_delegate_.store(delegate, std::memory_order_release);
  }

  void configure_dma_pin_limits(const DmaPinGlobalLimits& limits) noexcept {
    foundation::ScopedLock guard(lock_);
    dma_limits_ = limits;
  }

  [[nodiscard]] GbxMemoryGeometry geometry() const noexcept {
    return address_space_hw_.memory_geometry();
  }

  [[nodiscard]] gbx::memory::PhysicalFrameAllocator<128>& frame_allocator() noexcept {
    return ram_frames_;
  }
  [[nodiscard]] FlashXipCache& flash_xip_cache() noexcept { return xip_cache_; }
  [[nodiscard]] PageFrameReclaimer& page_reclaimer() noexcept { return page_reclaimer_; }

  /// Allocates `frame_count` physical frames, automatically triggering the 3-stage OOM ladder if
  /// free external RAM frames fall below `frame_count`.
  [[nodiscard]] foundation::Expected<gbx::memory::PhysicalFrame> allocate_frames_with_reclaim(
      std::size_t frame_count = 1) noexcept;

  [[nodiscard]] foundation::Expected<foundation::ReferencePointer<VirtualMemoryObject>>
  create_memory_object(const GbxMemoryObjectCreateOptions& options) noexcept;

  [[nodiscard]] foundation::Expected<foundation::ReferencePointer<VirtualMemoryObject>>
  create_slice(VirtualMemoryObject& parent, std::size_t offset_bytes,
               std::size_t length_bytes) noexcept;

  [[nodiscard]] foundation::Expected<foundation::ReferencePointer<VirtualMemoryObject>> clone_cow(
      VirtualMemoryObject& source, std::size_t offset_bytes, std::size_t length_bytes) noexcept;

  [[nodiscard]] foundation::Status seal_memory_object(
      VirtualMemoryObject& object,
      GbxMemorySealFlags seal_flags = GBX_MEM_SEAL_ALL_IMMUTABLE) noexcept;

  [[nodiscard]] foundation::Expected<GbxDmaPinInfo> pin_memory_object_for_dma(
      VirtualMemoryObject& object, const GbxDmaPinRequest& request,
      std::size_t process_pin_limit_bytes, std::size_t& in_out_process_pinned_bytes) noexcept;

  [[nodiscard]] foundation::Status unpin_memory_object_for_dma(
      VirtualMemoryObject& object, std::size_t released_bytes,
      std::size_t& in_out_process_pinned_bytes) noexcept;

  /// Enforces W^X, VMO seals, guard-page gaps, and ASLR or fixed-window virtual range placement.
  [[nodiscard]] foundation::Expected<std::uintptr_t> map_into_address_space(
      AddressSpace& target_space, VirtualMemoryObject& object, VirtualMemoryRegion& region_slot,
      const GbxMemoryMapRequest& request) noexcept;

  [[nodiscard]] foundation::Status protect_in_address_space(
      AddressSpace& target_space, std::uintptr_t virtual_start, std::size_t length_bytes,
      GbxMemoryProtection new_protection) noexcept;

  [[nodiscard]] foundation::Status execute_commit_operation(
      VirtualMemoryObject& object, const GbxMemoryCommitRequest& request) noexcept;

  [[nodiscard]] GbxMemoryPressureLevel evaluate_memory_pressure() const noexcept;

  /// Executes the deterministic 3-stage OOM reclamation pipeline until `target_free_frames` are
  /// available (Stage 1 reclaimer, Stage 2 cache-trim signal, Stage 3 LRU checkpointing).
  [[nodiscard]] foundation::Expected<GbxOomReclaimReport> reclaim_under_oom_pressure(
      std::size_t target_free_frames) noexcept;

  /// Resolves CoW write faults and IMemoryPager demand-commits, or classifies fatal access faults
  /// (guard-page stack overflow, W^X violation, unmapped pointer).
  [[nodiscard]] foundation::Expected<GbxFaultReason> handle_page_fault(
      AddressSpace& address_space, const PageFaultContext& fault) noexcept;

  [[nodiscard]] GbxMemoryStats query_memory_stats(std::uint32_t sram_free_bytes,
                                                  std::uint32_t sram_slab_used_bytes) const noexcept;

 private:
  [[nodiscard]] foundation::Status resolve_copy_on_write_fault(
      AddressSpace& address_space, VirtualMemoryRegion& region,
      std::uintptr_t fault_address) noexcept;

  mutable foundation::SpinLock lock_{};
  gbx::memory::PhysicalFrameAllocator<128>& ram_frames_;
  FlashXipCache& xip_cache_;
  architecture::IAddressSpaceHardware& address_space_hw_;
  PageFrameReclaimer page_reclaimer_{};
  std::atomic<IOomReclamationDelegate*> oom_delegate_{nullptr};
  DmaPinGlobalLimits dma_limits_{};
  std::size_t system_pinned_dma_bytes_{0};
  std::atomic<GbxKernelObjectId> next_object_id_{1};
};

}  // namespace gbx::kernel::memory
