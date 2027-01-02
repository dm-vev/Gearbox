/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (ImageLoader)
 * Module: GbxKernelImageLoader
 * File:   PackageVerifier.cpp
 *
 * Implements .gbx container verification using Foundation Crc32, AsciiText,
 * and CheckedMath helpers. Rejects malformed headers, ABI mismatches, and
 * privilege escalation past allowedCeiling; zero heap allocation.
 */

#include "gbx/Kernel/ImageLoader/PackageVerifier.hpp"
#include "gbx/Kernel/Messaging/CapabilityScopeMatcher.hpp"

#include <cstring>
#include <string_view>

#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/CheckedMath.hpp"
#include "gbx/Foundation/Crc32.hpp"

static_assert(sizeof(GbxPackageHeader) == 1152 && offsetof(GbxPackageHeader, manifest) == 56);
static_assert(offsetof(GbxExecutableImageManifest, capabilities) == 56 &&
              sizeof(GbxCapabilityProfile) == 1040);

namespace gbx::kernel::loader
{

std::uint32_t PackageVerifier::ComputeHeaderCrc32(const GbxPackageHeader& header) noexcept
{
    GbxPackageHeader copy = header;
    copy.header_crc32 = 0U;
    const auto* raw = reinterpret_cast<const std::uint8_t*>(&copy);
    return foundation::Crc32::Compute(std::span<const std::uint8_t>{raw, sizeof(copy)});
}

bool PackageVerifier::IsValidIdentifier(const char* identifier, std::size_t capacity) noexcept
{
    std::size_t length = 0U;
    while (length < capacity && identifier[length] != '\0')
    {
        const unsigned char ch = static_cast<unsigned char>(identifier[length]);
        if (ch < 0x20U || ch > 0x7EU)
        {
            return false;
        }
        ++length;
    }
    if (length == 0U || length == capacity)
    {
        return false;
    }
    const std::string_view trimmed =
        foundation::AsciiText::TrimWhitespace(std::string_view{identifier, length});
    return !trimmed.empty();
}

foundation::Status PackageVerifier::ValidateManifest(const GbxExecutableImageManifest& manifest,
                                                     GbxCapabilityMask allowedCeiling) noexcept
{
    if (manifest.struct_size != sizeof(GbxExecutableImageManifest))
    {
        return foundation::StatusCode::MalformedPayload;
    }
    if (!IsValidIdentifier(manifest.image_identifier, sizeof(manifest.image_identifier)))
    {
        return foundation::StatusCode::MalformedPayload;
    }
    if (manifest.main_stack_bytes == 0U || manifest.main_stack_bytes > kMaxMainStackBytes)
    {
        return foundation::StatusCode::QuotaExceeded;
    }
    if (manifest.user_heap_quota_bytes > kMaxHeapQuotaBytes)
    {
        return foundation::StatusCode::QuotaExceeded;
    }
    if (manifest.capabilities.struct_size != sizeof(GbxCapabilityProfile) ||
        manifest.capabilities.rule_count > GBX_MAX_CAPABILITY_RULES)
    {
        return foundation::StatusCode::MalformedPayload;
    }
    for (std::size_t i = 0; i < manifest.capabilities.rule_count; ++i)
    {
        const auto& rule = manifest.capabilities.rules[i];
        if (!messaging::CapabilityScopeMatcher::IsValidRule(rule) ||
            rule.pattern[rule.pattern_length] != '\0' || !rule.access_flags)
            return foundation::StatusCode::MalformedPayload;
    }
    if ((manifest.capabilities.mask & ~allowedCeiling) != 0ULL)
    {
        return foundation::StatusCode::CapabilityMissing;
    }
    return foundation::Status::ok();
}

foundation::Expected<VerifiedPackageInfo>
PackageVerifier::VerifyPackage(std::span<const std::uint8_t> packageBytes,
                               GbxCapabilityMask allowedCeiling) noexcept
{
    if (packageBytes.size() < sizeof(GbxPackageHeader) || packageBytes.size() > kMaxPackageBytes)
    {
        return foundation::Status{foundation::StatusCode::InvalidPackageMagic};
    }

    GbxPackageHeader header{};
    std::memcpy(&header, packageBytes.data(), sizeof(header));

    if (header.magic != GBX_PACKAGE_MAGIC || header.format_version != GBX_PACKAGE_FORMAT_VERSION)
    {
        return foundation::Status{foundation::StatusCode::InvalidPackageMagic};
    }
    if (header.min_kernel_abi.major != GBX_ABI_VERSION_MAJOR ||
        header.min_kernel_abi.minor > GBX_ABI_VERSION_MINOR)
    {
        return foundation::Status{foundation::StatusCode::AbiVersionMismatch};
    }

    const std::uint32_t expectedHeaderCrc = ComputeHeaderCrc32(header);
    if (header.header_crc32 != expectedHeaderCrc)
    {
        return foundation::Status{foundation::StatusCode::ChecksumMismatch};
    }

    if (header.dependency_count > kMaxDependencies || header.import_count > kMaxImports)
    {
        return foundation::Status{foundation::StatusCode::OutOfRange};
    }
    if (header.elf_size == 0U || header.elf_offset < sizeof(GbxPackageHeader) ||
        !foundation::range_within_bounds(header.elf_offset, header.elf_size, packageBytes.size()))
    {
        return foundation::Status{foundation::StatusCode::OutOfRange};
    }

    const foundation::Status manifestStatus = ValidateManifest(header.manifest, allowedCeiling);
    if (!manifestStatus.is_ok())
    {
        return manifestStatus;
    }

    const std::span<const std::uint8_t> elfPayload =
        packageBytes.subspan(header.elf_offset, header.elf_size);
    const std::uint32_t computedPayloadCrc = foundation::Crc32::Compute(elfPayload);
    if (header.payload_crc32 != computedPayloadCrc)
    {
        return foundation::Status{foundation::StatusCode::ChecksumMismatch};
    }

    return VerifiedPackageInfo{
        header, elfPayload, header.manifest.capabilities.mask & allowedCeiling, computedPayloadCrc};
}

} // namespace gbx::kernel::loader
