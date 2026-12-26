/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Image Loader)
 * Module: GbxKernelImageLoader
 * File:   DynamicLibraryRegistry.hpp
 *
 * Registry for shared .gbdl dynamic libraries backed by sealed read-only RX
 * VirtualMemoryObjects. Enforces dependency DAG validation, capability
 * ceilings, and bounded static attachment tables under SpinLock protection.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Kernel/Abi/BinaryFormat/DynamicLibrary.h"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/FixedVector.hpp"
#include "gbx/Foundation/IntrusiveList.hpp"
#include "gbx/Foundation/ReferenceCounted.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Kernel/Architecture/BinaryRelocator.hpp"
#include "gbx/Kernel/MemoryManagement/FlashXipCache.hpp"
#include "gbx/Kernel/MemoryManagement/VirtualMemoryObject.hpp"
#include "gbx/Kernel/ProcessManagement/KernelObject.hpp"
#include "gbx/Kernel/ProcessManagement/Process.hpp"
#include "gbx/MemoryManagement/PhysicalFrameAllocator.hpp"

namespace gbx::kernel::loader {

struct LoadedLibraryListTag {};

/// System-wide shared .gbdl image residing in a single sealed read-only RX VirtualMemoryObject
/// mapped into multiple Process AddressSpaces without duplicating code pages.
class LoadedDynamicLibrary : public process::KernelObject,
                             public foundation::IntrusiveListNode<LoadedLibraryListTag> {
 public:
  LoadedDynamicLibrary(GbxKernelObjectId object_id, const GbxDynamicLibraryHeader& header,
                       foundation::ReferencePointer<memory::VirtualMemoryObject> shared_code_vmo)
      noexcept
      : KernelObject(object_id, GBX_OBJ_DYNAMIC_LIBRARY),
        header_(header),
        shared_code_vmo_(std::move(shared_code_vmo)) {}

  [[nodiscard]] const GbxDynamicLibraryHeader& header() const noexcept { return header_; }
  [[nodiscard]] std::string_view library_id() const noexcept { return header_.library_id; }
  [[nodiscard]] std::uint64_t content_hash64() const noexcept { return header_.content_hash64; }
  [[nodiscard]] GbxXipPlacement active_xip() const noexcept { return active_xip_; }
  void set_active_xip(GbxXipPlacement placement) noexcept { active_xip_ = placement; }

  [[nodiscard]] const foundation::ReferencePointer<memory::VirtualMemoryObject>&
  shared_code_vmo() const noexcept {
    return shared_code_vmo_;
  }

  [[nodiscard]] std::uint32_t attached_process_count() const noexcept {
    return attached_processes_;
  }
  void increment_attached_processes() noexcept { ++attached_processes_; }
  void decrement_attached_processes() noexcept {
    if (attached_processes_ > 0) {
      --attached_processes_;
    }
  }

  [[nodiscard]] foundation::Expected<GbxExportedSymbol> find_export_by_ordinal(
      std::uint32_t ordinal) const noexcept;
  [[nodiscard]] foundation::Expected<GbxExportedSymbol> find_export_by_hash(
      std::uint64_t symbol_hash64) const noexcept;

  [[nodiscard]] bool satisfies_version(const GbxSemanticVersion& required) const noexcept {
    return header_.library_version.major == required.major &&
           header_.library_version.minor >= required.minor &&
           header_.library_version.min_compatible_minor <= required.minor;
  }

  void destroy_self() noexcept override;

 private:
  GbxDynamicLibraryHeader header_{};
  foundation::ReferencePointer<memory::VirtualMemoryObject> shared_code_vmo_{};
  const GbxExportedSymbol* exports_table_{nullptr};
  std::size_t export_count_{0};
  std::uint32_t attached_processes_{0};
  GbxXipPlacement active_xip_{GBX_XIP_RAM};
};

/// Loader-side tracking record binding a ProcessId to its mapped .gbdl libraries.
/// Stored inside DynamicLibraryRegistry so Process remains decoupled from .gbdl state.
struct ProcessLibraryAttachment {
  GbxProcessId process_id{0};
  GbxHandle process_library_handle{GBX_HANDLE_INVALID};
  foundation::ReferencePointer<LoadedDynamicLibrary> library{};
  foundation::ReferencePointer<memory::VirtualMemoryObject> private_data_vmo{};
  std::uintptr_t mapped_code_vaddr{0};
  std::uintptr_t mapped_data_vaddr{0};
  std::uint32_t local_refcount{1};
};

/// Hardware-independent .gbdl manager: deduplicates sealed RX code VMOs, validates dependency DAG
/// (rejecting cycles or depth > kMaxDependencyDepth), enforces capability ceilings, and delegates
/// CPU-specific relocations strictly to IBinaryRelocator.
class DynamicLibraryRegistry {
 public:
  static constexpr std::size_t kMaxDependencyDepth = 8;
  static constexpr std::size_t kMaxProcessAttachments = 64;

