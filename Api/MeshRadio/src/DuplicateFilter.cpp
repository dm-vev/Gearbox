/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMeshRadio
 * File:   DuplicateFilter.cpp
 *
 * TTL ring-buffer duplicate packet filter with atomic staged checkpoint
 * restore through Foundation CheckpointEnvelope.
 */

#include "gbx/Api/MeshRadio/DuplicateFilter.hpp"

#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"

namespace gbx::api::mesh_radio
{

DuplicateFilter::DuplicateFilter(std::uint64_t ttlMs) noexcept
    : m_ttlMs(ttlMs)
{
}

bool DuplicateFilter::IsExpired(const DuplicateEntry& entry, std::uint64_t nowMs) const noexcept
{
    if (!entry.valid)
    {
        return true;
    }
    // Treat backward clock skew as non-expired so reboot/NTP jitter does not replay floods.
    if (nowMs < entry.seenAtMs)
    {
        return false;
    }
    return (nowMs - entry.seenAtMs) >= m_ttlMs;
}

bool DuplicateFilter::Observe(std::uint32_t senderNode32, std::uint32_t packetId,
                              std::uint64_t nowMs) noexcept
{
    for (DuplicateEntry& entry : m_entries)
    {
        if (!entry.valid)
        {
            continue;
        }
        if (entry.senderNode32 == senderNode32 && entry.packetId == packetId)
        {
            if (!IsExpired(entry, nowMs))
            {
                ++m_duplicatesDropped;
                return false;
            }
            entry.seenAtMs = nowMs;
            return true;
        }
    }

    DuplicateEntry& slot = m_entries[m_writeCursor];
    if (!slot.valid)
    {
        ++m_storedCount;
    }
    slot.senderNode32 = senderNode32;
    slot.packetId = packetId;
    slot.seenAtMs = nowMs;
    slot.valid = true;
    m_writeCursor = (m_writeCursor + 1U) % kCapacity;
    return true;
}

bool DuplicateFilter::Contains(std::uint32_t senderNode32, std::uint32_t packetId,
                               std::uint64_t nowMs) const noexcept
{
    for (const DuplicateEntry& entry : m_entries)
    {
        if (entry.valid && entry.senderNode32 == senderNode32 && entry.packetId == packetId &&
            !IsExpired(entry, nowMs))
        {
            return true;
        }
    }
    return false;
}

std::size_t DuplicateFilter::PruneExpired(std::uint64_t nowMs) noexcept
{
    std::size_t pruned = 0U;
    for (DuplicateEntry& entry : m_entries)
    {
        if (entry.valid && IsExpired(entry, nowMs))
        {
            entry = DuplicateEntry{};
            if (m_storedCount > 0U)
            {
                --m_storedCount;
            }
            ++pruned;
        }
    }
    return pruned;
}

void DuplicateFilter::Clear() noexcept
{
    m_entries.fill(DuplicateEntry{});
    m_writeCursor = 0U;
    m_storedCount = 0U;
    m_duplicatesDropped = 0ULL;
}

void DuplicateFilter::SetTtlMs(std::uint64_t ttlMs) noexcept
{
    m_ttlMs = ttlMs;
}

std::size_t DuplicateFilter::ActiveCount(std::uint64_t nowMs) const noexcept
{
    std::size_t active = 0U;
    for (const DuplicateEntry& entry : m_entries)
    {
        if (entry.valid && !IsExpired(entry, nowMs))
        {
            ++active;
        }
    }
    return active;
}

foundation::Status
DuplicateFilter::SerializePayload(foundation::BinaryWriter& writer) const noexcept
{
    if (const auto st = writer.WriteU64(m_ttlMs); !st.is_ok())
    {
        return st;
    }
    if (const auto st = writer.WriteU64(m_duplicatesDropped); !st.is_ok())
    {
        return st;
    }
    if (const auto st = writer.WriteU32(static_cast<std::uint32_t>(m_writeCursor)); !st.is_ok())
    {
        return st;
    }
    for (const DuplicateEntry& entry : m_entries)
    {
        if (const auto st = writer.WriteU32(entry.senderNode32); !st.is_ok())
        {
            return st;
        }
        if (const auto st = writer.WriteU32(entry.packetId); !st.is_ok())
        {
            return st;
        }
        if (const auto st = writer.WriteU64(entry.seenAtMs); !st.is_ok())
        {
            return st;
        }
        if (const auto st = writer.WriteU8(entry.valid ? 1U : 0U); !st.is_ok())
        {
            return st;
        }
    }
    return foundation::Status::ok();
}

foundation::Status DuplicateFilter::DecodeEntry(foundation::BinaryReader& reader,
                                                DuplicateEntry& outEntry) noexcept
{
    const auto sender = reader.ReadU32();
    const auto pktId = reader.ReadU32();
    const auto seenAt = reader.ReadU64();
    const auto validByte = reader.ReadU8();
    if (!sender.has_value() || !pktId.has_value() || !seenAt.has_value() || !validByte.has_value())
    {
        return foundation::Status{foundation::StatusCode::MalformedPayload};
    }
    if (validByte.value() > 1U)
    {
        return foundation::Status{foundation::StatusCode::MalformedPayload};
    }
    outEntry.senderNode32 = sender.value();
    outEntry.packetId = pktId.value();
    outEntry.seenAtMs = seenAt.value();
    outEntry.valid = (validByte.value() == 1U);
    return foundation::Status::ok();
}

foundation::Expected<std::size_t>
DuplicateFilter::SaveCheckpoint(std::span<std::uint8_t> destination,
                                std::span<std::uint8_t> scratch) const noexcept
{
    if (scratch.size() < kMaxSerializedPayloadBytes)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    foundation::BinaryWriter writer{scratch};
    if (const auto st = SerializePayload(writer); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    return foundation::CheckpointEnvelope::Seal(kCheckpointMagic, kCheckpointSchemaVersion,
                                                writer.WrittenSpan(), destination);
}

foundation::Status
DuplicateFilter::RestoreCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept
{
    const auto payloadRes = foundation::CheckpointEnvelope::Verify(
        kCheckpointMagic, kCheckpointSchemaVersion, envelopeBytes);
    if (!payloadRes.has_value())
    {
        return payloadRes.error();
    }
    foundation::BinaryReader reader{payloadRes.value()};
    const auto ttlRes = reader.ReadU64();
    const auto dropsRes = reader.ReadU64();
    const auto cursorRes = reader.ReadU32();
    if (!ttlRes.has_value() || !dropsRes.has_value() || !cursorRes.has_value() ||
        cursorRes.value() >= kCapacity)
    {
        return foundation::Status{foundation::StatusCode::MalformedPayload};
    }

    // Decode into a staging array so corrupt checkpoints leave live state untouched.
    std::array<DuplicateEntry, kCapacity> staged{};
    std::size_t stagedCount = 0U;
    for (DuplicateEntry& entry : staged)
    {
        if (const auto st = DecodeEntry(reader, entry); !st.is_ok())
        {
            return st;
        }
        if (entry.valid)
        {
            ++stagedCount;
        }
    }
    if (!reader.IsAtEnd())
    {
        return foundation::Status{foundation::StatusCode::MalformedPayload};
    }

    m_entries = staged;
    m_writeCursor = cursorRes.value();
    m_storedCount = stagedCount;
    m_ttlMs = ttlRes.value();
    m_duplicatesDropped = dropsRes.value();
    return foundation::Status::ok();
}

} // namespace gbx::api::mesh_radio
