/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   TouchGt911.hpp
 *
 * Polled I2C driver for the Goodix GT911 capacitive touch controller with
 * coordinate rotation from portrait sensor space to landscape 320x240 display
 * space. Zero heap allocation; single-threaded polled usage via shared I2C0.
 */

#pragma once

#include <array>
#include <cstdint>

#include "gbx/Bootloader/Esp32S3/InputTDeck.hpp"
#include "gbx/Bootloader/Esp32S3/Registers.hpp"

namespace gbx::bootloader::esp32s3
{

using i16 = std::int16_t;

/// Landscape-mapped single-point touch sample with monotonic timestamp.
struct TouchRawSample
{
    bool touched{false};
    i16 x{0};
    i16 y{0};
    u32 timestampMs{0};
    bool began{};
    bool cancelled{};
};

/// Minimal polled GT911 capacitive touch controller driver.
class TouchGt911
{
public:
    static constexpr u32 kMinPollIntervalMs = 16U;
    static constexpr u32 kIdlePollIntervalMs = 64U;

    TouchGt911() noexcept = default;

    /// Probes the GT911 on I2C0 (0x5D / 0x14) and validates its 4-byte product ID.
    [[nodiscard]] bool Init(InputTDeck& i2c) noexcept;
    /// Reads the latest touch point and clears the GT911 buffer-ready status byte.
    [[nodiscard]] bool Poll(InputTDeck& i2c, u32 nowMs, TouchRawSample& out) noexcept;
    // A frame is committed only after both its data and status clear succeed.
    [[nodiscard]] bool ConsumeFrame(u8 status, const u8* point, u32 nowMs,
                                    TouchRawSample& out) noexcept;
    void ResetContact(bool waitForLift = false) noexcept;

    /// Returns true when an I2C0 status poll is due based on 16 ms (~60 Hz) cadence & IRQ state.
    [[nodiscard]] static constexpr bool ShouldPollAt(u32 nowMs, u32 lastPollMs, bool hasPolled,
                                                     bool irqActive, bool wasTouched) noexcept
    {
        if (!hasPolled)
        {
            return true;
        }
        const u32 elapsed = nowMs - lastPollMs;
        if (elapsed < kMinPollIntervalMs)
        {
            return false;
        }
        return wasTouched || irqActive || (elapsed >= kIdlePollIntervalMs);
    }
    /// Reads touch sample and also reports any active-low IRQ or buffer-ready frame activity.
    [[nodiscard]] bool PollWithActivity(InputTDeck& i2c, u32 nowMs, TouchRawSample& out,
                                        bool& outHadActivity) noexcept;
    /// Returns true when the detected GT911 asserts its active-low interrupt pin.
    [[nodiscard]] bool HasIrqActivity() const noexcept;

    /// @brief Maps raw portrait GT911 (240x320) coords into landscape ST7789 (320x240) space.
    [[nodiscard]] static bool ParsePointSample(u8 status, const u8 rx[4], u32 nowMs,
                                               TouchRawSample& out) noexcept;
    /// Returns true if `id` matches a known ASCII GT911 product identifier.
    [[nodiscard]] static bool IsValidProductId(const u8 id[4]) noexcept;
    /// Returns the 7-bit I2C address latched by the INT strap during reset.
    [[nodiscard]] static constexpr u8 AddressForIntStrap(bool intHighDuringReset) noexcept
    {
        return intHighDuringReset ? 0x14U : 0x5DU;
    }

    [[nodiscard]] bool IsDetected() const noexcept { return m_detected; }
    [[nodiscard]] u8 Address7Bit() const noexcept { return m_addr7; }
    [[nodiscard]] const std::array<u8, 4>& ProductId() const noexcept { return m_productId; }

private:
    bool m_detected{false};
    bool m_idleIrqLevel{true};
    u8 m_addr7{0u};
    std::array<u8, 4> m_productId{};
    bool m_wasTouched{false};
    bool m_hasPolled{false};
    bool m_releasePending{};
    bool m_waitForLift{};
    u32 m_lastContactMs{0u};
    u32 m_lastPollMs{0u};
    i16 m_lastX{0};
    i16 m_lastY{0};
};

} // namespace gbx::bootloader::esp32s3
