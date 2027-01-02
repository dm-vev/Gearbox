/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   OfflineOutboxStore.cpp
 *
 * Implementation of the bounded FIFO offline outbox ring buffer with
 * exponential retry backoff and atomic CRC-32 checkpoint restore. Zero heap.
 */
#include "gbx/Environment/CompanionSyncService/OfflineOutboxStore.hpp"

#include <cstring>

#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"

namespace gbx::environment::companion_sync_service
{

foundation::Expected<std::uint64_t>
OfflineOutboxStore::Enqueue(OutboxEntryKind kind, std::span<const std::uint8_t> payload,
                            std::uint64_t nowMs, std::uint16_t maxRetries) noexcept
{
    if (!IsValidKind(static_cast<std::uint8_t>(kind)) || maxRetries == 0U)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    if (payload.size() > OutboxEntry::kMaxPayloadBytes)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MessageTooLarge});
    }
    if (m_nextId == UINT64_MAX || m_count >= kCapacity)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::QueueFull});
    }

    const std::size_t slot = (m_head + m_count) % kCapacity;
    OutboxEntry& entry = m_entries[slot];
    entry = OutboxEntry{};
    entry.id = m_nextId++;
    entry.kind = kind;
    entry.retryCount = 0U;
    entry.maxRetries = maxRetries;
    entry.enqueuedAtMs = nowMs;
    entry.nextRetryAtMs = nowMs;
    entry.payloadLen = static_cast<std::uint16_t>(payload.size());
    if (!payload.empty())
    {
        std::memcpy(entry.payload.data(), payload.data(), payload.size());
    }
    m_count += 1U;
    return entry.id;
}

const OutboxEntry* OfflineOutboxStore::PeekReady(std::uint64_t nowMs) const noexcept
{
    for (std::size_t i = 0U; i < m_count; ++i)
    {
        const OutboxEntry& entry = m_entries[(m_head + i) % kCapacity];
        if (!entry.confirmed && entry.retryCount < entry.maxRetries && entry.nextRetryAtMs <= nowMs)
        {
            return &entry;
        }
    }
    return nullptr;
}

const OutboxEntry* OfflineOutboxStore::FindById(std::uint64_t entryId) const noexcept
{
    const std::size_t idx = IndexOfId(entryId);
    if (idx == kCapacity)
    {
        return nullptr;
    }
    return &m_entries[(m_head + idx) % kCapacity];
}

foundation::Status OfflineOutboxStore::Acknowledge(std::uint64_t entryId) noexcept
{
    const std::size_t idx = IndexOfId(entryId);
    if (idx == kCapacity)
    {
        return foundation::StatusCode::NotFound;
    }
    RemoveAtLogicalIndex(idx);
    return foundation::Status::ok();
}

foundation::Expected<bool>
OfflineOutboxStore::RecordFailure(std::uint64_t entryId, std::uint64_t nowMs, bool retain) noexcept
{
    const std::size_t idx = IndexOfId(entryId);
    if (idx == kCapacity)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::NotFound});
    }
    OutboxEntry& entry = m_entries[(m_head + idx) % kCapacity];
    if (entry.confirmed)
        return true;
    if (!retain || entry.retryCount + 1U < entry.maxRetries)
        ++entry.retryCount;
    if (entry.retryCount >= entry.maxRetries)
    {
        RemoveAtLogicalIndex(idx);
        m_droppedPermanentCount += 1U;
        return false;
    }
    const auto delay = ComputeBackoffMs(entry.retryCount);
    entry.nextRetryAtMs = nowMs > UINT64_MAX - delay ? UINT64_MAX : nowMs + delay;
    return true;
}

