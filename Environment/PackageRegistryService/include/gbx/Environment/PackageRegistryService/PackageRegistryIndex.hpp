/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   PackageRegistryIndex.hpp
 *
 * In-memory package manifest registry with duplicate rejection, capability
 * lookup, and atomic CRC-32 CheckpointEnvelope save/restore. Zero heap.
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

namespace gbx::foundation
{
class BinaryReader;
class BinaryWriter;
} // namespace gbx::foundation

namespace gbx::environment::package_registry_service
{

/// Validated manifest index entry for an installed World1 package.
struct PackageIndexRecord
{
    static constexpr std::size_t kMaxAppIdBytes = 31U;
    static constexpr std::size_t kMaxTitleBytes = 47U;
    static constexpr std::size_t kMaxPathBytes = 79U;
    static constexpr std::uint32_t kMinPsramQuotaBytes = 32U * 1024U;
    static constexpr std::uint32_t kMaxPsramQuotaBytes = 6U * 1024U * 1024U;

    foundation::StaticString<kMaxAppIdBytes> appId{};
    foundation::StaticString<kMaxTitleBytes> displayTitle{};
    foundation::StaticString<kMaxPathBytes> binaryPath{};
    std::uint16_t versionMajor{1U};
    std::uint16_t versionMinor{0U};
    std::uint16_t versionPatch{0U};
    std::uint32_t psramQuotaBytes{512U * 1024U};
    std::uint64_t capabilityMask{0ULL};
    std::uint32_t imageCrc32{0U};
    bool signatureTrusted{false};
    bool pinnedFlashXip{false};

    [[nodiscard]] foundation::Status Validate() const noexcept;
};

/// In-memory package manifest registry with duplicate rejection, capability lookup,
/// and atomic CRC-32 sealed CheckpointEnvelope save/restore.
class PackageRegistryIndex
{
public:
    static constexpr std::size_t kMaxPackages = 32U;
    static constexpr std::uint32_t kCheckpointMagic = 0x504B4749U; // "PKGI"
    static constexpr std::uint32_t kCheckpointSchemaVersion = 1U;

    PackageRegistryIndex() noexcept = default;

    [[nodiscard]] foundation::Status RegisterPackage(const PackageIndexRecord& record) noexcept;
    [[nodiscard]] foundation::Status UpdatePackage(const PackageIndexRecord& record) noexcept;
    [[nodiscard]] foundation::Status RemovePackage(std::string_view appId) noexcept;

    [[nodiscard]] const PackageIndexRecord* FindPackage(std::string_view appId) const noexcept;
    [[nodiscard]] bool HasCapability(std::string_view appId,
                                     std::uint64_t capabilityBit) const noexcept;
    [[nodiscard]] std::size_t
    FindByCapability(std::uint64_t capabilityBit,
                     std::span<foundation::StaticString<PackageIndexRecord::kMaxAppIdBytes>>
                         outAppIds) const noexcept;

    [[nodiscard]] std::size_t Count() const noexcept { return m_count; }
    [[nodiscard]] std::uint64_t Generation() const noexcept { return m_generation; }
    void Clear() noexcept;

    [[nodiscard]] foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination,
                   std::span<std::uint8_t> scratch) const noexcept;

    /// Verifies the entire CheckpointEnvelope and deserializes into staging storage before
    /// committing, leaving live registry state untouched on any corruption or version mismatch.
    [[nodiscard]] foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept;

    [[nodiscard]] static std::uint32_t
    ComputeImageCrc32(std::span<const std::uint8_t> imageBytes) noexcept;

private:
    struct RegistrySlot
    {
        bool occupied{false};
        PackageIndexRecord record{};
    };

    [[nodiscard]] std::size_t IndexOf(std::string_view appId) const noexcept;
    [[nodiscard]] static foundation::Status WriteRecord(foundation::BinaryWriter& writer,
                                                        const PackageIndexRecord& record) noexcept;
    [[nodiscard]] static foundation::Expected<PackageIndexRecord>
    ReadRecord(foundation::BinaryReader& reader) noexcept;

    std::array<RegistrySlot, kMaxPackages> m_slots{};
    std::size_t m_count{0U};
    std::uint64_t m_generation{1ULL};
};

} // namespace gbx::environment::package_registry_service
