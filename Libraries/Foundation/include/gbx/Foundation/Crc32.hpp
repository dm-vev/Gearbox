#pragma once

#include <cstdint>
#include <span>

namespace gbx::foundation
{

// Standard IEEE 802.3 CRC-32 helper (polynomial 0xEDB88320, reflected).
// Reuses the canonical freestanding polynomial implementation from ByteOrder.hpp.
class Crc32
{
public:
    static constexpr std::uint32_t kInitialSeed = 0xFFFFFFFFU;

    [[nodiscard]] static std::uint32_t Update(std::uint32_t state,
                                              std::span<const std::uint8_t> data) noexcept;

    [[nodiscard]] static constexpr std::uint32_t Finalize(std::uint32_t state) noexcept
    {
        return ~state;
    }

    [[nodiscard]] static std::uint32_t Compute(std::span<const std::uint8_t> data) noexcept;
};

} // namespace gbx::foundation
