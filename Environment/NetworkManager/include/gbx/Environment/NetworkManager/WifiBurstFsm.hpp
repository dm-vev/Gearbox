/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   WifiBurstFsm.hpp
 *
 * On-demand Wi-Fi burst lifecycle state machine with airplane-mode override,
 * background lease coalescing, TTL reaping, and SoftAP client cap. Zero heap.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::network_manager
{

/// Lifecycle state of the on-demand Wi-Fi radio controller.
enum class WifiBurstState : std::uint8_t
{
    Off = 0U,
    Scanning = 1U,
    Connecting = 2U,
    Connected = 3U,
    BurstLease = 4U,
    Sleeping = 5U,
    AirplaneBlocked = 6U,
};

/// Scheduling urgency controlling whether background wake coalescing applies.
enum class WifiLeasePriority : std::uint8_t
{
    Background = 0U,
    Interactive = 1U,
};

/// Timeout, coalescing, and SoftAP capacity limits for WifiBurstFsm.
struct WifiBurstConfig
{
    std::uint64_t scanTimeoutMs{5000ULL};
    std::uint64_t connectTimeoutMs{8000ULL};
    std::uint64_t defaultLeaseTtlMs{30000ULL};
    std::uint64_t coalesceWindowMs{5000ULL};
    std::uint64_t sleepIdleMs{10000ULL};
    std::uint8_t maxSoftApClients{4U};
};

/// Active lease slot tracking owner PID, priority, and expiry timestamp.
struct WifiLeaseRecord
{
    std::uint32_t id{0U};
    std::uint32_t ownerPid{0U};
    WifiLeasePriority priority{WifiLeasePriority::Background};
    std::uint64_t acquiredMs{0ULL};
    std::uint64_t expiresMs{0ULL};
    bool active{false};
};

/// Result returned when RequestLease() grants or coalesces a radio lease.
struct WifiLeaseGrant
{
    std::uint32_t leaseId{0U};
    bool coalesced{false};
    std::uint64_t wakeScheduledMs{0ULL};
    WifiBurstState stateAfter{WifiBurstState::Off};
};

/// Monotonic counters summarizing Wi-Fi burst lifecycle events.
struct WifiBurstMetrics
{
    std::uint32_t leasesGranted{0U};
    std::uint32_t leasesCoalesced{0U};
    std::uint32_t leasesReleased{0U};
    std::uint32_t leasesReaped{0U};
    std::uint32_t softApAttached{0U};
    std::uint32_t softApRejected{0U};
    std::uint32_t scanTimeouts{0U};
    std::uint32_t connectTimeouts{0U};
    std::uint32_t airplaneTransitions{0U};
    std::uint32_t sleepEntries{0U};
};

/// On-demand Wi-Fi burst lifecycle FSM:
/// Off -> Scanning -> Connecting -> Connected -> BurstLease -> Sleeping -> Off
/// with AirplaneBlocked override, lease coalescing, TTL reaping, and SoftAP cap.
class WifiBurstFsm
{
public:
    static constexpr std::size_t kMaxLeases = 16U;
    static constexpr std::size_t kMaxSoftApSlots = 8U;

    explicit WifiBurstFsm(WifiBurstConfig config = {}) noexcept;

    [[nodiscard]] WifiBurstState State() const noexcept { return m_state; }
    [[nodiscard]] bool HasLease(std::uint32_t id) const noexcept
    {
        for (const auto& lease : m_leases)
            if (lease.active && lease.id == id)
                return true;
        return false;
    }
    [[nodiscard]] std::size_t ActiveLeaseCount() const noexcept { return m_activeLeaseCount; }
    [[nodiscard]] std::size_t SoftApClientCount() const noexcept { return m_softApCount; }
    [[nodiscard]] bool IsCoalescing() const noexcept { return m_coalesceArmed; }
    [[nodiscard]] const WifiBurstMetrics& Metrics() const noexcept { return m_metrics; }
    [[nodiscard]] const WifiBurstConfig& Config() const noexcept { return m_config; }

    void SetAirplaneMode(bool enabled, std::uint64_t nowMs) noexcept;

    [[nodiscard]] foundation::Expected<WifiLeaseGrant> RequestLease(std::uint32_t ownerPid,
                                                                    WifiLeasePriority priority,
                                                                    std::uint64_t ttlMs,
                                                                    std::uint64_t nowMs) noexcept;

    [[nodiscard]] foundation::Status RenewLease(std::uint32_t leaseId, std::uint64_t ttlMs,
                                                std::uint64_t nowMs) noexcept;

    [[nodiscard]] foundation::Status ReleaseLease(std::uint32_t leaseId,
                                                  std::uint64_t nowMs) noexcept;

    std::size_t ReleaseProcessLeases(std::uint32_t ownerPid, std::uint64_t nowMs) noexcept;

    [[nodiscard]] foundation::Status OnScanComplete(bool apFound, std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status OnConnected(std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status EnterBurstLease(std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status Tick(std::uint64_t nowMs) noexcept;

    [[nodiscard]] foundation::Status AttachSoftApClient(std::uint32_t clientId,
                                                        std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status DetachSoftApClient(std::uint32_t clientId) noexcept;

private:
    std::size_t ReapExpiredLeases(std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status CheckTransitionFrom(WifiBurstState required) const noexcept
    {
        if (m_state == WifiBurstState::AirplaneBlocked)
        {
            return foundation::StatusCode::DeviceOffline;
        }
        return (m_state == required) ? foundation::Status::ok()
                                     : foundation::Status{foundation::StatusCode::InvalidState};
    }
    void SetState(WifiBurstState next, std::uint64_t nowMs) noexcept
    {
        m_state = next;
        m_stateEnteredMs = nowMs;
    }
    void TransitionToSleeping(std::uint64_t nowMs) noexcept
    {
        m_sleepEnteredMs = nowMs;
        SetState(WifiBurstState::Sleeping, nowMs);
        ++m_metrics.sleepEntries;
    }
    void StartScanning(std::uint64_t nowMs) noexcept
    {
        m_coalesceArmed = false;
        m_coalesceWakeMs = 0ULL;
        SetState(WifiBurstState::Scanning, nowMs);
    }
    void MaybeSleepIfIdle(std::uint64_t nowMs) noexcept
    {
        if (m_activeLeaseCount == 0U)
        {
            m_coalesceArmed = false;
            if (m_state == WifiBurstState::BurstLease || m_state == WifiBurstState::Connected)
            {
                TransitionToSleeping(nowMs);
            }
        }
    }
    [[nodiscard]] WifiLeaseRecord* FindFreeLeaseSlot() noexcept
    {
        for (WifiLeaseRecord& slot : m_leases)
        {
            if (!slot.active)
            {
                return &slot;
            }
        }
        return nullptr;
    }

    WifiBurstConfig m_config{};
    WifiBurstState m_state{WifiBurstState::Off};
    std::array<WifiLeaseRecord, kMaxLeases> m_leases{};
    std::size_t m_activeLeaseCount{0U};
    std::uint32_t m_nextLeaseId{1U};
    std::array<std::uint32_t, kMaxSoftApSlots> m_softApClients{};
    std::size_t m_softApCount{0U};
    bool m_coalesceArmed{false};
    std::uint64_t m_coalesceWakeMs{0ULL};
    std::uint64_t m_stateEnteredMs{0ULL};
    std::uint64_t m_sleepEnteredMs{0ULL};
    WifiBurstMetrics m_metrics{};
};

} // namespace gbx::environment::network_manager
