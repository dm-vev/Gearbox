/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   WifiNetworkController.cpp
 *
 * Periodic Wi-Fi Burst Sync scheduler managing wake, connect, sync, and radio sleep.
 */

#include "gbx/Environment/NetworkManager/WifiNetworkController.hpp"

namespace gbx::environment::network_manager
{
namespace fnd = foundation;

WifiNetworkController::WifiNetworkController(WifiBurstFsm& burstFsm, WifiProfileVault& vault,
                                             api::networking::BareMetalNetif& netif,
                                             const BurstScheduleConfig& schedule) noexcept
    : m_fsm(burstFsm)
    , m_vault(vault)
    , m_netif(netif)
    , m_schedule(schedule)
{
}

fnd::Status WifiNetworkController::BeginScan(WifiScanProvider provider,
                                             std::uint64_t nowMs) noexcept
{
    if (Scanning())
    {
        return fnd::StatusCode::Busy;
    }
    m_vault.ClearScanResults();
    if (!provider.start || !provider.count || !provider.read || !provider.finish)
    {
        return fnd::StatusCode::NotSupported;
    }
    const auto lease =
        m_fsm.RequestLease(m_schedule.ownerPid, WifiLeasePriority::Interactive, 5000U, nowMs);
    if (!lease.has_value())
    {
        return lease.error();
    }
    m_scanLease = lease->leaseId;
    m_scanStarted = nowMs;
    m_provider = provider;
    const auto status = provider.start(provider.context);
    if (!status.is_ok())
    {
        ReleaseScan(nowMs);
    }
    return status;
}

void WifiNetworkController::ReleaseScan(std::uint64_t nowMs) noexcept
{
    if (m_fsm.State() == WifiBurstState::Scanning && m_fsm.ActiveLeaseCount() == 1U)
    {
        // Discovery alone never selects a saved profile or requests association.
        (void)m_fsm.OnScanComplete(false, nowMs);
    }
    (void)m_fsm.ReleaseLease(m_scanLease, nowMs);
    m_scanLease = 0U;
    m_provider = {};
}

void WifiNetworkController::CancelScan(std::uint64_t nowMs) noexcept
{
    if (Scanning())
    {
        m_provider.finish(m_provider.context);
        ReleaseScan(nowMs);
    }
}

fnd::Status WifiNetworkController::PollScan(std::uint64_t nowMs) noexcept
{
    if (!Scanning())
    {
        return fnd::StatusCode::InvalidState;
    }
    const bool blocked = m_fsm.State() == WifiBurstState::AirplaneBlocked;
    if (blocked || nowMs - m_scanStarted >= 5000U)
    {
        CancelScan(nowMs);
        return blocked ? fnd::StatusCode::DeviceOffline : fnd::StatusCode::TimedOut;
    }
    const auto count = m_provider.count(m_provider.context);
    if (!count.has_value())
    {
        if (count.error().code() != fnd::StatusCode::WouldBlock)
        {
            CancelScan(nowMs);
        }
        return count.error();
    }
    // The driver returns strongest records first. Cap work even in dense deployments.
    for (std::uint16_t i = 0; i < *count && i < 64U; ++i)
    {
        api::networking::WifiScanEntry entry{};
        const auto status = m_provider.read(m_provider.context, entry);
        if (status.code() == fnd::StatusCode::NotSupported)
        {
            continue;
        }
        if (!status.is_ok())
        {
            m_vault.ClearScanResults();
            CancelScan(nowMs);
            return status;
        }
        (void)m_vault.IngestScanEntry(entry);
    }
    CancelScan(nowMs);
    return fnd::Status::ok();
}

void WifiNetworkController::ArmPeriodicBurst(std::uint64_t nowMs) noexcept
{
    m_periodicArmed = true;
    m_nextBurstMs = nowMs + m_schedule.syncIntervalMs;
}

fnd::Status WifiNetworkController::TickScheduler(std::uint64_t nowMs) noexcept
{
    const auto st = m_fsm.Tick(nowMs);
    if (m_activeLeaseId && !m_fsm.HasLease(m_activeLeaseId))
    {
        m_activeLeaseId = 0;
        m_nextBurstMs = nowMs + m_schedule.syncIntervalMs;
    }
    if (!st.is_ok())
    {
        return st;
    }
    if (m_periodicArmed && !Scanning() && m_activeLeaseId == 0U && nowMs >= m_nextBurstMs &&
        m_fsm.State() != WifiBurstState::AirplaneBlocked)
    {
        const auto grant = m_fsm.RequestLease(m_schedule.ownerPid, WifiLeasePriority::Interactive,
                                              m_schedule.burstWindowMs, nowMs);
        if (!grant.has_value())
        {
            return grant.error();
        }
        m_activeLeaseId = grant->leaseId;
    }
    return fnd::StatusCode::Ok;
}

fnd::Expected<const api::networking::WifiScanEntry*>
WifiNetworkController::CompleteScanSelectProfile(std::uint64_t nowMs) noexcept
{
    const auto* best = m_vault.SelectBestConnectCandidate();
    if (best == nullptr)
    {
        const auto st = m_fsm.OnScanComplete(false, nowMs);
        if (m_activeLeaseId != 0U)
        {
            static_cast<void>(m_fsm.ReleaseLease(m_activeLeaseId, nowMs));
            m_activeLeaseId = 0U;
        }
        m_nextBurstMs = nowMs + m_schedule.syncIntervalMs;
        return fnd::unexpected(st);
    }
    if (const auto st = m_fsm.OnScanComplete(true, nowMs); !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    return best;
}

fnd::Status WifiNetworkController::ApplyDhcpLeaseConnected(const api::networking::DhcpLease& lease,
                                                           std::uint64_t nowMs) noexcept
{
    if (lease.offeredIp.is_unspecified())
    {
        return fnd::StatusCode::InvalidArgument;
    }
    if (const auto st = m_fsm.OnConnected(nowMs); !st.is_ok())
    {
        return st;
    }
    if (const auto st = m_fsm.EnterBurstLease(nowMs); !st.is_ok())
    {
        return st;
    }
    auto cfg = m_netif.Config();
    cfg.localIp = lease.offeredIp;
    cfg.netmask = lease.subnetMask;
    cfg.gateway = lease.routerIp;
    cfg.dnsServer = lease.dnsServerIp;
    m_netif.Configure(cfg);
    return fnd::StatusCode::Ok;
}

fnd::Status WifiNetworkController::FinishSyncBurst(std::uint64_t nowMs) noexcept
{
    if (m_activeLeaseId != 0U)
    {
        const auto st = m_fsm.ReleaseLease(m_activeLeaseId, nowMs);
        m_activeLeaseId = 0U;
        if (!st.is_ok())
        {
            return st;
        }
    }
    ++m_completedCycles;
    if (m_periodicArmed)
    {
        m_nextBurstMs = nowMs + m_schedule.syncIntervalMs;
    }
    return fnd::StatusCode::Ok;
}

} // namespace gbx::environment::network_manager
