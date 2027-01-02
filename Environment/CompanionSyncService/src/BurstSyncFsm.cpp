/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   BurstSyncFsm.cpp
 *
 * State transition implementation for the clock-injected burst Wi-Fi sync
 * state machine enforcing lease deadlines and cooldown backoff. Zero heap.
 */
#include "gbx/Environment/CompanionSyncService/BurstSyncFsm.hpp"

namespace gbx::environment::companion_sync_service
{

BurstSyncFsm::BurstSyncFsm(OfflineOutboxStore& outbox, BurstSyncConfig config) noexcept
    : m_outbox(outbox)
    , m_config(config)
{
}

foundation::Expected<std::uint64_t>
BurstSyncFsm::QueueOffline(OutboxEntryKind kind, std::span<const std::uint8_t> payload,
                           std::uint64_t nowMs) noexcept
{
    const auto id = m_outbox.Enqueue(kind, payload, nowMs);
    if (id.has_value())
    {
        m_metrics.offlineQueued += 1U;
    }
    return id;
}

foundation::Status BurstSyncFsm::RequestBurst(std::uint64_t nowMs, bool networkAvailable) noexcept
{
    // Allow immediate transition out of Cooldown once the quiet window elapses.
    if (m_state == BurstSyncState::Cooldown)
    {
        if (nowMs < m_cooldownUntilMs)
        {
            return foundation::StatusCode::Busy;
        }
        m_state = BurstSyncState::Idle;
    }
    if (m_state != BurstSyncState::Idle)
    {
        return foundation::StatusCode::Busy;
    }
    if (!networkAvailable)
    {
        return foundation::StatusCode::DeviceOffline;
    }
    m_state = BurstSyncState::Connecting;
    m_burstStartMs = nowMs;
    m_flushedInBurst = 0U;
    m_metrics.burstsStarted += 1U;
    return foundation::Status::ok();
}

foundation::Status BurstSyncFsm::OnConnected(std::uint64_t nowMs) noexcept
{
    if (m_state != BurstSyncState::Connecting)
    {
        return foundation::StatusCode::InvalidState;
    }
    if (IsLeaseExpired(nowMs))
    {
        EnterCooldown(nowMs, true);
        return foundation::StatusCode::TimedOut;
    }
    m_state = BurstSyncState::Syncing;
    return foundation::Status::ok();
}

foundation::Status BurstSyncFsm::OnDeltasSynced(std::uint64_t nowMs) noexcept
{
    if (m_state != BurstSyncState::Syncing)
    {
        return foundation::StatusCode::InvalidState;
    }
    if (IsLeaseExpired(nowMs))
    {
        EnterCooldown(nowMs, true);
        return foundation::StatusCode::TimedOut;
    }
    m_state = BurstSyncState::Flushing;
    return foundation::Status::ok();
}

const OutboxEntry* BurstSyncFsm::NextPendingToFlush(std::uint64_t nowMs) const noexcept
{
    if (m_state != BurstSyncState::Flushing || IsLeaseExpired(nowMs) ||
        m_flushedInBurst >= m_config.maxFlushPerBurst)
    {
        return nullptr;
    }
    return m_outbox.PeekReady(nowMs);
}

foundation::Status BurstSyncFsm::OnItemAcked(std::uint64_t entryId, std::uint64_t nowMs) noexcept
{
    if (m_state != BurstSyncState::Flushing)
    {
        return foundation::StatusCode::InvalidState;
    }
    if (IsLeaseExpired(nowMs))
    {
        EnterCooldown(nowMs, true);
        return foundation::StatusCode::TimedOut;
    }
    const foundation::Status st = m_outbox.Acknowledge(entryId);
    if (!st.is_ok())
    {
        return st;
    }
    m_metrics.itemsFlushed += 1U;
    m_flushedInBurst = static_cast<std::uint8_t>(m_flushedInBurst + 1U);
    if (m_flushedInBurst >= m_config.maxFlushPerBurst || m_outbox.PeekReady(nowMs) == nullptr)
    {
        EnterCooldown(nowMs, false);
    }
    return foundation::Status::ok();
}

foundation::Status BurstSyncFsm::OnItemFailed(std::uint64_t entryId, std::uint64_t nowMs,
                                              bool retain) noexcept
{
    if (m_state != BurstSyncState::Flushing)
    {
        return foundation::StatusCode::InvalidState;
    }
    if (IsLeaseExpired(nowMs))
    {
        EnterCooldown(nowMs, true);
        return foundation::StatusCode::TimedOut;
    }
    const auto retained = m_outbox.RecordFailure(entryId, nowMs, retain);
    if (!retained.has_value())
    {
        return retained.error();
    }
    m_metrics.itemsFailed += 1U;
    if (m_outbox.PeekReady(nowMs) == nullptr)
    {
        EnterCooldown(nowMs, false);
    }
    return foundation::Status::ok();
}

foundation::Status BurstSyncFsm::CompleteFlushIfEmpty(std::uint64_t nowMs) noexcept
{
    if (m_state != BurstSyncState::Flushing)
    {
        return foundation::StatusCode::InvalidState;
    }
    if (IsLeaseExpired(nowMs))
    {
        EnterCooldown(nowMs, true);
        return foundation::StatusCode::TimedOut;
    }
    if (m_flushedInBurst >= m_config.maxFlushPerBurst || m_outbox.PeekReady(nowMs) == nullptr)
    {
        EnterCooldown(nowMs, false);
    }
    return foundation::Status::ok();
}

foundation::Status BurstSyncFsm::Tick(std::uint64_t nowMs) noexcept
{
    if (IsRadioActive() && IsLeaseExpired(nowMs))
    {
        EnterCooldown(nowMs, true);
        return foundation::StatusCode::TimedOut;
    }
    if (m_state == BurstSyncState::Cooldown && nowMs >= m_cooldownUntilMs)
    {
        m_state = BurstSyncState::Idle;
    }
    return foundation::Status::ok();
}

void BurstSyncFsm::Reset(std::uint64_t nowMs) noexcept
{
    m_state = BurstSyncState::Idle;
    m_burstStartMs = nowMs;
    m_cooldownUntilMs = 0ULL;
    m_flushedInBurst = 0U;
}

bool BurstSyncFsm::IsLeaseExpired(std::uint64_t nowMs) const noexcept
{
    // Guard against clock skew moving nowMs before burst start.
    return nowMs >= m_burstStartMs && (nowMs - m_burstStartMs) >= m_config.burstLeaseMs;
}

void BurstSyncFsm::EnterCooldown(std::uint64_t nowMs, bool timedOut) noexcept
{
    m_state = BurstSyncState::Cooldown;
    m_cooldownUntilMs = nowMs + m_config.cooldownMs;
    m_flushedInBurst = 0U;
    if (timedOut)
    {
        m_metrics.leaseTimeouts += 1U;
    }
    else
    {
        m_metrics.burstsCompleted += 1U;
    }
}

} // namespace gbx::environment::companion_sync_service
