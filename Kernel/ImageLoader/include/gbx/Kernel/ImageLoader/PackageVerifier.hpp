/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (ImageLoader)
 * Module: GbxKernelImageLoader
 * File:   PackageVerifier.hpp
 *
 * Declares PackageVerifier, which validates .gbx container magic, ABI version
 * compatibility, IEEE CRC-32 checksums, manifest bounds, and capability ceilings
 * before loading. Stateless and zero-allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Kernel/Abi/BinaryFormat/ExecutableImage.h"
#include "gbx/Kernel/Abi/Core/Capabilities.h"

namespace gbx::kernel::loader
{

/// Verified view of a .gbx executable package returned by PackageVerifier.
struct VerifiedPackageInfo
{
    GbxPackageHeader header{};                  ///< Validated package header copy.
    std::span<const std::uint8_t> elfPayload{}; ///< View over the embedded ELF32 payload.
    GbxCapabilityMask effectiveCapabilities{GBX_CAP_NONE}; ///< Intersected capability mask.
    std::uint32_t payloadCrc32{0U};                        ///< Verified IEEE CRC-32 of elfPayload.
};

/// Verifies .gbx container header magic, format & kernel ABI versions, IEEE CRC-32
/// checksums, manifest bounds, and capability mask ceiling before loading.
class PackageVerifier
{
public:
    static constexpr std::size_t kMaxPackageBytes = 4U * 1024U * 1024U;
    static constexpr std::uint32_t kMaxMainStackBytes = 256U * 1024U;
    static constexpr std::uint32_t kMaxHeapQuotaBytes = 4U * 1024U * 1024U;
    static constexpr std::uint32_t kMaxDependencies = 16U;
    static constexpr std::uint32_t kMaxImports = 256U;

    /// Computes the IEEE CRC-32 of header with header_crc32 zeroed.
    [[nodiscard]] static std::uint32_t ComputeHeaderCrc32(const GbxPackageHeader& header) noexcept;

    /// Validates header, ABI compatibility, checksums, manifest, and capability ceiling.
    [[nodiscard]] static foundation::Expected<VerifiedPackageInfo>
    VerifyPackage(std::span<const std::uint8_t> packageBytes,
                  GbxCapabilityMask allowedCeiling) noexcept;

private:
    [[nodiscard]] static foundation::Status
    ValidateManifest(const GbxExecutableImageManifest& manifest,
                     GbxCapabilityMask allowedCeiling) noexcept;

    [[nodiscard]] static bool IsValidIdentifier(const char* identifier,
                                                std::size_t capacity) noexcept;
};

} // namespace gbx::kernel::loader
