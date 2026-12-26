/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   WifiBurstFsm.cpp
 *
 * State transition implementation for WifiBurstFsm lease coalescing, timeout
 * recovery, airplane-mode teardown, and SoftAP client tracking. Zero heap.
 */
#include "gbx/Environment/NetworkManager/WifiBurstFsm.hpp"

namespace gbx::environment::network_manager
{

WifiBurstFsm::WifiBurstFsm(WifiBurstConfig config) noexcept
    : m_config(config)
{
    if (m_config.maxSoftApClients > kMaxSoftApSlots)
    {
        m_config.maxSoftApClients = static_cast<std::uint8_t>(kMaxSoftApSlots);
    }
}

void WifiBurstFsm::SetAirplaneMode(bool enabled, std::uint64_t nowMs) noexcept
{
    if (enabled)
    {
        if (m_state != WifiBurstState::AirplaneBlocked)
        {
            ++m_metrics.airplaneTransitions;
        }
        m_leases.fill(WifiLeaseRecord{});
        m_activeLeaseCount = 0U;
        m_softApClients.fill(0U);
        m_softApCount = 0U;
        m_coalesceArmed = false;
        m_coalesceWakeMs = 0ULL;
        m_state = WifiBurstState::AirplaneBlocked;
        m_stateEnteredMs = nowMs;
        return;
    }
    if (m_state == WifiBurstState::AirplaneBlocked)
    {
        ++m_metrics.airplaneTransitions;
        m_state = WifiBurstState::Off;
        m_stateEnteredMs = nowMs;
    }
}

foundation::Expected<WifiLeaseGrant> WifiBurstFsm::RequestLease(std::uint32_t ownerPid,
                                                                WifiLeasePriority priority,
                                                                std::uint64_t ttlMs,
                                                                std::uint64_t nowMs) noexcept
{
    if (m_state == WifiBurstState::AirplaneBlocked)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::DeviceOffline});
    }
    const std::uint64_t effectiveTtl = (ttlMs > 0ULL) ? ttlMs : m_config.defaultLeaseTtlMs;
    if (effectiveTtl == 0ULL)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    static_cast<void>(ReapExpiredLeases(nowMs));
    WifiLeaseRecord* slot = FindFreeLeaseSlot();
    if (slot == nullptr)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::QuotaExceeded});
    }
    const std::uint32_t leaseId = m_nextLeaseId++;
    *slot = WifiLeaseRecord{leaseId, ownerPid, priority, nowMs, nowMs + effectiveTtl, true};
    ++m_activeLeaseCount;
    ++m_metrics.leasesGranted;

    WifiLeaseGrant grant{leaseId, false, 0ULL, m_state};
    const bool radioAwake =
        m_state == WifiBurstState::Scanning || m_state == WifiBurstState::Connecting ||
        m_state == WifiBurstState::Connected || m_state == WifiBurstState::BurstLease;
    if (radioAwake)
    {
        grant.coalesced = true;
        ++m_metrics.leasesCoalesced;
        if (m_state == WifiBurstState::Connected)
        {
            SetState(WifiBurstState::BurstLease, nowMs);
        }
    }
    // Coalesce background wakeups when the radio is asleep to save battery.
    else if (priority == WifiLeasePriority::Background && m_config.coalesceWindowMs > 0ULL)
    {
        grant.coalesced = m_coalesceArmed;
        if (!m_coalesceArmed)
        {
            m_coalesceArmed = true;
            m_coalesceWakeMs = nowMs + m_config.coalesceWindowMs;
        }
        else
        {
            ++m_metrics.leasesCoalesced;
        }
        grant.wakeScheduledMs = m_coalesceWakeMs;
    }
    else
    {
        StartScanning(nowMs);
    }
    grant.stateAfter = m_state;
    return grant;
}

foundation::Status WifiBurstFsm::RenewLease(std::uint32_t leaseId, std::uint64_t ttlMs,
                                            std::uint64_t nowMs) noexcept
{
    if (m_state == WifiBurstState::AirplaneBlocked)
    {
        return foundation::StatusCode::DeviceOffline;
    }
    if (leaseId == 0U || ttlMs == 0ULL)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    for (WifiLeaseRecord& slot : m_leases)
    {
        if (slot.active && slot.id == leaseId)
        {
            slot.expiresMs = nowMs + ttlMs;
            return foundation::Status::ok();
        }
    }
    return foundation::StatusCode::NotFound;
}

foundation::Status WifiBurstFsm::ReleaseLease(std::uint32_t leaseId, std::uint64_t nowMs) noexcept
{
    for (WifiLeaseRecord& slot : m_leases)
    {
        if (slot.active && slot.id == leaseId)
        {
            slot = WifiLeaseRecord{};
            --m_activeLeaseCount;
            ++m_metrics.leasesReleased;
            MaybeSleepIfIdle(nowMs);
            return foundation::Status::ok();
        }
    }
    return foundation::StatusCode::NotFound;
}

std::size_t WifiBurstFsm::ReleaseProcessLeases(std::uint32_t ownerPid, std::uint64_t nowMs) noexcept
{
    std::size_t removed = 0U;
    for (WifiLeaseRecord& slot : m_leases)
    {
        if (slot.active && slot.ownerPid == ownerPid)
        {
            slot = WifiLeaseRecord{};
            --m_activeLeaseCount;
            ++m_metrics.leasesReleased;
            ++removed;
        }
    }
    if (removed > 0U)
    {
        MaybeSleepIfIdle(nowMs);
    }
    return removed;
}

