#pragma once

#include <cstdint>

#include "gbx/Bootloader/Esp32S3/InputTDeck.hpp"
#include "gbx/Bootloader/Esp32S3/Registers.hpp"

namespace gbx::bootloader::esp32s3
{

using i16 = std::int16_t;

struct TouchRawSample
{
    bool touched{false};
    i16 x{0};
    i16 y{0};
    u32 timestampMs{0};
};

class TouchGt911
{
public:
    TouchGt911() noexcept = default;

    [[nodiscard]] bool Init(InputTDeck& i2c) noexcept;
    [[nodiscard]] bool Poll(InputTDeck& i2c, u32 nowMs, TouchRawSample& out) noexcept;

    /// @brief Maps raw portrait GT911 (240x320) coords into landscape ST7789 (320x240) space.
    [[nodiscard]] static bool ParsePointSample(u8 status, const u8 rx[4], u32 nowMs,
                                               TouchRawSample& out) noexcept;
    [[nodiscard]] static bool IsValidProductId(const u8 id[4]) noexcept;
    [[nodiscard]] static constexpr u8 AddressForIntStrap(bool intHighDuringReset) noexcept
    {
        return intHighDuringReset ? 0x14U : 0x5DU;
    }

    [[nodiscard]] bool IsDetected() const noexcept { return m_detected; }
    [[nodiscard]] u8 Address7Bit() const noexcept { return m_addr7; }

private:
    bool m_detected{false};
    u8 m_addr7{0u};
    bool m_wasTouched{false};
    u32 m_lastContactMs{0u};
    i16 m_lastX{0};
    i16 m_lastY{0};
};

} // namespace gbx::bootloader::esp32s3