  DynamicLibraryRegistry(gbx::memory::PhysicalFrameAllocator<128>& frame_allocator,
                         memory::FlashXipCache& xip_cache,
                         const architecture::IBinaryRelocator& relocator) noexcept
      : frame_allocator_(frame_allocator), xip_cache_(xip_cache), relocator_(relocator) {}
  DynamicLibraryRegistry(const DynamicLibraryRegistry&) = delete;
  DynamicLibraryRegistry& operator=(const DynamicLibraryRegistry&) = delete;

  [[nodiscard]] foundation::Expected<GbxDynamicLibraryHeader> validate_library_image(
      std::span<const std::uint8_t> gbdl_bytes) const noexcept;

  [[nodiscard]] foundation::Expected<foundation::ReferencePointer<LoadedDynamicLibrary>>
  register_library_image(std::span<const std::uint8_t> gbdl_bytes) noexcept;

  [[nodiscard]] foundation::Expected<GbxHandle> load_into_process(
      process::Process& target_process, std::string_view library_id,
      const GbxSemanticVersion& min_version) noexcept;

  [[nodiscard]] foundation::Expected<std::uintptr_t> resolve_symbol(
      GbxProcessId process_id, GbxHandle library_handle, std::uint32_t ordinal,
      std::uint64_t symbol_hash64) const noexcept;

  [[nodiscard]] foundation::Expected<GbxLoadedLibraryInfo> query_library_info(
      GbxProcessId process_id, GbxHandle library_handle) const noexcept;

  [[nodiscard]] std::size_t enumerate_process_libraries(
      GbxProcessId process_id, std::span<GbxLoadedLibraryInfo> out_infos) const noexcept;

  [[nodiscard]] foundation::Status unload_from_process(process::Process& target_process,
                                                       GbxHandle library_handle) noexcept;

  /// Called when a Process exits, suspends to SD, or faults to release its library references cleanly.
  void detach_all_for_process(GbxProcessId process_id) noexcept;

  /// Reclaims cached LoadedDynamicLibrary images with zero active process attachments under OOM.
  [[nodiscard]] std::size_t evict_unreferenced_libraries() noexcept;

  [[nodiscard]] std::size_t loaded_library_count() const noexcept {
    foundation::ScopedLock guard(lock_);
    return loaded_libraries_.size();
  }

 private:
  mutable foundation::SpinLock lock_{};
  gbx::memory::PhysicalFrameAllocator<128>& frame_allocator_;
  memory::FlashXipCache& xip_cache_;
  const architecture::IBinaryRelocator& relocator_;
  foundation::IntrusiveList<LoadedDynamicLibrary, LoadedLibraryListTag> loaded_libraries_{};
  foundation::FixedVector<ProcessLibraryAttachment, kMaxProcessAttachments> attachments_{};
};

}  // namespace gbx::kernel::loader