foundation::Status WifiBurstFsm::OnScanComplete(bool apFound, std::uint64_t nowMs) noexcept
{
    if (const auto st = CheckTransitionFrom(WifiBurstState::Scanning); !st.is_ok())
    {
        return st;
    }
    if (!apFound)
    {
        TransitionToSleeping(nowMs);
        return foundation::StatusCode::HostUnreachable;
    }
    SetState(WifiBurstState::Connecting, nowMs);
    return foundation::Status::ok();
}

foundation::Status WifiBurstFsm::OnConnected(std::uint64_t nowMs) noexcept
{
    if (const auto st = CheckTransitionFrom(WifiBurstState::Connecting); !st.is_ok())
    {
        return st;
    }
    SetState(WifiBurstState::Connected, nowMs);
    return foundation::Status::ok();
}

foundation::Status WifiBurstFsm::EnterBurstLease(std::uint64_t nowMs) noexcept
{
    if (const auto st = CheckTransitionFrom(WifiBurstState::Connected); !st.is_ok())
    {
        return st;
    }
    if (m_activeLeaseCount == 0U)
    {
        TransitionToSleeping(nowMs);
        return foundation::StatusCode::InvalidState;
    }
    SetState(WifiBurstState::BurstLease, nowMs);
    return foundation::Status::ok();
}

foundation::Status WifiBurstFsm::Tick(std::uint64_t nowMs) noexcept
{
    if (m_state == WifiBurstState::AirplaneBlocked)
    {
        return foundation::Status::ok();
    }
    static_cast<void>(ReapExpiredLeases(nowMs));
    if (m_coalesceArmed && nowMs >= m_coalesceWakeMs && m_activeLeaseCount > 0U &&
        (m_state == WifiBurstState::Off || m_state == WifiBurstState::Sleeping))
    {
        StartScanning(nowMs);
        return foundation::Status::ok();
    }
    const std::uint64_t stateElapsed =
        (nowMs >= m_stateEnteredMs) ? (nowMs - m_stateEnteredMs) : 0ULL;
    const std::uint64_t sleepElapsed =
        (nowMs >= m_sleepEnteredMs) ? (nowMs - m_sleepEnteredMs) : 0ULL;
    // Rearm coalescing on timeout if active leases still require connectivity.
    if (m_state == WifiBurstState::Scanning && stateElapsed >= m_config.scanTimeoutMs)
    {
        ++m_metrics.scanTimeouts;
        SetState(WifiBurstState::Off, nowMs);
        if (m_activeLeaseCount > 0U)
        {
            constexpr std::uint64_t kMaxU64 = ~std::uint64_t{0};
            m_coalesceWakeMs = (m_config.coalesceWindowMs > kMaxU64 - nowMs)
                                   ? kMaxU64
                                   : (nowMs + m_config.coalesceWindowMs);
            m_coalesceArmed = true;
        }
        return foundation::StatusCode::TimedOut;
    }
    if (m_state == WifiBurstState::Connecting && stateElapsed >= m_config.connectTimeoutMs)
    {
        ++m_metrics.connectTimeouts;
        SetState(WifiBurstState::Off, nowMs);
        if (m_activeLeaseCount > 0U)
        {
            constexpr std::uint64_t kMaxU64 = ~std::uint64_t{0};
            m_coalesceWakeMs = (m_config.coalesceWindowMs > kMaxU64 - nowMs)
                                   ? kMaxU64
                                   : (nowMs + m_config.coalesceWindowMs);
            m_coalesceArmed = true;
        }
        return foundation::StatusCode::TimedOut;
    }
    if (m_state == WifiBurstState::Sleeping && m_activeLeaseCount == 0U && m_softApCount == 0U &&
        sleepElapsed >= m_config.sleepIdleMs)
    {
        SetState(WifiBurstState::Off, nowMs);
    }
    return foundation::Status::ok();
}

foundation::Status WifiBurstFsm::AttachSoftApClient(std::uint32_t clientId,
                                                    std::uint64_t nowMs) noexcept
{
    if (m_state == WifiBurstState::AirplaneBlocked || clientId == 0U)
    {
        ++m_metrics.softApRejected;
        return (m_state == WifiBurstState::AirplaneBlocked)
                   ? foundation::StatusCode::DeviceOffline
                   : foundation::StatusCode::InvalidArgument;
    }
    std::uint32_t* freeSlot = nullptr;
    for (std::uint32_t& slot : m_softApClients)
    {
        if (slot == clientId)
        {
            return foundation::StatusCode::AlreadyExists;
        }
        if (slot == 0U && freeSlot == nullptr)
        {
            freeSlot = &slot;
        }
    }
    if (m_softApCount >= m_config.maxSoftApClients || freeSlot == nullptr)
    {
        ++m_metrics.softApRejected;
        return foundation::StatusCode::QuotaExceeded;
    }
    *freeSlot = clientId;
    ++m_softApCount;
    ++m_metrics.softApAttached;
    m_stateEnteredMs = nowMs;
    return foundation::Status::ok();
}

foundation::Status WifiBurstFsm::DetachSoftApClient(std::uint32_t clientId) noexcept
{
    for (std::uint32_t& slot : m_softApClients)
    {
        if (clientId != 0U && slot == clientId)
        {
            slot = 0U;
            --m_softApCount;
            return foundation::Status::ok();
        }
    }
    return foundation::StatusCode::NotFound;
}

std::size_t WifiBurstFsm::ReapExpiredLeases(std::uint64_t nowMs) noexcept
{
    std::size_t reaped = 0U;
    for (WifiLeaseRecord& slot : m_leases)
    {
        if (slot.active && nowMs >= slot.expiresMs)
        {
            slot = WifiLeaseRecord{};
            --m_activeLeaseCount;
            ++m_metrics.leasesReaped;
            ++reaped;
        }
    }
    if (reaped > 0U)
    {
        MaybeSleepIfIdle(nowMs);
    }
    return reaped;
}

} // namespace gbx::environment::network_manager
