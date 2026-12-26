/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSystem
 * File:   DynamicLibrary.hpp
 *
 * Layer 2 process, thread, clock, event loop, and shared-memory API header for dynamic library.
 * Primary types: LibraryVersion, LibraryCodePlacement, ExportSymbolKind, LoadedLibraryInfo.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Hash.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::system {

// Semantic version tuple for `.gbdl` Gearbox6 shared libraries with minor-compatibility floor.
struct LibraryVersion {
  std::uint16_t major{0};
  std::uint16_t minor{0};
  std::uint16_t patch{0};
  std::uint16_t min_compatible_minor{0};

  [[nodiscard]] static constexpr LibraryVersion any() noexcept {
    return LibraryVersion{0, 0, 0, 0};
  }

  [[nodiscard]] static constexpr LibraryVersion exact(std::uint16_t ver_major,
                                                      std::uint16_t ver_minor,
                                                      std::uint16_t ver_patch = 0) noexcept {
    return LibraryVersion{ver_major, ver_minor, ver_patch, ver_minor};
  }

  [[nodiscard]] constexpr bool is_any() const noexcept {
    return major == 0U && minor == 0U && patch == 0U;
  }

  // Returns true if this loaded provider version satisfies `minimum_required`.
  [[nodiscard]] constexpr bool satisfies(LibraryVersion minimum_required) const noexcept {
    if (minimum_required.is_any()) {
      return true;
    }
    if (major != minimum_required.major) {
      return false;
    }
    if (minor < minimum_required.minor) {
      return false;
    }
    if (minimum_required.minor < min_compatible_minor) {
      return false;
    }
    return (minor > minimum_required.minor) || (patch >= minimum_required.patch);
  }

  [[nodiscard]] constexpr std::strong_ordering operator<=>(
      const LibraryVersion& other) const noexcept {
    if (const auto cmp = (major <=> other.major); cmp != 0) return cmp;
    if (const auto cmp = (minor <=> other.minor); cmp != 0) return cmp;
    return patch <=> other.patch;
  }

  [[nodiscard]] constexpr bool operator==(const LibraryVersion& other) const noexcept {
    return (*this <=> other) == 0;
  }
};

// Execute-in-Place code backing policy matching `GbxXipPlacement` (`MemoryTypes.h`).
enum class LibraryCodePlacement : std::uint8_t {
  PsramXipZeroFlashWear = 0,
  FlashXipLruCache = 1,
  AutomaticPolicy = 2,
};

// Exported symbol classification matching `GbxSymbolKind` (`DynamicLibrary.h`).
enum class ExportSymbolKind : std::uint8_t {
  Function = 1,
  Data = 2,
  VirtualTable = 3,
};

struct LoadedLibraryInfo {
  static constexpr std::size_t kMaxLibraryIdBytes = 31;

  KernelObjectId object_id{};
  foundation::StaticString<kMaxLibraryIdBytes> library_id{};
  LibraryVersion version{};
  std::uint64_t content_hash64{0};
  std::uintptr_t code_base_address{0};
  std::uintptr_t data_base_address{0};
  std::uint32_t code_size_bytes{0};
  std::uint32_t private_data_bytes{0};
  std::uint32_t shared_process_refcount{0};
  LibraryCodePlacement active_xip_placement{LibraryCodePlacement::PsramXipZeroFlashWear};
};

// Move-only RAII loader and symbol resolver for Gearbox6 `.gbdl` position-independent shared
// libraries (sharing XIP read-execute code frames across World1 processes with per-process
// private read-write GOT/.data/.bss).
class DynamicLibrary {
 public:
  DynamicLibrary() noexcept = default;
  explicit DynamicLibrary(DescriptorHandle library_handle) noexcept
      : handle_(std::move(library_handle)) {}

  DynamicLibrary(const DynamicLibrary&) = delete;
  DynamicLibrary& operator=(const DynamicLibrary&) = delete;

  DynamicLibrary(DynamicLibrary&& other) noexcept : handle_(std::move(other.handle_)) {}

  DynamicLibrary& operator=(DynamicLibrary&& other) noexcept {
    if (this != &other) {
      (void)unload();
      handle_ = std::move(other.handle_);
    }
    return *this;
  }

  ~DynamicLibrary() noexcept { (void)unload(); }

  // Loads (or increments the process reference count of) a `.gbdl` shared library by logical ID
  // (e.g. `"gbx.Api.Graphics"`) or canonical VFS path, enforcing `min_version` and preferred XIP
  // `placement` (`GBX_SYSCALL_LIBRARY_LOAD`).
  [[nodiscard]] static foundation::Expected<DynamicLibrary> load(
      std::string_view library_name_or_path,
      LibraryVersion min_version = LibraryVersion::any(),
      LibraryCodePlacement placement = LibraryCodePlacement::AutomaticPolicy) noexcept;

  // Loads a `.gbdl` shared library directly from an already-opened read/execute VFS file handle.
  [[nodiscard]] static foundation::Expected<DynamicLibrary> load_from_file(
      BorrowedHandle open_library_file,
      LibraryVersion min_version = LibraryVersion::any(),
      LibraryCodePlacement placement = LibraryCodePlacement::AutomaticPolicy) noexcept;

  // Enumerates all `.gbdl` libraries currently mapped into the calling process's AddressSpace.
  [[nodiscard]] static foundation::Expected<std::size_t> enumerate_loaded_libraries(
      std::span<LoadedLibraryInfo> out_libraries) noexcept;

  [[nodiscard]] bool is_valid() const noexcept { return handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_valid(); }
  [[nodiscard]] BorrowedHandle handle() const noexcept { return handle_.borrow(); }

  // Releases ownership of the underlying kernel library handle without unloading it from the
  // calling process's AddressSpace.
  [[nodiscard]] DescriptorHandle release_handle() noexcept { return std::move(handle_); }

  // Resolves an exported symbol's virtual address by UTF-8 symbol name (hashed via 64-bit FNV-1a).
  [[nodiscard]] foundation::Expected<std::uintptr_t> resolve_symbol_by_name(
      std::string_view symbol_name) const noexcept;

  // Resolves an exported symbol's virtual address by stable 1-based export ordinal.
  [[nodiscard]] foundation::Expected<std::uintptr_t> resolve_symbol_by_ordinal(
      std::uint32_t export_ordinal) const noexcept;

  // Type-safe C++20 symbol resolver by name supporting function pointers, `const` rodata pointers,
  // and per-process mutable `.data`/`.bss` object pointers (zero RTTI, zero exceptions).
  template <typename TypedPointer>
  requires(std::is_pointer_v<TypedPointer>)
  [[nodiscard]] foundation::Expected<TypedPointer> resolve_typed(
      std::string_view symbol_name) const noexcept {
    const auto addr_res = resolve_symbol_by_name(symbol_name);
    if (!addr_res.has_value()) {
      return foundation::unexpected(addr_res.error());
    }
    if (addr_res.value() == 0U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::SymbolNotFound});
    }
    return reinterpret_cast<TypedPointer>(addr_res.value());
  }

  // Type-safe C++20 symbol resolver by stable 1-based export ordinal supporting function pointers,
  // `const` rodata pointers, and per-process mutable `.data`/`.bss` object pointers.
  template <typename TypedPointer>
  requires(std::is_pointer_v<TypedPointer>)
  [[nodiscard]] foundation::Expected<TypedPointer> resolve_typed(
      std::uint32_t export_ordinal) const noexcept {
    if (export_ordinal == 0U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const auto addr_res = resolve_symbol_by_ordinal(export_ordinal);
    if (!addr_res.has_value()) {
      return foundation::unexpected(addr_res.error());
    }
    if (addr_res.value() == 0U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::SymbolNotFound});
    }
    return reinterpret_cast<TypedPointer>(addr_res.value());
  }

  [[nodiscard]] foundation::Expected<LoadedLibraryInfo> library_info() const noexcept;

  // Runs module finalizers (when process refcount reaches zero) and unmaps private GOT/.data.
  foundation::Status unload() noexcept {
    if (!handle_.is_valid()) {
      return foundation::Status::ok();
    }
    const RawHandleValue raw = handle_.release();
    return unload_raw_library(raw);
  }

 private:
  [[nodiscard]] static foundation::Status unload_raw_library(RawHandleValue raw_handle) noexcept;

  DescriptorHandle handle_{};
};

static_assert(LibraryVersion{1, 3, 0, 1}.satisfies(LibraryVersion::exact(1, 2, 0)));
static_assert(!LibraryVersion{2, 0, 0, 0}.satisfies(LibraryVersion::exact(1, 2, 0)));

}  // namespace gbx::api::system
