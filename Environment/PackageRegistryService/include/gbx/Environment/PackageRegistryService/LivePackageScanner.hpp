/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   LivePackageScanner.hpp
 *
 * Dynamic .gbx package discovery over /flash/apps and /sd/apps directories.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Environment/PackageRegistryService/PackageRegistryIndex.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::package_registry_service
{

struct ScannedFileEntry
{
    foundation::StaticString<PackageIndexRecord::kMaxPathBytes> fullPath{};
    std::uint32_t sizeBytes{0U};
    bool isDirectory{false};
};

// Injectable filesystem hooks so LivePackageScanner scans `/flash/apps/*.gbx` and
// `/sd/apps/*.gbx` dynamically in both device runtime and host ASan/UBSan tests.
struct PackageScanFsCallbacks
{
    void* context{nullptr};
    foundation::Expected<std::size_t> (*listDirectory)(
        void* ctx, std::string_view dirPath,
        std::span<ScannedFileEntry> outEntries) noexcept {nullptr};
    foundation::Expected<std::size_t> (*readFileBytes)(void* ctx, std::string_view filePath,
                                                       std::span<std::uint8_t> outBuffer) noexcept {
        nullptr};
};

struct PackageScanSummary
{
    std::size_t flashPackagesFound{0U};
    std::size_t sdPackagesFound{0U};
    std::size_t registeredCount{0U};
    std::size_t rejectedCount{0U};
};

// Dynamically discovers `.gbx` applications from `/flash/apps` and `/sd/apps`, computes
// CRC-32 digests, and populates PackageRegistryIndex with zero hardcoded demo entries.
class LivePackageScanner
{
public:
    static constexpr std::string_view kFlashAppsDir = "/flash/apps";
    static constexpr std::string_view kSdAppsDir = "/sd/apps";
    static constexpr std::size_t kMaxEntriesPerDir = 32U;

    explicit LivePackageScanner(PackageRegistryIndex& index) noexcept;

    [[nodiscard]] PackageScanSummary ScanAll(const PackageScanFsCallbacks& fs,
                                             std::span<std::uint8_t> fileScratch) noexcept;

    [[nodiscard]] foundation::Expected<std::size_t>
    ScanDirectory(std::string_view rootDir, bool pinFlashXip, const PackageScanFsCallbacks& fs,
                  std::span<std::uint8_t> fileScratch, PackageScanSummary& summary) noexcept;

private:
    [[nodiscard]] static std::string_view ExtractAppIdFromPath(std::string_view path) noexcept;
    [[nodiscard]] bool TryRegisterCandidate(std::string_view binaryPath, bool pinFlashXip,
                                            const PackageScanFsCallbacks& fs,
                                            std::span<std::uint8_t> fileScratch) noexcept;

    PackageRegistryIndex& m_index;
};

} // namespace gbx::environment::package_registry_service
