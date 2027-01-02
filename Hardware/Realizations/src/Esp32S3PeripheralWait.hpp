// Layer: Hardware Realizations — SYSTIMER deadlines survive CPU clock changes.
#pragma once
#include <cstdint>
namespace gbx::hardware::realizations
{
#if defined(GEARBOX_TARGET_ESP32S3)
template <typename Ready>
[[nodiscard]] bool WaitForPeripheral(std::uint32_t timeoutUs, Ready ready) noexcept
{
    auto& op = *reinterpret_cast<volatile std::uint32_t*>(0x60023004U);
    auto& lo = *reinterpret_cast<volatile std::uint32_t*>(0x60023044U);
    std::uint32_t start = 0;
    // Independent ceiling if the timer stops or its update never completes.
    for (std::uint32_t poll = 0; poll < 250000U; ++poll)
    {
        if (ready())
            return true;
        op = 1U << 30U;
        unsigned spins = 1000;
        while (!(op & (1U << 29U)) && --spins)
        {
        }
        if (!spins)
            return false;
        const auto now = lo;
        if (!poll)
            start = now;
        if (now - start >= timeoutUs * 16U)
            return false;
    }
    return false;
}
#endif
} // namespace gbx::hardware::realizations
