/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   WifiNetworkController.hpp
 *
 * Periodic Wi-Fi Burst Sync scheduler managing wake, connect, sync, and radio sleep.
 */

#pragma once

#include <cstdint>
#include <span>

#include "gbx/Api/Networking/BareMetalDhcpDns.hpp"
#include "gbx/Api/Networking/BareMetalNetif.hpp"
#include "gbx/Environment/NetworkManager/WifiBurstFsm.hpp"
#include "gbx/Environment/NetworkManager/WifiProfileVault.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::network_manager
{

// Supplied by the system image. Only normalized networking types cross this boundary.
struct WifiScanProvider
{
    void* context{};
    foundation::Status (*start)(void*) noexcept {};
    foundation::Expected<std::uint16_t> (*count)(void*) noexcept {};
    foundation::Status (*read)(void*, api::networking::WifiScanEntry&) noexcept {};
    void (*finish)(void*) noexcept {};
};

struct BurstScheduleConfig
{
    std::uint64_t syncIntervalMs{900'000ULL}; // 15 min default burst interval
    std::uint64_t burstWindowMs{20'000ULL};   // max radio-on window per sync burst
    std::uint32_t ownerPid{1U};
};

// Orchestrates periodic Wi-Fi Burst Sync (wake -> scan -> match saved encrypted profile ->
// associate -> DHCP lease -> sync window -> radio off) over BareMetalNetif.
class WifiNetworkController
{
public:
    WifiNetworkController(WifiBurstFsm& burstFsm, WifiProfileVault& vault,
                          api::networking::BareMetalNetif& netif,
                          const BurstScheduleConfig& schedule = {}) noexcept;

    [[nodiscard]] foundation::Status BeginScan(WifiScanProvider provider,
                                               std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status PollScan(std::uint64_t nowMs) noexcept;
    void CancelScan(std::uint64_t nowMs) noexcept;
    [[nodiscard]] bool Scanning() const noexcept { return m_scanLease != 0U; }

    void SetSchedule(const BurstScheduleConfig& schedule) noexcept { m_schedule = schedule; }
    void ArmPeriodicBurst(std::uint64_t nowMs) noexcept;
    void DisarmPeriodicBurst() noexcept { m_periodicArmed = false; }

    // Advances periodic burst scheduler; triggers scan lease when next wake deadline arrives.
    [[nodiscard]] foundation::Status TickScheduler(std::uint64_t nowMs) noexcept;

    // Evaluates scan results against saved encrypted profiles and transitions to Connecting.
    [[nodiscard]] foundation::Expected<const api::networking::WifiScanEntry*>
    CompleteScanSelectProfile(std::uint64_t nowMs) noexcept;

    // Marks L2 Wi-Fi association complete and applies DHCP lease onto BareMetalNetif.
    [[nodiscard]] foundation::Status
    ApplyDhcpLeaseConnected(const api::networking::DhcpLease& lease, std::uint64_t nowMs) noexcept;

    // Finishes the current burst sync window, releasing active lease so radio powers down.
    [[nodiscard]] foundation::Status FinishSyncBurst(std::uint64_t nowMs) noexcept;

    [[nodiscard]] std::uint64_t NextBurstWakeMs() const noexcept { return m_nextBurstMs; }
    [[nodiscard]] std::uint32_t ActiveBurstLeaseId() const noexcept { return m_activeLeaseId; }
    [[nodiscard]] std::uint32_t CompletedBurstCycles() const noexcept { return m_completedCycles; }

private:
    void ReleaseScan(std::uint64_t nowMs) noexcept;
    WifiScanProvider m_provider{};
    std::uint64_t m_scanStarted{};
    std::uint32_t m_scanLease{};
    WifiBurstFsm& m_fsm;
    WifiProfileVault& m_vault;
    api::networking::BareMetalNetif& m_netif;
    BurstScheduleConfig m_schedule{};
    bool m_periodicArmed{false};
    std::uint64_t m_nextBurstMs{0ULL};
    std::uint32_t m_activeLeaseId{0U};
    std::uint32_t m_completedCycles{0U};
};

} // namespace gbx::environment::network_manager
