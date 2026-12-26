/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   EntropyMonitor.hpp
 *
 * NIST SP 800-90B continuous health monitor (Startup, RCT, APT) gating a
 * SHA-256 counter DRBG. Fails closed on fault by wiping key state.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Api/Security/Sha256Engine.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::security
{

/// @brief Operational health state of the continuous entropy source monitor.
enum class EntropyHealthStatus : std::uint8_t
{
    Uninitialized = 0U,
    StartupTesting = 1U,
    Healthy = 2U,
    Faulted = 3U,
};

/// @brief Startup sample count and RCT/APT cutoff thresholds for EntropyMonitor.
struct EntropyMonitorConfig
{
    std::size_t startupSamples{64U};
    std::uint32_t rctCutoff{5U};
    std::size_t aptWindowSize{64U};
    std::uint32_t aptCutoff{13U};
};

/// @brief NIST SP 800-90B continuous health monitor (Startup, RCT, APT) gating a SHA-256 counter
/// DRBG. Fails closed on any health fault: wipes DRBG key and rejects output until Reset + re-seed.
class EntropyMonitor
{
public:
    static constexpr std::size_t kSeedBytes = Sha256Engine::kDigestBytes;

    explicit EntropyMonitor(const EntropyMonitorConfig& config = {}) noexcept;
    ~EntropyMonitor() noexcept;

    EntropyMonitor(const EntropyMonitor&) = delete;
    EntropyMonitor& operator=(const EntropyMonitor&) = delete;
    EntropyMonitor(EntropyMonitor&&) = delete;
    EntropyMonitor& operator=(EntropyMonitor&&) = delete;

    [[nodiscard]] foundation::Status FeedSample(std::uint8_t sample) noexcept;
    [[nodiscard]] foundation::Status FeedEntropy(std::span<const std::uint8_t> samples) noexcept;
    [[nodiscard]] foundation::Status Reseed(std::span<const std::uint8_t> entropy) noexcept;
    [[nodiscard]] foundation::Status Generate(std::span<std::uint8_t> outBytes) noexcept;

    void Reset() noexcept;
    void Wipe() noexcept;

    [[nodiscard]] EntropyHealthStatus HealthStatus() const noexcept { return m_status; }
    [[nodiscard]] bool IsHealthy() const noexcept
    {
        return m_status == EntropyHealthStatus::Healthy;
    }
    [[nodiscard]] std::uint32_t RctFailureCount() const noexcept { return m_rctFailures; }
    [[nodiscard]] std::uint32_t AptFailureCount() const noexcept { return m_aptFailures; }
    [[nodiscard]] std::uint64_t TotalSamplesAccepted() const noexcept { return m_totalSamples; }
    [[nodiscard]] std::uint64_t DrbgCounter() const noexcept { return m_drbgCounter; }

private:
    [[nodiscard]] bool CheckRct(std::uint8_t sample) noexcept;
    [[nodiscard]] bool CheckApt(std::uint8_t sample) noexcept;
    void TriggerFault() noexcept;
    void RatchetKey() noexcept;

    EntropyMonitorConfig m_config{};
    EntropyHealthStatus m_status{EntropyHealthStatus::Uninitialized};

    std::uint8_t m_rctLastSample{0U};
    std::uint32_t m_rctCount{0U};
    bool m_rctPrimed{false};
    std::uint32_t m_rctFailures{0U};

    std::uint8_t m_aptAnchor{0U};
    std::uint32_t m_aptCount{0U};
    std::size_t m_aptWindowIndex{0U};
    std::uint32_t m_aptFailures{0U};

    std::size_t m_startupAccepted{0U};
    std::uint64_t m_totalSamples{0ULL};
    Sha256Engine m_seedPool{};
    std::array<std::uint8_t, kSeedBytes> m_drbgKey{};
    std::uint64_t m_drbgCounter{0ULL};
};

} // namespace gbx::api::security
