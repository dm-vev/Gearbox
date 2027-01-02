/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   OfflineOutboxStore.hpp
 *
 * Bounded FIFO offline outbox queue interface with exponential retry backoff,
 * drop-on-ack semantics, and atomic CRC-32 CheckpointEnvelope persistence.
 * Zero-heap fixed ring buffer storing up to kCapacity entries.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::foundation
{
class BinaryReader;
class BinaryWriter;
} // namespace gbx::foundation

namespace gbx::environment::companion_sync_service
{

/// Payload category for queued companion-bridge outbound items.
enum class OutboxEntryKind : std::uint8_t
{
    TelegramReply = 1U,
    MailDraft = 2U,
    AiPrompt = 3U,
};

/// Single fixed-capacity record stored in OfflineOutboxStore.
struct OutboxEntry
{
    static constexpr std::size_t kMaxPayloadBytes = 384U;

    std::uint64_t id{0ULL};
    OutboxEntryKind kind{OutboxEntryKind::TelegramReply};
    std::uint16_t retryCount{0U};
    std::uint16_t maxRetries{5U};
    std::uint64_t enqueuedAtMs{0ULL};
    std::uint64_t nextRetryAtMs{0ULL};
    // The wire kind's high bit marks a receipt. Confirmed entries use the retry
    // timestamp slot for the remote ID and must never be offered to transport.
    static constexpr std::uint8_t kConfirmed = 0x80U;
    bool confirmed{};
    std::uint64_t remoteId{};
    std::uint16_t payloadLen{0U};
    std::array<std::uint8_t, kMaxPayloadBytes> payload{};

    /// Returns a read-only view over the populated bytes of payload.
    [[nodiscard]] std::span<const std::uint8_t> PayloadSpan() const noexcept
    {
        return std::span<const std::uint8_t>{payload.data(), payloadLen};
    }
};

/// Bounded FIFO offline outbox queue with exponential retry backoff,
/// drop-on-ack, and atomic CRC-32 CheckpointEnvelope persistence.
class OfflineOutboxStore
{
public:
    static constexpr std::size_t kCapacity = 8U;
    static constexpr std::uint32_t kCheckpointMagic = 0x584F4247U;
    static constexpr std::uint32_t kCheckpointSchemaVersion = 1U;
    static constexpr std::uint64_t kBaseBackoffMs = 1000ULL;
    static constexpr std::uint64_t kMaxBackoffMs = 60000ULL;
    static constexpr std::size_t kPayloadHeaderBytes = 16U;
    static constexpr std::size_t kEntryFixedWireBytes = 31U;
    static constexpr std::size_t kMaxSerializedPayloadBytes =
        kPayloadHeaderBytes + kCapacity * (kEntryFixedWireBytes + OutboxEntry::kMaxPayloadBytes);
    static constexpr std::size_t kMaxCheckpointBytes =
        foundation::CheckpointHeader::kEncodedBytes + kMaxSerializedPayloadBytes;

    [[nodiscard]] static constexpr bool IsValidKind(std::uint8_t rawKind) noexcept
    {
        switch (static_cast<OutboxEntryKind>(rawKind))
        {
        case OutboxEntryKind::TelegramReply:
        case OutboxEntryKind::MailDraft:
        case OutboxEntryKind::AiPrompt:
            return true;
        }
        return false;
    }

    [[nodiscard]] static constexpr std::uint64_t ComputeBackoffMs(std::uint16_t retryCount) noexcept
    {
        if (retryCount == 0U)
        {
            return 0ULL;
        }
        const std::uint32_t shift = (retryCount - 1U) < 6U ? (retryCount - 1U) : 6U;
        const std::uint64_t delay = kBaseBackoffMs << shift;
        return delay > kMaxBackoffMs ? kMaxBackoffMs : delay;
    }

    [[nodiscard]] foundation::Expected<std::uint64_t>
    Enqueue(OutboxEntryKind kind, std::span<const std::uint8_t> payload, std::uint64_t nowMs,
            std::uint16_t maxRetries = 5U) noexcept;

    // Retry deadlines refer to the previous boot's monotonic clock.
    void Resume() noexcept
    {
        for (auto& entry : m_entries)
            entry.nextRetryAtMs = 0;
    }

