/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMeshRadio
 * File:   AckTracker.cpp
 *
 * Fixed-slot pending ACK tracking implementation with exponential retry
 * backoff, relay observation, RTT calculation, and exhaustion eviction.
 */

#include "gbx/Api/MeshRadio/AckTracker.hpp"

#include "gbx/Api/MeshRadio/RadioRegion.hpp"

namespace gbx::api::mesh_radio
{

std::size_t AckTracker::IndexOf(PacketId packetId) const noexcept
{
    for (std::size_t i = 0U; i < kCapacity; ++i)
    {
        if (m_entries[i].active && m_entries[i].packetId == packetId)
        {
            return i;
        }
    }
    return kCapacity;
}

foundation::Status AckTracker::Track(PacketId packetId, MeshProtocolKind protocol,
                                     const NodeIdentity& recipient, std::uint64_t nowMs,
                                     std::uint8_t maxAttempts) noexcept
{
    if (!packetId.is_valid() || maxAttempts == 0U)
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    if (IndexOf(packetId) < kCapacity)
    {
        return foundation::Status{foundation::StatusCode::AlreadyExists};
    }
    for (PendingAckEntry& entry : m_entries)
    {
        if (!entry.active)
        {
            entry = PendingAckEntry{};
            entry.packetId = packetId;
            entry.protocol = protocol;
            entry.recipient = recipient;
            entry.firstSentAtMs = nowMs;
            entry.lastSentAtMs = nowMs;
            entry.nextRetryAtMs = nowMs + ComputeBackoffMs(1U);
            entry.attempts = 1U;
            entry.maxAttempts = maxAttempts;
            entry.relayedHeard = false;
            entry.active = true;
            return foundation::Status::ok();
        }
    }
    return foundation::Status{foundation::StatusCode::QueueFull};
}

foundation::Expected<DeliveryReceipt> AckTracker::MarkRelayed(PacketId packetId,
                                                              const NodeIdentity& reporter,
                                                              std::uint64_t nowMs) noexcept
{
    const std::size_t idx = IndexOf(packetId);
    if (idx >= kCapacity)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::NotFound});
    }
    PendingAckEntry& entry = m_entries[idx];
    entry.relayedHeard = true;

    DeliveryReceipt receipt{};
    receipt.packet_id = entry.packetId;
    receipt.protocol = entry.protocol;
    receipt.stage = DeliveryStage::RelayedHeardByNeighbor;
    receipt.reporting_node = reporter;
    receipt.transmission_attempts = entry.attempts;
    receipt.updated_at_utc = system::UtcTimestamp{static_cast<std::int64_t>(nowMs / 1000ULL)};
    receipt.detail_status = foundation::Status::ok();
    return receipt;
}

foundation::Expected<DeliveryReceipt>
AckTracker::Acknowledge(PacketId packetId, const NodeIdentity& reporter, std::int16_t rssiDbm,
                        std::int8_t snrQuarterDb, std::uint64_t nowMs) noexcept
{
    const std::size_t idx = IndexOf(packetId);
    if (idx >= kCapacity)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::NotFound});
    }
    const PendingAckEntry entry = m_entries[idx];
    m_entries[idx] = PendingAckEntry{};

    // Saturate RTT to uint32_t max and clamp backward clock steps to 0.
    const std::uint64_t rtt = (nowMs >= entry.firstSentAtMs) ? (nowMs - entry.firstSentAtMs) : 0ULL;
    DeliveryReceipt receipt{};
    receipt.packet_id = entry.packetId;
    receipt.protocol = entry.protocol;
    receipt.stage = DeliveryStage::AcknowledgedByRecipient;
    receipt.reporting_node = reporter;
    receipt.transmission_attempts = entry.attempts;
    receipt.round_trip_time_ms =
        (rtt > 0xFFFFFFFFULL) ? 0xFFFFFFFFU : static_cast<std::uint32_t>(rtt);
    receipt.ack_rssi_dbm = rssiDbm;
    receipt.ack_snr_quarter_db = snrQuarterDb;
    receipt.updated_at_utc = system::UtcTimestamp{static_cast<std::int64_t>(nowMs / 1000ULL)};
    receipt.detail_status = foundation::Status::ok();
    return receipt;
}

AckPollAction AckTracker::PollRetryOrExpire(std::uint64_t nowMs,
                                            DeliveryReceipt& outReceipt) noexcept
{
    for (PendingAckEntry& entry : m_entries)
    {
        if (!entry.active || nowMs < entry.nextRetryAtMs)
        {
            continue;
        }
        outReceipt = DeliveryReceipt{};
        outReceipt.packet_id = entry.packetId;
        outReceipt.protocol = entry.protocol;
        outReceipt.reporting_node = entry.recipient;
        outReceipt.updated_at_utc =
            system::UtcTimestamp{static_cast<std::int64_t>(nowMs / 1000ULL)};

        if (entry.attempts >= entry.maxAttempts)
        {
            outReceipt.stage = DeliveryStage::MaxRetransmissionsExceeded;
            outReceipt.transmission_attempts = entry.attempts;
            outReceipt.detail_status = make_mesh_radio_status(MeshRadioError::AckTimedOut);
            entry = PendingAckEntry{};
            return AckPollAction::Exhausted;
        }

        ++entry.attempts;
        entry.lastSentAtMs = nowMs;
        entry.nextRetryAtMs = nowMs + ComputeBackoffMs(entry.attempts);
        outReceipt.stage = DeliveryStage::TransmittedOverAir;
        outReceipt.transmission_attempts = entry.attempts;
        outReceipt.detail_status = foundation::Status::ok();
        return AckPollAction::RetryDue;
    }
    return AckPollAction::None;
}

const PendingAckEntry* AckTracker::Find(PacketId packetId) const noexcept
{
    const std::size_t idx = IndexOf(packetId);
    return (idx < kCapacity) ? &m_entries[idx] : nullptr;
}

std::size_t AckTracker::ActiveCount() const noexcept
{
    std::size_t count = 0U;
    for (const PendingAckEntry& entry : m_entries)
    {
        if (entry.active)
        {
            ++count;
        }
    }
    return count;
}

void AckTracker::Clear() noexcept
{
    m_entries.fill(PendingAckEntry{});
}

} // namespace gbx::api::mesh_radio
