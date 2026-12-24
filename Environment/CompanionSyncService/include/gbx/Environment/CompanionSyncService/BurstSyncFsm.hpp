#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Environment/CompanionSyncService/OfflineOutboxStore.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::companion_sync_service
{

enum class BurstSyncState : std::uint8_t
{
    Idle = 0U,
    Connecting = 1U,
    Syncing = 2U,
    Flushing = 3U,
    Cooldown = 4U,
};

struct BurstSyncConfig
{
    std::uint64_t burstLeaseMs{15000ULL};
    std::uint64_t cooldownMs{30000ULL};
    std::uint8_t maxFlushPerBurst{16U};
};

struct BurstSyncMetrics
{
    std::uint32_t burstsStarted{0U};
    std::uint32_t burstsCompleted{0U};
    std::uint32_t leaseTimeouts{0U};
    std::uint32_t offlineQueued{0U};
    std::uint32_t itemsFlushed{0U};
    std::uint32_t itemsFailed{0U};
};

// Clock-injected burst Wi-Fi sync state machine:
//   Idle -> Connecting -> Syncing -> Flushing -> Cooldown -> Idle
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

    [[nodiscard]] foundation::Expected<std::uint64_t>
    QueueOffline(OutboxEntryKind kind, std::span<const std::uint8_t> payload,
                 std::uint64_t nowMs) noexcept;

    [[nodiscard]] foundation::Status RequestBurst(std::uint64_t nowMs,
                                                  bool networkAvailable) noexcept;
    [[nodiscard]] foundation::Status OnConnected(std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status OnDeltasSynced(std::uint64_t nowMs) noexcept;
    [[nodiscard]] const OutboxEntry* NextPendingToFlush(std::uint64_t nowMs) const noexcept;
    [[nodiscard]] foundation::Status OnItemAcked(std::uint64_t entryId,
                                                 std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status OnItemFailed(std::uint64_t entryId,
                                                  std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status CompleteFlushIfEmpty(std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status Tick(std::uint64_t nowMs) noexcept;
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