    [[nodiscard]] const OutboxEntry* PeekReady(std::uint64_t nowMs) const noexcept;
    [[nodiscard]] const OutboxEntry* FindById(std::uint64_t entryId) const noexcept;
    [[nodiscard]] bool Confirm(std::uint64_t id, std::uint64_t remote) noexcept
    {
        const auto idx = IndexOfId(id);
        if (idx == kCapacity)
            return false;
        auto& item = m_entries[(m_head + idx) % kCapacity];
        item.confirmed = true;
        item.remoteId = remote;
        return true;
    }
    [[nodiscard]] foundation::Status Acknowledge(std::uint64_t entryId) noexcept;

    // Keep FIFO order, correlation ID and backoff unchanged if the disk rejects cancellation.
    template <typename Save> [[nodiscard]] bool Cancel(std::uint64_t entryId, Save save) noexcept
    {
        const auto index = IndexOfId(entryId);
        if (index == kCapacity)
            return false;
        const auto head = m_head;
        const auto original = *At(index);
        RemoveAtLogicalIndex(index);
        if (save().is_ok())
            return true;
        m_head = head;
        for (auto i = m_count; i > index; --i)
            m_entries[(head + i) % kCapacity] = *At(i - 1);
        m_entries[(head + index) % kCapacity] = original;
        ++m_count;
        return false;
    }

    /// Returns true if entry remains queued with backoff, false if permanently dropped.
    [[nodiscard]] foundation::Expected<bool>
    RecordFailure(std::uint64_t entryId, std::uint64_t nowMs, bool retain = false) noexcept;

    /// Serializes queue state into a CRC-32 sealed CheckpointEnvelope.
    [[nodiscard]] foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination,
                   std::span<std::uint8_t> scratch) const noexcept;

    /// Atomically validates the full envelope and every entry before replacing queue state.
    [[nodiscard]] foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept;

    // A reboot resets the monotonic epoch. Resume with at most one backoff interval.
    void RebaseRetries(std::uint64_t nowMs) noexcept
    {
        for (std::size_t i = 0; i < m_count; ++i)
        {
            auto& item = m_entries[(m_head + i) % kCapacity];
            item.enqueuedAtMs = nowMs;
            const auto delay = ComputeBackoffMs(item.retryCount);
            item.nextRetryAtMs = nowMs > UINT64_MAX - delay ? UINT64_MAX : nowMs + delay;
        }
    }
    [[nodiscard]] const OutboxEntry* At(std::size_t i) const noexcept
    {
        return i < m_count ? &m_entries[(m_head + i) % kCapacity] : nullptr;
    }
    void Clear() noexcept;

    [[nodiscard]] std::size_t Count() const noexcept { return m_count; }
    [[nodiscard]] bool IsEmpty() const noexcept { return m_count == 0U; }
    [[nodiscard]] bool IsFull() const noexcept { return m_count >= kCapacity; }
    [[nodiscard]] std::uint32_t DroppedPermanentCount() const noexcept
    {
        return m_droppedPermanentCount;
    }
    [[nodiscard]] std::uint64_t NextId() const noexcept { return m_nextId; }

private:
    [[nodiscard]] std::size_t IndexOfId(std::uint64_t entryId) const noexcept;
    void RemoveAtLogicalIndex(std::size_t logicalIndex) noexcept;
    [[nodiscard]] foundation::Status
    SerializePayload(foundation::BinaryWriter& writer) const noexcept;
    [[nodiscard]] static foundation::Status DecodeEntry(foundation::BinaryReader& reader,
                                                        OutboxEntry& outEntry) noexcept;
    [[nodiscard]] static foundation::Status
    ValidateCheckpointPayload(std::span<const std::uint8_t> payload, std::uint64_t& outNextId,
                              std::uint32_t& outDropped, std::uint32_t& outCount) noexcept;

    std::array<OutboxEntry, kCapacity> m_entries{};
    std::size_t m_head{0U};
    std::size_t m_count{0U};
    std::uint64_t m_nextId{1ULL};
    std::uint32_t m_droppedPermanentCount{0U};
};

} // namespace gbx::environment::companion_sync_service
