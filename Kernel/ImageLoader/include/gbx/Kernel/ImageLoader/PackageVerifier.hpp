#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Kernel/Abi/BinaryFormat/ExecutableImage.h"
#include "gbx/Kernel/Abi/Core/Capabilities.h"

namespace gbx::kernel::loader
{

struct VerifiedPackageInfo
{
    GbxPackageHeader header{};
    std::span<const std::uint8_t> elfPayload{};
    GbxCapabilityMask effectiveCapabilities{GBX_CAP_NONE};
    std::uint32_t payloadCrc32{0U};
};

// Verifies .gbx container header magic, format & kernel ABI versions, IEEE CRC-32
// checksums, manifest bounds, and capability mask ceiling before loading.
class PackageVerifier
{
public:
    static constexpr std::size_t kMaxPackageBytes = 4U * 1024U * 1024U;
    static constexpr std::uint32_t kMaxMainStackBytes = 256U * 1024U;
    static constexpr std::uint32_t kMaxHeapQuotaBytes = 4U * 1024U * 1024U;
    static constexpr std::uint32_t kMaxDependencies = 16U;
    static constexpr std::uint32_t kMaxImports = 256U;

    [[nodiscard]] static std::uint32_t ComputeHeaderCrc32(const GbxPackageHeader& header) noexcept;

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
