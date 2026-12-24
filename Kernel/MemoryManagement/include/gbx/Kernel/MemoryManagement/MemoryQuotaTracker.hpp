#pragma once

#include <cstddef>

#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/Abi/MemoryManagement/MemoryTypes.h"

namespace gbx::kernel::memory
{

// Tracks soft/hard memory quotas, high-watermark, and pressure state for a single owner.
class MemoryQuotaTracker
{
public:
    MemoryQuotaTracker() noexcept = default;

    [[nodiscard]] foundation::Status Configure(std::size_t softLimitBytes,
                                               std::size_t hardLimitBytes) noexcept;
    [[nodiscard]] foundation::Status TryCharge(std::size_t bytes) noexcept;
    void Release(std::size_t bytes) noexcept;
    void Reset() noexcept;

    [[nodiscard]] std::size_t UsedBytes() const noexcept;
    [[nodiscard]] std::size_t PeakUsedBytes() const noexcept;
    [[nodiscard]] std::size_t SoftLimitBytes() const noexcept;
    [[nodiscard]] std::size_t HardLimitBytes() const noexcept;
    [[nodiscard]] std::size_t RemainingBytes() const noexcept;
    [[nodiscard]] GbxMemoryPressureLevel EvaluatePressure() const noexcept;

private:
    std::size_t m_softLimitBytes{0U};
    std::size_t m_hardLimitBytes{0U};
    std::size_t m_usedBytes{0U};
    std::size_t m_peakUsedBytes{0U};
};

} // namespace gbx::kernel::memory