foundation::Expected<std::size_t>
OfflineOutboxStore::SaveCheckpoint(std::span<std::uint8_t> destination,
                                   std::span<std::uint8_t> scratch) const noexcept
{
    foundation::BinaryWriter writer{scratch};
    if (const auto st = SerializePayload(writer); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    return foundation::CheckpointEnvelope::Seal(kCheckpointMagic, kCheckpointSchemaVersion,
                                                writer.WrittenSpan(), destination);
}

foundation::Status
OfflineOutboxStore::RestoreCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept
{
    const auto payload = foundation::CheckpointEnvelope::Verify(
        kCheckpointMagic, kCheckpointSchemaVersion, envelopeBytes);
    if (!payload.has_value())
    {
        return payload.error();
    }

    std::uint64_t nextId = 1ULL;
    std::uint32_t dropped = 0U;
    std::uint32_t count = 0U;
    if (const auto st = ValidateCheckpointPayload(payload.value(), nextId, dropped, count);
        !st.is_ok())
    {
        return st;
    }

    foundation::BinaryReader reader{payload.value()};
    // Header fields already validated above.
    const auto hdrNext = reader.ReadU64();
    const auto hdrDrop = reader.ReadU32();
    const auto hdrCount = reader.ReadU32();
    if (!hdrNext.has_value() || !hdrDrop.has_value() || !hdrCount.has_value())
    {
        return foundation::StatusCode::CheckpointCorrupt;
    }

    Clear();
    m_nextId = nextId;
    m_droppedPermanentCount = dropped;
    m_count = count;
    for (std::size_t i = 0U; i < m_count; ++i)
    {
        const auto st = DecodeEntry(reader, m_entries[i]);
        if (!st.is_ok())
        {
            Clear();
            return st;
        }
    }
    return foundation::Status::ok();
}

void OfflineOutboxStore::Clear() noexcept
{
    for (OutboxEntry& entry : m_entries)
    {
        entry.payload.fill(0U);
        entry = OutboxEntry{};
    }
    m_head = 0U;
    m_count = 0U;
    m_nextId = 1ULL;
    m_droppedPermanentCount = 0U;
}

std::size_t OfflineOutboxStore::IndexOfId(std::uint64_t entryId) const noexcept
{
    if (entryId == 0ULL)
    {
        return kCapacity;
    }
    for (std::size_t i = 0U; i < m_count; ++i)
    {
        if (m_entries[(m_head + i) % kCapacity].id == entryId)
        {
            return i;
        }
    }
    return kCapacity;
}

void OfflineOutboxStore::RemoveAtLogicalIndex(std::size_t logicalIndex) noexcept
{
    for (std::size_t i = logicalIndex; i + 1U < m_count; ++i)
    {
        m_entries[(m_head + i) % kCapacity] = m_entries[(m_head + i + 1U) % kCapacity];
    }
    m_count -= 1U;
    if (m_count == 0U)
    {
        m_head = 0U;
    }
}

foundation::Status
OfflineOutboxStore::SerializePayload(foundation::BinaryWriter& writer) const noexcept
{
    const bool hdrOk = writer.WriteU64(m_nextId).is_ok() &&
                       writer.WriteU32(m_droppedPermanentCount).is_ok() &&
                       writer.WriteU32(static_cast<std::uint32_t>(m_count)).is_ok();
    if (!hdrOk)
    {
        return writer.GetStatus();
    }
    for (std::size_t i = 0U; i < m_count; ++i)
    {
        const OutboxEntry& entry = m_entries[(m_head + i) % kCapacity];
        const bool ok =
            writer.WriteU64(entry.id).is_ok() &&
            writer
                .WriteU8(static_cast<std::uint8_t>(entry.kind) |
                         (entry.confirmed ? OutboxEntry::kConfirmed : 0U))
                .is_ok() &&
            writer.WriteU16(entry.retryCount).is_ok() &&
            writer.WriteU16(entry.maxRetries).is_ok() &&
            writer.WriteU64(entry.enqueuedAtMs).is_ok() &&
            writer.WriteU64(entry.confirmed ? entry.remoteId : entry.nextRetryAtMs).is_ok() &&
            writer.WriteU16(entry.payloadLen).is_ok() &&
            writer.WriteBytes(entry.PayloadSpan()).is_ok();
        if (!ok)
        {
            return writer.GetStatus();
        }
    }
    return foundation::Status::ok();
}

foundation::Status OfflineOutboxStore::DecodeEntry(foundation::BinaryReader& reader,
                                                   OutboxEntry& outEntry) noexcept
{
    const auto id = reader.ReadU64();
    const auto rawKind = reader.ReadU8();
    const auto retries = reader.ReadU16();
    const auto maxRetries = reader.ReadU16();
    const auto enqueued = reader.ReadU64();
    const auto nextRetry = reader.ReadU64();
    const auto payloadLen = reader.ReadU16();
    if (!id.has_value() || !rawKind.has_value() || !retries.has_value() ||
        !maxRetries.has_value() || !enqueued.has_value() || !nextRetry.has_value() ||
        !payloadLen.has_value())
    {
        return foundation::StatusCode::CheckpointCorrupt;
    }
    const auto kind = static_cast<std::uint8_t>(*rawKind & ~OutboxEntry::kConfirmed);
    if (id.value() == 0ULL || !IsValidKind(kind) || maxRetries.value() == 0U ||
        retries.value() >= maxRetries.value() || payloadLen.value() > OutboxEntry::kMaxPayloadBytes)
    {
        return foundation::StatusCode::CheckpointCorrupt;
    }
    const auto bytes = reader.SliceBytes(payloadLen.value());
    if (!bytes.has_value())
    {
        return foundation::StatusCode::CheckpointCorrupt;
    }
    outEntry = OutboxEntry{};
    outEntry.id = id.value();
    outEntry.kind = static_cast<OutboxEntryKind>(kind);
    outEntry.confirmed = (*rawKind & OutboxEntry::kConfirmed) != 0;
    outEntry.remoteId = outEntry.confirmed ? *nextRetry : 0;
    outEntry.retryCount = retries.value();
    outEntry.maxRetries = maxRetries.value();
    outEntry.enqueuedAtMs = enqueued.value();
    outEntry.nextRetryAtMs = nextRetry.value();
    outEntry.payloadLen = payloadLen.value();
    if (!bytes.value().empty())
    {
        std::memcpy(outEntry.payload.data(), bytes.value().data(), bytes.value().size());
    }
    return foundation::Status::ok();
}

foundation::Status
OfflineOutboxStore::ValidateCheckpointPayload(std::span<const std::uint8_t> payload,
                                              std::uint64_t& outNextId, std::uint32_t& outDropped,
                                              std::uint32_t& outCount) noexcept
{
    foundation::BinaryReader reader{payload};
    const auto nextId = reader.ReadU64();
    const auto dropped = reader.ReadU32();
    const auto count = reader.ReadU32();
    if (!nextId.has_value() || !dropped.has_value() || !count.has_value())
    {
        return foundation::StatusCode::CheckpointCorrupt;
    }
    if (nextId.value() == 0ULL || count.value() > kCapacity)
    {
        return foundation::StatusCode::CheckpointCorrupt;
    }
    // Validate every entry and reject duplicate IDs before mutating live state.
    OutboxEntry scratch{};
    std::array<std::uint64_t, kCapacity> seenIds{};
    for (std::uint32_t i = 0U; i < count.value(); ++i)
    {
        if (const auto st = DecodeEntry(reader, scratch); !st.is_ok())
        {
            return st;
        }
        if (scratch.id >= nextId.value())
        {
            return foundation::StatusCode::CheckpointCorrupt;
        }
        for (std::uint32_t j = 0U; j < i; ++j)
        {
            if (seenIds[j] == scratch.id)
            {
                return foundation::StatusCode::CheckpointCorrupt;
            }
        }
        seenIds[i] = scratch.id;
    }
    if (!reader.IsAtEnd())
    {
        return foundation::StatusCode::CheckpointCorrupt;
    }
    outNextId = nextId.value();
    outDropped = dropped.value();
    outCount = count.value();
    return foundation::Status::ok();
}

} // namespace gbx::environment::companion_sync_service
