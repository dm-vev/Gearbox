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

void WifiNetworkController::ArmPeriodicBurst(std::uint64_t nowMs) noexcept
{
    m_periodicArmed = true;
    m_nextBurstMs = nowMs + m_schedule.syncIntervalMs;
}

fnd::Status WifiNetworkController::TickScheduler(std::uint64_t nowMs) noexcept
{
    if (const auto st = m_fsm.Tick(nowMs); !st.is_ok())
    {
        return st;
    }
    if (m_periodicArmed && m_activeLeaseId == 0U && nowMs >= m_nextBurstMs &&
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
