/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Image Loader)
 * Module: GbxKernelImageLoader
 * File:   ImageLoader.hpp
 *
 * Hardware-independent .gbx package and ELF32 loader. Enforces W^X on PT_LOAD
 * segments, trust-tier capability ceilings, ASLR/XIP placement, guard-paged
 * World1 stacks, and embedded symbol lookup without dynamic kernel allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Kernel/Abi/BinaryFormat/ExecutableImage.h"
#include "gbx/Kernel/Abi/BinaryFormat/Elf32.h"
#include "gbx/Kernel/Abi/BinaryFormat/PackageSignature.h"
#include "gbx/Kernel/Abi/Core/SystemCallGate.h"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/Architecture/AddressSpaceHardware.hpp"
#include "gbx/Kernel/Architecture/BinaryRelocator.hpp"
#include "gbx/Kernel/ImageLoader/DynamicLibraryRegistry.hpp"
#include "gbx/Kernel/MemoryManagement/FlashXipCache.hpp"
#include "gbx/Kernel/ProcessManagement/Process.hpp"
#include "gbx/MemoryManagement/PhysicalFrameAllocator.hpp"

namespace gbx::kernel::loader {

/// Optional cryptographic verifier hook implemented by Security/Keymaster (Ed25519 + SHA-256).
class IPackageSignatureVerifier {
 public:
  virtual ~IPackageSignatureVerifier() = default;

  [[nodiscard]] virtual foundation::Expected<GbxTrustTier> verify_signature(
      std::span<const std::uint8_t> signed_payload,
      const GbxPackageSignatureBlock& signature_block) const noexcept = 0;
};

/// Resolved virtual layout and trust metadata returned after loading a .gbx image.
struct LoadedImageResult {
  std::uintptr_t entry_virtual_address{0};
  std::uintptr_t code_base_virtual_address{0};
  std::uintptr_t data_base_virtual_address{0};
  std::uintptr_t stack_top_virtual_address{0};
  std::uintptr_t tls_template_virtual_address{0};
  std::size_t code_mapped_bytes{0};
  std::size_t data_mapped_bytes{0};
  std::size_t stack_size_bytes{0};
  GbxXipPlacement resolved_xip{GBX_XIP_RAM};
  GbxTrustTier trust_tier{GBX_TRUST_UNSIGNED_USER_IMAGE};
  std::uint64_t content_hash64{0};
};

/// Hardware-independent .gbx / ELF32 loader layered above ProcessManagement and
/// MemoryManagement. Enforces strict W^X on ELF PT_LOAD segments, trust-tier capability ceilings,
/// ASLR / XIP window placement, guard-paged stack allocation, and on-device backtrace symbolization.
class ImageLoader {
 public:
  ImageLoader(gbx::memory::PhysicalFrameAllocator<128>& frame_allocator,
              memory::FlashXipCache& xip_cache,
              const architecture::IAddressSpaceHardware& address_space_hw,
              const architecture::IBinaryRelocator& relocator,
              DynamicLibraryRegistry& library_registry,
              const IPackageSignatureVerifier* signature_verifier = nullptr) noexcept
      : frame_allocator_(frame_allocator),
        xip_cache_(xip_cache),
        address_space_hw_(address_space_hw),
        relocator_(relocator),
        library_registry_(library_registry),
        signature_verifier_(signature_verifier) {}

  ImageLoader(const ImageLoader&) = delete;
  ImageLoader& operator=(const ImageLoader&) = delete;

  void attach_signature_verifier(const IPackageSignatureVerifier* verifier) noexcept {
    signature_verifier_ = verifier;
  }

  /// Computes capability ceiling allowed for a given cryptographic trust tier (unsigned images
  /// never receive GBX_CAP_FLASH_SYSTEM, GBX_CAP_SYSTEM_CONTROL, or GBX_CAP_HARDWARE_INTERRUPT_BIND).
  [[nodiscard]] static constexpr GbxCapabilityMask capability_ceiling_for_trust_tier(
      GbxTrustTier tier) noexcept {
    if (tier == GBX_TRUST_SYSTEM_SIGNED) {
      return ~static_cast<GbxCapabilityMask>(0ULL);
    }
    constexpr GbxCapabilityMask kSystemOnlyCaps =
        GBX_CAP_FLASH_SYSTEM | GBX_CAP_SYSTEM_CONTROL | GBX_CAP_HARDWARE_INTERRUPT_BIND |
        GBX_CAP_VFS_RESOURCE_MANAGER | GBX_CAP_PROCESS_DEBUG;
    if (tier == GBX_TRUST_DEVICE_OWNER_SIGNED) {
      return ~static_cast<GbxCapabilityMask>(GBX_CAP_FLASH_SYSTEM | GBX_CAP_SYSTEM_CONTROL);
    }
    return ~kSystemOnlyCaps;
  }

  [[nodiscard]] foundation::Expected<GbxPackageHeader> validate_package(
      std::span<const std::uint8_t> package_bytes) const noexcept;

  /// Validates ELF32 header, target machine match via IBinaryRelocator, and strict W^X on PT_LOAD.
  [[nodiscard]] foundation::Expected<GbxElf32Header> validate_elf32(
      std::span<const std::uint8_t> elf_bytes) const noexcept;

  [[nodiscard]] foundation::Expected<GbxTrustTier> evaluate_package_trust(
      std::span<const std::uint8_t> package_bytes,
      const GbxPackageHeader& validated_header) const noexcept;

  [[nodiscard]] foundation::Expected<LoadedImageResult> load_package_into_process(
      std::span<const std::uint8_t> package_bytes, process::Process& target_process,
      const GbxSystemCallTableV1& system_calls) noexcept;

  /// Allocates a guard-paged World1 thread stack inside `target_process.address_space()`.
  [[nodiscard]] foundation::Expected<std::uintptr_t> allocate_guarded_thread_stack(
      process::Process& target_process, std::size_t requested_stack_bytes) noexcept;

  /// Resolves an instruction relative virtual offset to a human-readable function name using
  /// embedded GbxDebugSymbolEntry records for on-device crash reports.
  [[nodiscard]] foundation::Status symbolize_offset(
      std::span<const std::uint8_t> package_bytes, std::uint32_t code_rva,
      std::span<char> out_symbol_name) const noexcept;

  /// Detaches dynamic libraries and tears down loaded image mappings when a Process exits/suspends.
  void unload_process_image(process::Process& target_process) noexcept;

 private:
  gbx::memory::PhysicalFrameAllocator<128>& frame_allocator_;
  memory::FlashXipCache& xip_cache_;
  const architecture::IAddressSpaceHardware& address_space_hw_;
  const architecture::IBinaryRelocator& relocator_;
  DynamicLibraryRegistry& library_registry_;
  const IPackageSignatureVerifier* signature_verifier_{nullptr};
};

}  // namespace gbx::kernel::loader
