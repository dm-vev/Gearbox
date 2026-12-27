/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   EntropyMonitor.cpp
 *
 * NIST SP 800-90B RCT/APT continuous health monitor and ratcheting SHA-256
 * counter DRBG implementation. Fails closed by wiping state on health faults.
 */

#include "gbx/Api/Security/EntropyMonitor.hpp"

#include <cstring>

#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::api::security
{

EntropyMonitor::EntropyMonitor(const EntropyMonitorConfig& config) noexcept
    : m_config(config)
{
    if (m_config.startupSamples == 0U)
    {
        m_config.startupSamples = 1U;
    }
    if (m_config.rctCutoff < 2U)
    {
        m_config.rctCutoff = 2U;
    }
    if (m_config.aptWindowSize < 2U)
    {
        m_config.aptWindowSize = 2U;
    }
    if (m_config.aptCutoff < 2U)
    {
        m_config.aptCutoff = 2U;
    }
    Reset();
}

EntropyMonitor::~EntropyMonitor() noexcept
{
    Wipe();
}

void EntropyMonitor::Reset() noexcept
{
    m_status = EntropyHealthStatus::StartupTesting;
    m_rctLastSample = 0U;
    m_rctCount = 0U;
    m_rctPrimed = false;
    m_aptAnchor = 0U;
    m_aptCount = 0U;
    m_aptWindowIndex = 0U;
    m_startupAccepted = 0U;
    m_totalSamples = 0ULL;
    m_drbgCounter = 0ULL;
    m_seedPool.Reset();
    secure_zero_bytes(std::span<std::uint8_t>{m_drbgKey});
}

void EntropyMonitor::Wipe() noexcept
{
    m_seedPool.Wipe();
    secure_zero_bytes(std::span<std::uint8_t>{m_drbgKey});
    m_drbgCounter = 0ULL;
    m_startupAccepted = 0U;
    m_rctPrimed = false;
    m_rctCount = 0U;
    m_aptWindowIndex = 0U;
    m_aptCount = 0U;
    m_status = EntropyHealthStatus::Uninitialized;
}

void EntropyMonitor::TriggerFault() noexcept
{
    m_seedPool.Wipe();
    secure_zero_bytes(std::span<std::uint8_t>{m_drbgKey});
    m_drbgCounter = 0ULL;
    m_status = EntropyHealthStatus::Faulted;
}

bool EntropyMonitor::CheckRct(std::uint8_t sample) noexcept
{
    if (!m_rctPrimed)
    {
        m_rctLastSample = sample;
        m_rctCount = 1U;
        m_rctPrimed = true;
        return true;
    }
    if (sample == m_rctLastSample)
    {
        ++m_rctCount;
        if (m_rctCount >= m_config.rctCutoff)
        {
            ++m_rctFailures;
            return false;
        }
    }
    else
    {
        m_rctLastSample = sample;
        m_rctCount = 1U;
    }
    return true;
}

bool EntropyMonitor::CheckApt(std::uint8_t sample) noexcept
{
    if (m_aptWindowIndex == 0U)
    {
        m_aptAnchor = sample;
        m_aptCount = 1U;
        m_aptWindowIndex = 1U;
        return true;
    }
    if (sample == m_aptAnchor)
    {
        ++m_aptCount;
        if (m_aptCount >= m_config.aptCutoff)
        {
            ++m_aptFailures;
            return false;
        }
    }
    ++m_aptWindowIndex;
    if (m_aptWindowIndex >= m_config.aptWindowSize)
    {
        m_aptWindowIndex = 0U;
    }
    return true;
}

foundation::Status EntropyMonitor::FeedSample(std::uint8_t sample) noexcept
{
    if (m_status == EntropyHealthStatus::Faulted)
    {
        return foundation::StatusCode::HardwareFault;
    }
    if (m_status == EntropyHealthStatus::Uninitialized)
    {
        Reset();
    }

    if (!CheckRct(sample) || !CheckApt(sample))
    {
        TriggerFault();
        return foundation::StatusCode::HardwareFault;
    }

    m_seedPool.Update(std::span<const std::uint8_t>{&sample, 1U});
    ++m_totalSamples;

    if (m_status == EntropyHealthStatus::StartupTesting)
    {
        ++m_startupAccepted;
        if (m_startupAccepted >= m_config.startupSamples)
        {
            std::array<std::uint8_t, 8U> countBytes{};
            foundation::write_big_endian_u64(countBytes.data(), m_totalSamples);
            m_seedPool.Update(std::span<const std::uint8_t>{countBytes});
            m_seedPool.Finalize(std::span<std::uint8_t, kSeedBytes>{m_drbgKey});
            m_drbgCounter = 1ULL;
            m_status = EntropyHealthStatus::Healthy;
        }
    }
    else if (m_status == EntropyHealthStatus::Healthy)
    {
        static constexpr std::uint8_t kSampleMixTag = 0x02U;
        std::array<std::uint8_t, 8U> countBytes{};
        foundation::write_big_endian_u64(countBytes.data(), m_totalSamples);
        Sha256Engine mixer{};
        mixer.Update(std::span<const std::uint8_t>{m_drbgKey});
        mixer.Update(std::span<const std::uint8_t>{&kSampleMixTag, 1U});
        mixer.Update(std::span<const std::uint8_t>{&sample, 1U});
        mixer.Update(std::span<const std::uint8_t>{countBytes});
        mixer.Finalize(std::span<std::uint8_t, kSeedBytes>{m_drbgKey});
    }
    return foundation::Status::ok();
}

foundation::Status EntropyMonitor::FeedEntropy(std::span<const std::uint8_t> samples) noexcept
{
    if (samples.empty())
    {
        return foundation::StatusCode::InvalidArgument;
    }
    for (const std::uint8_t sample : samples)
    {
        const auto status = FeedSample(sample);
        if (!status.is_ok())
        {
            return status;
        }
    }
    return foundation::Status::ok();
}

foundation::Status EntropyMonitor::Reseed(std::span<const std::uint8_t> entropy) noexcept
{
    if (entropy.empty())
    {
        return foundation::StatusCode::InvalidArgument;
    }
    const auto feedStatus = FeedEntropy(entropy);
    if (!feedStatus.is_ok())
    {
        return feedStatus;
    }
    if (m_status != EntropyHealthStatus::Healthy)
    {
        return foundation::Status::ok();
    }

    static constexpr std::uint8_t kReseedTag = 0x01U;
    Sha256Engine hasher{};
    std::array<std::uint8_t, 8U> ctrBytes{};
    std::array<std::uint8_t, 8U> lenBytes{};
    foundation::write_big_endian_u64(ctrBytes.data(), m_drbgCounter);
    foundation::write_big_endian_u64(lenBytes.data(), static_cast<std::uint64_t>(entropy.size()));
    hasher.Update(std::span<const std::uint8_t>{m_drbgKey});
    hasher.Update(std::span<const std::uint8_t>{&kReseedTag, 1U});
    hasher.Update(std::span<const std::uint8_t>{lenBytes});
    hasher.Update(entropy);
    hasher.Update(std::span<const std::uint8_t>{ctrBytes});
    hasher.Finalize(std::span<std::uint8_t, kSeedBytes>{m_drbgKey});
    ++m_drbgCounter;
    return foundation::Status::ok();
}

void EntropyMonitor::RatchetKey() noexcept
{
    // Domain-separate key ratcheting with 0xFF tag for forward secrecy after each Generate call.
    static constexpr std::uint8_t kRatchetTag = 0xFFU;
    std::array<std::uint8_t, 8U> ctrBytes{};
    foundation::write_big_endian_u64(ctrBytes.data(), m_drbgCounter);

    Sha256Engine hasher{};
    hasher.Update(std::span<const std::uint8_t>{m_drbgKey});
    hasher.Update(std::span<const std::uint8_t>{&kRatchetTag, 1U});
    hasher.Update(std::span<const std::uint8_t>{ctrBytes});
    hasher.Finalize(std::span<std::uint8_t, kSeedBytes>{m_drbgKey});
    ++m_drbgCounter;
}

foundation::Status EntropyMonitor::Generate(std::span<std::uint8_t> outBytes) noexcept
{
    if (m_status == EntropyHealthStatus::Faulted)
    {
        secure_zero_bytes(outBytes);
        return foundation::StatusCode::HardwareFault;
    }
    if (m_status != EntropyHealthStatus::Healthy)
    {
        secure_zero_bytes(outBytes);
        return foundation::StatusCode::InvalidState;
    }
    if (outBytes.empty())
    {
        return foundation::Status::ok();
    }

    std::array<std::uint8_t, kSeedBytes> block{};
    std::array<std::uint8_t, 8U> ctrBytes{};
    ScopedMemoryZeroizer blockGuard{std::span<std::uint8_t>{block}};
    std::size_t produced = 0U;

    while (produced < outBytes.size())
    {
        foundation::write_big_endian_u64(ctrBytes.data(), m_drbgCounter++);
        Sha256Engine hasher{};
        hasher.Update(std::span<const std::uint8_t>{m_drbgKey});
        hasher.Update(std::span<const std::uint8_t>{ctrBytes});
        hasher.Finalize(std::span<std::uint8_t, kSeedBytes>{block});

        const std::size_t remaining = outBytes.size() - produced;
        const std::size_t copyCount = remaining < kSeedBytes ? remaining : kSeedBytes;
        std::memcpy(outBytes.data() + produced, block.data(), copyCount);
        produced += copyCount;
    }

    RatchetKey();
    return foundation::Status::ok();
}

} // namespace gbx::api::security
