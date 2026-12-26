/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   PackageRegistryIndex.cpp
 *
 * Implementation of manifest validation, capability lookup, and two-pass
 * atomic CheckpointEnvelope persistence for PackageRegistryIndex.
 */
#include "gbx/Environment/PackageRegistryService/PackageRegistryIndex.hpp"

#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/Crc32.hpp"

namespace gbx::environment::package_registry_service
{

foundation::Status PackageIndexRecord::Validate() const noexcept
{
    const std::string_view id = foundation::AsciiText::TrimWhitespace(appId.view());
    if (id.size() < 2U || id.size() != appId.size())
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (binaryPath.empty() || binaryPath.view().front() != '/')
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (psramQuotaBytes < kMinPsramQuotaBytes || psramQuotaBytes > kMaxPsramQuotaBytes)
    {
        return foundation::StatusCode::OutOfRange;
    }
    if (versionMajor == 0U && versionMinor == 0U && versionPatch == 0U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    return foundation::Status::ok();
}

foundation::Status PackageRegistryIndex::RegisterPackage(const PackageIndexRecord& record) noexcept
{
    const foundation::Status validSt = record.Validate();
    if (!validSt.is_ok())
    {
        return validSt;
    }
    if (IndexOf(record.appId.view()) != kMaxPackages)
    {
        return foundation::StatusCode::AlreadyExists;
    }
    for (RegistrySlot& slot : m_slots)
    {
        if (!slot.occupied)
        {
            slot.occupied = true;
            slot.record = record;
            m_count += 1U;
            m_generation += 1ULL;
            return foundation::Status::ok();
        }
    }
    return foundation::StatusCode::QuotaExceeded;
}

foundation::Status PackageRegistryIndex::UpdatePackage(const PackageIndexRecord& record) noexcept
{
    const foundation::Status validSt = record.Validate();
    if (!validSt.is_ok())
    {
        return validSt;
    }
    const std::size_t idx = IndexOf(record.appId.view());
    if (idx == kMaxPackages)
    {
        return foundation::StatusCode::NotFound;
    }
    m_slots[idx].record = record;
    m_generation += 1ULL;
    return foundation::Status::ok();
}

foundation::Status PackageRegistryIndex::RemovePackage(std::string_view appId) noexcept
{
    const std::size_t idx = IndexOf(appId);
    if (idx == kMaxPackages)
    {
        return foundation::StatusCode::NotFound;
    }
    m_slots[idx] = RegistrySlot{};
    m_count -= 1U;
    m_generation += 1ULL;
    return foundation::Status::ok();
}

const PackageIndexRecord* PackageRegistryIndex::FindPackage(std::string_view appId) const noexcept
{
    const std::size_t idx = IndexOf(appId);
    return (idx == kMaxPackages) ? nullptr : &m_slots[idx].record;
}

bool PackageRegistryIndex::HasCapability(std::string_view appId,
                                         std::uint64_t capabilityBit) const noexcept
{
    if (capabilityBit == 0ULL)
    {
        return false;
    }
    const PackageIndexRecord* rec = FindPackage(appId);
    if (rec == nullptr)
    {
        return false;
    }
    return (rec->capabilityMask & capabilityBit) == capabilityBit;
}

std::size_t PackageRegistryIndex::FindByCapability(
    std::uint64_t capabilityBit,
    std::span<foundation::StaticString<PackageIndexRecord::kMaxAppIdBytes>> outAppIds)
    const noexcept
{
    if (capabilityBit == 0ULL)
    {
        return 0U;
    }
    std::size_t written = 0U;
    for (const RegistrySlot& slot : m_slots)
    {
        if (slot.occupied && (slot.record.capabilityMask & capabilityBit) == capabilityBit)
        {
            if (written >= outAppIds.size())
            {
                break;
            }
            outAppIds[written++] = slot.record.appId;
        }
    }
    return written;
}

void PackageRegistryIndex::Clear() noexcept
{
    for (RegistrySlot& slot : m_slots)
    {
        slot = RegistrySlot{};
    }
    m_count = 0U;
    m_generation += 1ULL;
}

foundation::Expected<std::size_t>
PackageRegistryIndex::SaveCheckpoint(std::span<std::uint8_t> destination,
                                     std::span<std::uint8_t> scratch) const noexcept
{
    foundation::BinaryWriter writer{scratch};
    if (const foundation::Status st = writer.WriteU64(m_generation); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    if (const foundation::Status st = writer.WriteU16(static_cast<std::uint16_t>(m_count));
        !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    for (const RegistrySlot& slot : m_slots)
    {
        if (!slot.occupied)
        {
            continue;
        }
        if (const foundation::Status st = WriteRecord(writer, slot.record); !st.is_ok())
        {
            return foundation::unexpected(st);
        }
    }
    return foundation::CheckpointEnvelope::Seal(kCheckpointMagic, kCheckpointSchemaVersion,
                                                writer.WrittenSpan(), destination);
}

foundation::Status
PackageRegistryIndex::RestoreCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept
{
#if SIZE_MAX > UINT32_MAX
    if (envelopeBytes.size() > 0xFFFFFFFFULL)
    {
        return foundation::StatusCode::MessageTooLarge;
    }
#endif
    const auto payload = foundation::CheckpointEnvelope::Verify(
        kCheckpointMagic, kCheckpointSchemaVersion, envelopeBytes);
    if (!payload.has_value())
    {
        return payload.error();
    }

    foundation::BinaryReader reader{payload.value()};
    const auto genRes = reader.ReadU64();
    if (!genRes.has_value())
    {
        return genRes.error();
    }
    const auto countRes = reader.ReadU16();
    if (!countRes.has_value())
    {
        return countRes.error();
    }
    if (countRes.value() > kMaxPackages)
    {
        return foundation::StatusCode::OutOfRange;
    }

    const std::size_t recordsOffset = reader.BytesRead();

    // Pass 1: validate every record and reject duplicate app IDs without a large stack array.
    for (std::size_t i = 0U; i < countRes.value(); ++i)
    {
        const auto recRes = ReadRecord(reader);
        if (!recRes.has_value())
        {
            return recRes.error();
        }
        foundation::BinaryReader dupReader{payload.value().subspan(recordsOffset)};
        for (std::size_t j = 0U; j < i; ++j)
        {
            const auto prevRes = ReadRecord(dupReader);
            if (!prevRes.has_value())
            {
                return prevRes.error();
            }
            if (prevRes.value().appId.view() == recRes.value().appId.view())
            {
                return foundation::StatusCode::MalformedPayload;
            }
        }
    }
    if (!reader.IsAtEnd())
    {
        return foundation::StatusCode::MalformedPayload;
    }

    // Pass 2: commit validated records atomically.
    Clear();
    m_generation = genRes.value();
    foundation::BinaryReader commitReader{payload.value().subspan(recordsOffset)};
    for (std::size_t i = 0U; i < countRes.value(); ++i)
    {
        const auto recRes = ReadRecord(commitReader);
        if (!recRes.has_value())
        {
            Clear();
            return recRes.error();
        }
        m_slots[i].occupied = true;
        m_slots[i].record = recRes.value();
        m_count += 1U;
    }
    return foundation::Status::ok();
}

std::uint32_t
PackageRegistryIndex::ComputeImageCrc32(std::span<const std::uint8_t> imageBytes) noexcept
{
    return foundation::Crc32::Compute(imageBytes);
}

std::size_t PackageRegistryIndex::IndexOf(std::string_view appId) const noexcept
{
    for (std::size_t i = 0U; i < kMaxPackages; ++i)
    {
        if (m_slots[i].occupied && m_slots[i].record.appId.view() == appId)
        {
            return i;
        }
    }
    return kMaxPackages;
}

foundation::Status PackageRegistryIndex::WriteRecord(foundation::BinaryWriter& writer,
                                                     const PackageIndexRecord& record) noexcept
{
    const std::uint8_t flags = static_cast<std::uint8_t>((record.signatureTrusted ? 1U : 0U) |
                                                         (record.pinnedFlashXip ? 2U : 0U));
    const std::array<foundation::Status, 10U> steps{
        writer.WriteLengthPrefixedString(record.appId.view()),
        writer.WriteLengthPrefixedString(record.displayTitle.view()),
        writer.WriteLengthPrefixedString(record.binaryPath.view()),
        writer.WriteU16(record.versionMajor),
        writer.WriteU16(record.versionMinor),
        writer.WriteU16(record.versionPatch),
        writer.WriteU32(record.psramQuotaBytes),
        writer.WriteU64(record.capabilityMask),
        writer.WriteU32(record.imageCrc32),
        writer.WriteU8(flags),
    };
    for (const foundation::Status st : steps)
    {
        if (!st.is_ok())
        {
            return st;
        }
    }
    return foundation::Status::ok();
}

foundation::Expected<PackageIndexRecord>
PackageRegistryIndex::ReadRecord(foundation::BinaryReader& reader) noexcept
{
    PackageIndexRecord rec{};
    const auto id = reader.ReadLengthPrefixedString();
    const auto title = reader.ReadLengthPrefixedString();
    const auto path = reader.ReadLengthPrefixedString();
    const auto vMaj = reader.ReadU16();
    const auto vMin = reader.ReadU16();
    const auto vPat = reader.ReadU16();
    const auto quota = reader.ReadU32();
    const auto caps = reader.ReadU64();
    const auto crc = reader.ReadU32();
    const auto flags = reader.ReadU8();
    if (!id.has_value() || !title.has_value() || !path.has_value() || !vMaj.has_value() ||
        !vMin.has_value() || !vPat.has_value() || !quota.has_value() || !caps.has_value() ||
        !crc.has_value() || !flags.has_value())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    if (!rec.appId.assign(id.value()) || !rec.displayTitle.assign(title.value()) ||
        !rec.binaryPath.assign(path.value()))
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::PathTooLong});
    }
    rec.versionMajor = vMaj.value();
    rec.versionMinor = vMin.value();
    rec.versionPatch = vPat.value();
    rec.psramQuotaBytes = quota.value();
    rec.capabilityMask = caps.value();
    rec.imageCrc32 = crc.value();
    rec.signatureTrusted = (flags.value() & 1U) != 0U;
    rec.pinnedFlashXip = (flags.value() & 2U) != 0U;
    if (const foundation::Status st = rec.Validate(); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    return rec;
}

} // namespace gbx::environment::package_registry_service
