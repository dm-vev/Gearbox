/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel Image Loader (World0)
 * Module: GbxKernelImageLoader
 * File:   GbxImageLoader.hpp
 *
 * Hardware-independent .gbx ELF32 loader with manifest quota parsing, W^X checks,
 * relocator application, syscall table binding, and O(1) fault teardown.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/Abi/BinaryFormat/Elf32.h"
#include "gbx/Kernel/Abi/BinaryFormat/ExecutableImage.h"
#include "gbx/Kernel/Abi/Core/Capabilities.h"
#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/SystemCallGate.h"
#include "gbx/Kernel/Architecture/BinaryRelocator.hpp"
#include "gbx/Kernel/ImageLoader/ElfSegmentValidator.hpp"
#include "gbx/Kernel/MemoryManagement/PsramPoolManager.hpp"

namespace gbx::kernel::loader
{

// Portable hook decoupling Kernel/ImageLoader from concrete SoC MMU/PMS realizations.
struct XipMmuBridge
{
    void* context{nullptr};
    foundation::Status (*mapSegment)(void* ctx, GbxProcessId ownerId, std::uint64_t packageHash64,
                                     std::uint16_t pageIndex, std::uint16_t backingPageNumber,
                                     std::uintptr_t virtualBase, std::size_t sizeBytes,
                                     GbxXipPlacement placement,
                                     GbxMemoryProtection protection) noexcept {nullptr};
    void (*evictOwner)(void* ctx, GbxProcessId ownerId) noexcept {nullptr};
    void (*flushCaches)(void* ctx, bool flushInstruction, bool flushData) noexcept {nullptr};
};

struct ParsedAppManifest
{
    foundation::StaticString<31U> appId{};
    std::uint32_t psramQuotaBytes{65536U};
    std::uint32_t stackBytes{8192U};
    std::uint8_t capabilityTokenCount{0U};
    GbxCapabilityMask capabilities{GBX_CAP_NONE};
    GbxXipPlacement preferredXip{GBX_XIP_RAM};
};

// Injectable storage reader for `/sd/apps/<id>/app.gbx` and `/sd/apps/<id>/manifest.json`.
struct ImageStorageReader
{
    void* context{nullptr};
    foundation::Expected<std::size_t> (*readFile)(void* ctx, std::string_view path,
                                                  std::span<std::uint8_t> outBuffer) noexcept {
        nullptr};
};

using AppLaunchFn = std::int32_t (*)(std::uintptr_t entryAddress,
                                     const GbxSystemCallTableV1* syscallTable,
                                     GbxProcessId processId, GbxHandle bootstrapChannel) noexcept;

struct LoadedGbxInstance
{
    GbxProcessId processId{0U};
    foundation::StaticString<31U> appId{};
    std::uintptr_t entryVirtualAddress{0U};
    std::uintptr_t codeVirtualBase{0U};
    std::uintptr_t dataVirtualBase{0U};
    std::size_t codeBytes{0U};
    std::size_t dataBytes{0U};
    std::size_t mmuSlotsMapped{0U};
    GbxCapabilityMask effectiveCapabilities{GBX_CAP_NONE};
    std::uint64_t contentHash64{0ULL};
    GbxSystemCallTableV1 boundSyscallTable{};
    bool active{false};
};

// Hardware-independent .gbx ELF32 loader reading `/sd/apps/<id>/app.gbx` + `manifest.json`,
// validating package CRC/ABI and ELF32 W^X segments, mapping segments via XipMmuBridge,
// applying IBinaryRelocator relocations, binding GbxSystemCallTableV1, launching gbx_app_main,
// and performing O(1) fault teardown.
class GbxImageLoader
{
public:
    static constexpr std::size_t kMaxLoadedApps = 8U;
    static constexpr std::size_t kManifestScratchBytes = 2048U;
    static constexpr std::size_t kMaxSegments = 8U;
    static constexpr std::uintptr_t kDefaultCodeWindowBase = 0x42400000U;
    static constexpr std::size_t kDefaultMmuPageBytes = 65536U;

    GbxImageLoader(const XipMmuBridge& mmuBridge, const architecture::IBinaryRelocator& relocator,
                   memory::PsramPoolManager& psramPool,
                   std::uintptr_t codeWindowBase = kDefaultCodeWindowBase) noexcept;

    [[nodiscard]] static foundation::Expected<ParsedAppManifest>
    ParseManifestJson(std::string_view jsonText) noexcept;

    [[nodiscard]] foundation::Expected<LoadedGbxInstance>
    LoadFromSd(std::string_view appId, GbxProcessId processId, GbxHandle bootstrapChannel,
               const ImageStorageReader& storage, std::span<std::uint8_t> imageScratch,
               std::span<char> manifestScratch, const GbxSystemCallTableV1& syscallTable,
               GbxCapabilityMask allowedCeiling,
               std::span<const architecture::RelocationEntry> relocations,
               AppLaunchFn entryTrampoline, std::int32_t& outExitCode,
               std::uint64_t nowTick) noexcept;

    [[nodiscard]] foundation::Expected<LoadedGbxInstance>
    LoadPackageBytes(std::string_view appId, GbxProcessId processId,
                     std::span<const std::uint8_t> packageBytes, const ParsedAppManifest& manifest,
                     const GbxSystemCallTableV1& syscallTable, GbxCapabilityMask allowedCeiling,
                     std::span<const architecture::RelocationEntry> relocations,
                     std::uint64_t nowTick) noexcept;

    void TeardownProcess(GbxProcessId processId) noexcept;

    [[nodiscard]] const LoadedGbxInstance* FindLoaded(GbxProcessId processId) const noexcept;
    [[nodiscard]] std::size_t ActiveCount() const noexcept;

private:
    [[nodiscard]] static foundation::Status FormatAppPath(std::string_view appId,
                                                          std::string_view fileName,
                                                          std::span<char> outPath) noexcept;
    [[nodiscard]] static bool ExtractJsonU64(std::string_view json, std::string_view key,
                                             std::uint64_t& outValue) noexcept;
    [[nodiscard]] foundation::Status
    MapSegments(GbxProcessId processId, std::uint64_t contentHash64,
                std::span<const std::uint8_t> elfPayload,
                std::span<const ValidatedSegmentInfo> segments, const ParsedAppManifest& manifest,
                std::span<const architecture::RelocationEntry> relocations, std::uint64_t nowTick,
                LoadedGbxInstance& outInstance) noexcept;

    XipMmuBridge m_mmuBridge{};
    const architecture::IBinaryRelocator& m_relocator;
    memory::PsramPoolManager& m_psramPool;
    std::uintptr_t m_codeWindowBase{kDefaultCodeWindowBase};
    std::array<LoadedGbxInstance, kMaxLoadedApps> m_loaded{};
};

} // namespace gbx::kernel::loader
