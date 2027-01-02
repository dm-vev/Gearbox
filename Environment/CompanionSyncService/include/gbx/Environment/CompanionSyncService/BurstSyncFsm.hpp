/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   BurstSyncFsm.hpp
 *
 * Clock-injected burst Wi-Fi sync state machine interface coordinating
 * short radio leases, offline outbox flushing, and cooldown gating.
 * Zero-heap fixed state driven exclusively by caller-supplied timestamps.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Environment/CompanionSyncService/OfflineOutboxStore.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::companion_sync_service
{

/// Lifecycle state of a single burst synchronization session.
enum class BurstSyncState : std::uint8_t
{
    Idle = 0U,
    Connecting = 1U,
    Syncing = 2U,
    Flushing = 3U,
    Cooldown = 4U,
};

/// Timing and throughput limits governing each sync burst.
struct BurstSyncConfig
{
    std::uint64_t burstLeaseMs{15000ULL}; ///< Max active radio window per burst.
    std::uint64_t cooldownMs{30000ULL};   ///< Quiet period required before next burst.
    std::uint8_t maxFlushPerBurst{16U};   ///< Cap on outbox entries flushed per burst.
};

/// Monotonic diagnostic counters for burst sync activity.
struct BurstSyncMetrics
{
    std::uint32_t burstsStarted{0U};
    std::uint32_t burstsCompleted{0U};
    std::uint32_t leaseTimeouts{0U};
    std::uint32_t offlineQueued{0U};
    std::uint32_t itemsFlushed{0U};
    std::uint32_t itemsFailed{0U};
};

/// Clock-injected burst Wi-Fi sync state machine:
/// Idle -> Connecting -> Syncing -> Flushing -> Cooldown -> Idle.
class BurstSyncFsm
{
public:
    explicit BurstSyncFsm(OfflineOutboxStore& outbox, BurstSyncConfig config = {}) noexcept;

    [[nodiscard]] BurstSyncState State() const noexcept { return m_state; }
    [[nodiscard]] const BurstSyncConfig& Config() const noexcept { return m_config; }
    [[nodiscard]] const BurstSyncMetrics& Metrics() const noexcept { return m_metrics; }
    [[nodiscard]] bool IsRadioActive() const noexcept
    {
        return m_state == BurstSyncState::Connecting || m_state == BurstSyncState::Syncing ||
               m_state == BurstSyncState::Flushing;
    }

    /// Enqueues an outbound item into the backing outbox and increments metrics.
    [[nodiscard]] foundation::Expected<std::uint64_t>
    QueueOffline(OutboxEntryKind kind, std::span<const std::uint8_t> payload,
                 std::uint64_t nowMs) noexcept;

    /// Transitions Idle (or expired Cooldown) to Connecting when network is up.
    [[nodiscard]] foundation::Status RequestBurst(std::uint64_t nowMs,
                                                  bool networkAvailable) noexcept;
    /// Advances Connecting -> Syncing after link establishment.
    [[nodiscard]] foundation::Status OnConnected(std::uint64_t nowMs) noexcept;
    /// Advances Syncing -> Flushing once inbound deltas are synchronized.
    [[nodiscard]] foundation::Status OnDeltasSynced(std::uint64_t nowMs) noexcept;
    /// Returns the next ready outbox item while Flushing within lease and cap.
    [[nodiscard]] const OutboxEntry* NextPendingToFlush(std::uint64_t nowMs) const noexcept;
    /// Removes an acknowledged entry and enters Cooldown when burst completes.
    [[nodiscard]] foundation::Status OnItemAcked(std::uint64_t entryId,
                                                 std::uint64_t nowMs) noexcept;
    /// Records a delivery failure and enters Cooldown if no ready items remain.
    [[nodiscard]] foundation::Status OnItemFailed(std::uint64_t entryId, std::uint64_t nowMs,
                                                  bool retain = false) noexcept;
    /// Exits Flushing to Cooldown when the queue is drained or burst cap is hit.
    [[nodiscard]] foundation::Status CompleteFlushIfEmpty(std::uint64_t nowMs) noexcept;
    /// Enforces lease expiration and transitions expired Cooldown back to Idle.
    [[nodiscard]] foundation::Status Tick(std::uint64_t nowMs) noexcept;
    /// Forces the state machine back to Idle without altering outbox contents.
    void Reset(std::uint64_t nowMs) noexcept;

private:
    [[nodiscard]] bool IsLeaseExpired(std::uint64_t nowMs) const noexcept;
    void EnterCooldown(std::uint64_t nowMs, bool timedOut) noexcept;

    OfflineOutboxStore& m_outbox;
    BurstSyncConfig m_config{};
    BurstSyncState m_state{BurstSyncState::Idle};
    std::uint64_t m_burstStartMs{0ULL};
    std::uint64_t m_cooldownUntilMs{0ULL};
    std::uint8_t m_flushedInBurst{0U};
    BurstSyncMetrics m_metrics{};
};

} // namespace gbx::environment::companion_sync_service
