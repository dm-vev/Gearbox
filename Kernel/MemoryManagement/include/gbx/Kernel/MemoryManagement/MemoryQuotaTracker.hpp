/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (MemoryManagement)
 * Module: GbxKernelMemory
 * File:   MemoryQuotaTracker.hpp
 *
 * Declares MemoryQuotaTracker, a lightweight accounting object enforcing soft
 * and hard byte quotas, tracking peak usage, and classifying pressure levels.
 * Zero heap allocation; caller provides synchronization if shared.
 */

#pragma once

#include <cstddef>

#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/Abi/MemoryManagement/MemoryTypes.h"

namespace gbx::kernel::memory
{

/// Tracks soft/hard memory quotas, high-watermark, and pressure state for a single owner.
class MemoryQuotaTracker
{
public:
    MemoryQuotaTracker() noexcept = default;

    /// Configures soft and hard limits (softLimitBytes == 0 defaults to 75% of hard).
    [[nodiscard]] foundation::Status Configure(std::size_t softLimitBytes,
                                               std::size_t hardLimitBytes) noexcept;
    /// Atomically charges bytes if remaining hard quota permits; updates peak usage.
    [[nodiscard]] foundation::Status TryCharge(std::size_t bytes) noexcept;
    /// Credits bytes back, saturating at zero to avoid underflow.
    void Release(std::size_t bytes) noexcept;
    /// Resets current usage to zero while preserving configured limits and peak.
    void Reset() noexcept;

    /// Returns bytes currently charged against the quota.
    [[nodiscard]] std::size_t UsedBytes() const noexcept;
    /// Returns the peak used byte count observed since Configure.
    [[nodiscard]] std::size_t PeakUsedBytes() const noexcept;
    /// Returns the configured warning threshold in bytes.
    [[nodiscard]] std::size_t SoftLimitBytes() const noexcept;
    /// Returns the configured hard cap in bytes.
    [[nodiscard]] std::size_t HardLimitBytes() const noexcept;
    /// Returns bytes remaining before hitting the hard limit.
    [[nodiscard]] std::size_t RemainingBytes() const noexcept;
    /// Classifies usage as NORMAL, WARNING (>= soft), or CRITICAL (>= 90% hard).
    [[nodiscard]] GbxMemoryPressureLevel EvaluatePressure() const noexcept;

private:
    std::size_t m_softLimitBytes{0U};
    std::size_t m_hardLimitBytes{0U};
    std::size_t m_usedBytes{0U};
    std::size_t m_peakUsedBytes{0U};
};

} // namespace gbx::kernel::memory
