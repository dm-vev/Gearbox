/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (MemoryManagement)
 * Module: GbxKernelMemory
 * File:   MemoryQuotaTracker.cpp
 *
 * Implements MemoryQuotaTracker limit configuration, overflow-safe charging,
 * saturating release, and pressure threshold evaluation. Zero heap allocation.
 */

#include "gbx/Kernel/MemoryManagement/MemoryQuotaTracker.hpp"

namespace gbx::kernel::memory
{

foundation::Status MemoryQuotaTracker::Configure(std::size_t softLimitBytes,
                                                 std::size_t hardLimitBytes) noexcept
{
    if (hardLimitBytes == 0U || softLimitBytes > hardLimitBytes)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_softLimitBytes = (softLimitBytes != 0U) ? softLimitBytes : ((hardLimitBytes / 4U) * 3U);
    m_hardLimitBytes = hardLimitBytes;
    m_usedBytes = 0U;
    m_peakUsedBytes = 0U;
    return foundation::Status::ok();
}

foundation::Status MemoryQuotaTracker::TryCharge(std::size_t bytes) noexcept
{
    if (m_hardLimitBytes == 0U)
    {
        return foundation::StatusCode::InvalidState;
    }
    if (bytes > (m_hardLimitBytes - m_usedBytes))
    {
        return foundation::StatusCode::QuotaExceeded;
    }
    m_usedBytes += bytes;
    if (m_usedBytes > m_peakUsedBytes)
    {
        m_peakUsedBytes = m_usedBytes;
    }
    return foundation::Status::ok();
}

void MemoryQuotaTracker::Release(std::size_t bytes) noexcept
{
    m_usedBytes = (bytes >= m_usedBytes) ? 0U : (m_usedBytes - bytes);
}

void MemoryQuotaTracker::Reset() noexcept
{
    m_usedBytes = 0U;
}

std::size_t MemoryQuotaTracker::UsedBytes() const noexcept
{
    return m_usedBytes;
}

std::size_t MemoryQuotaTracker::PeakUsedBytes() const noexcept
{
    return m_peakUsedBytes;
}

std::size_t MemoryQuotaTracker::SoftLimitBytes() const noexcept
{
    return m_softLimitBytes;
}

std::size_t MemoryQuotaTracker::HardLimitBytes() const noexcept
{
    return m_hardLimitBytes;
}

std::size_t MemoryQuotaTracker::RemainingBytes() const noexcept
{
    return (m_hardLimitBytes >= m_usedBytes) ? (m_hardLimitBytes - m_usedBytes) : 0U;
}

GbxMemoryPressureLevel MemoryQuotaTracker::EvaluatePressure() const noexcept
{
    if (m_hardLimitBytes == 0U)
    {
        return GBX_PRESSURE_NORMAL;
    }
    if (m_usedBytes >= ((m_hardLimitBytes / 10U) * 9U))
    {
        return GBX_PRESSURE_CRITICAL;
    }
    if (m_usedBytes >= m_softLimitBytes)
    {
        return GBX_PRESSURE_WARNING;
    }
    return GBX_PRESSURE_NORMAL;
}

} // namespace gbx::kernel::memory
