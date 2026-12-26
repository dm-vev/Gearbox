/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   LivePackageScanner.cpp
 *
 * Dynamic .gbx scanner registering CRC-32 verified records into PackageRegistryIndex.
 */
#include "gbx/Environment/PackageRegistryService/LivePackageScanner.hpp"

#include <array>

#include "gbx/Foundation/Format.hpp"

namespace gbx::environment::package_registry_service
{

LivePackageScanner::LivePackageScanner(PackageRegistryIndex& index) noexcept
    : m_index(index)
{
}

std::string_view LivePackageScanner::ExtractAppIdFromPath(std::string_view path) noexcept
{
    const std::size_t lastSlash = path.rfind('/');
    std::string_view base =
        (lastSlash == std::string_view::npos) ? path : path.substr(lastSlash + 1U);
    if (base == "app.gbx" && lastSlash != std::string_view::npos && lastSlash > 0U)
    {
        const std::size_t prevSlash = path.rfind('/', lastSlash - 1U);
        return (prevSlash == std::string_view::npos)
                   ? path.substr(0U, lastSlash)
                   : path.substr(prevSlash + 1U, lastSlash - prevSlash - 1U);
    }
    if (base.size() > 4U && base.ends_with(".gbx"))
    {
        base.remove_suffix(4U);
    }
    return base;
}

bool LivePackageScanner::TryRegisterCandidate(std::string_view binaryPath, bool pinFlashXip,
                                              const PackageScanFsCallbacks& fs,
                                              std::span<std::uint8_t> fileScratch) noexcept
{
    if (fs.readFileBytes == nullptr || binaryPath.empty())
    {
        return false;
    }
    const auto bytesRead = fs.readFileBytes(fs.context, binaryPath, fileScratch);
    if (!bytesRead.has_value() || bytesRead.value() == 0U)
    {
        return false;
    }

    const std::string_view appId = ExtractAppIdFromPath(binaryPath);
    if (appId.size() < 2U)
    {
        return false;
    }

    PackageIndexRecord rec{};
    if (!rec.appId.assign(appId) || !rec.displayTitle.assign(appId) ||
        !rec.binaryPath.assign(binaryPath))
    {
        return false;
    }
    rec.versionMajor = 1U;
    rec.versionMinor = 0U;
    rec.versionPatch = 0U;
    rec.psramQuotaBytes = PackageIndexRecord::kMinPsramQuotaBytes * 4U;
    rec.capabilityMask = 1ULL;
    rec.imageCrc32 =
        PackageRegistryIndex::ComputeImageCrc32(fileScratch.subspan(0U, bytesRead.value()));
    rec.signatureTrusted = pinFlashXip;
    rec.pinnedFlashXip = pinFlashXip;

    if (m_index.FindPackage(rec.appId.view()) != nullptr)
    {
        return m_index.UpdatePackage(rec).is_ok();
    }
    return m_index.RegisterPackage(rec).is_ok();
}

foundation::Expected<std::size_t> LivePackageScanner::ScanDirectory(
    std::string_view rootDir, bool pinFlashXip, const PackageScanFsCallbacks& fs,
    std::span<std::uint8_t> fileScratch, PackageScanSummary& summary) noexcept
{
    if (fs.listDirectory == nullptr)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    std::array<ScannedFileEntry, kMaxEntriesPerDir> entries{};
    auto listed = fs.listDirectory(fs.context, rootDir, entries);
    if (!listed.has_value())
    {
        return listed;
    }

    std::size_t foundHere = 0U;
    for (std::size_t i = 0U; i < listed.value(); ++i)
    {
        const ScannedFileEntry& entry = entries[i];
        const std::string_view path = entry.fullPath.view();
        if (!entry.isDirectory && path.ends_with(".gbx"))
        {
            ++foundHere;
            if (TryRegisterCandidate(path, pinFlashXip, fs, fileScratch))
            {
                ++summary.registeredCount;
            }
            else
            {
                ++summary.rejectedCount;
            }
        }
        else if (entry.isDirectory)
        {
            std::array<char, PackageIndexRecord::kMaxPathBytes + 1U> nested{};
            foundation::BufferWriter writer{nested};
            writer.write(path).write("/app.gbx");
            if (!writer.truncated())
            {
                ++foundHere;
                if (TryRegisterCandidate(writer.view(), pinFlashXip, fs, fileScratch))
                {
                    ++summary.registeredCount;
                }
                else
                {
                    ++summary.rejectedCount;
                }
            }
        }
    }
    return foundHere;
}

PackageScanSummary LivePackageScanner::ScanAll(const PackageScanFsCallbacks& fs,
                                               std::span<std::uint8_t> fileScratch) noexcept
{
    PackageScanSummary summary{};
    if (const auto flashCount = ScanDirectory(kFlashAppsDir, true, fs, fileScratch, summary);
        flashCount.has_value())
    {
        summary.flashPackagesFound = flashCount.value();
    }
    if (const auto sdCount = ScanDirectory(kSdAppsDir, false, fs, fileScratch, summary);
        sdCount.has_value())
    {
        summary.sdPackagesFound = sdCount.value();
    }
    return summary;
}

} // namespace gbx::environment::package_registry_service
