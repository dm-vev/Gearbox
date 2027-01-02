/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloaderEsp32S3Drivers
 * File:   TouchGt911.cpp
 *
 * Real GT911 capacitive touch controller driver for LilyGO T-Deck Plus.
 * Handles 0x5D / 0x14 probing, Product ID validation, status register 0x814E
 * read+clear, and portrait-to-landscape coordinate rotation (320x240).
 *
 * Invariants:
 *   - Polling faster than GT911's ~60 Hz scan rate frequently observes
 *     `(status & 0x80) == 0`; that means "no new sample yet", NOT finger-up.
 *   - Real releases arrive via `(status & 0x80) != 0 && (status & 0x0F) == 0`.
 *     A missing release cancels a stale contact without generating a tap.
 */

#include "gbx/Bootloader/Esp32S3/TouchGt911.hpp"

#include <algorithm>
#include <array>

#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/RegistersPower.hpp"

namespace gbx::bootloader::esp32s3
{
namespace
{

constexpr std::array<u8, 2> kProbeAddresses{0x5Du, 0x14u};
constexpr std::array<u8, 2> kRegProductId{0x81u, 0x40u};
constexpr std::array<u8, 2> kRegStatus{0x81u, 0x4Eu};
constexpr std::array<u8, 2> kRegPoint0{0x81u, 0x50u};
constexpr std::array<u8, 3> kClearStatusCmd{0x81u, 0x4Eu, 0x00u};
constexpr u32 kStaleContactMs = 800U;
constexpr u32 kReleaseWindowMs = 32U;

[[nodiscard]] bool ReadGt911Reg(InputTDeck& i2c, u8 addr, const u8 reg[2], u8* out,
                                usize len) noexcept
{
    // Prefer split Write-STOP + Read-STOP (matches LilyGO SensorLib / Arduino Wire on GT911).
    if (i2c.I2cWriteBytes(addr, reg, 2u) && i2c.I2cWriteRead(addr, nullptr, 0u, out, len))
    {
        return true;
    }
    return i2c.I2cWriteRead(addr, reg, 2u, out, len);
}

[[nodiscard]] bool IsDigitAscii(u8 ch) noexcept
{
    return ch >= '0' && ch <= '9';
}

} // namespace

bool TouchGt911::IsValidProductId(const u8 id[4]) noexcept
{
    if (id == nullptr)
    {
        return false;
    }
    // Accept GT911 ("911\0"), GT9147, GT9271, GT928, GT1151, or any 3-digit Goodix 9xx ID.
    if (id[0] == '9' && IsDigitAscii(id[1]) && IsDigitAscii(id[2]))
    {
        return true;
    }
    return id[0] == '1' && id[1] == '1' && id[2] == '5' && id[3] == '1';
}

bool TouchGt911::ParsePointSample(u8 status, const u8 rx[4], u32 nowMs,
                                  TouchRawSample& out) noexcept
{
    if ((status & 0x80u) == 0u)
    {
        return false;
    }
    const u8 count = static_cast<u8>(status & 0x0Fu);
    if (count == 0u)
    {
        out = TouchRawSample{false, out.x, out.y, nowMs};
        return true;
    }
    if (rx == nullptr)
    {
        return false;
    }
    const i32 rawX = static_cast<i32>(rx[0]) | (static_cast<i32>(rx[1]) << 8);
    const i32 rawY = static_cast<i32>(rx[2]) | (static_cast<i32>(rx[3]) << 8);
    const i16 x = static_cast<i16>(std::clamp<i32>(rawY, 0, 319));
    const i16 y = static_cast<i16>(std::clamp<i32>(239 - rawX, 0, 239));
    out = TouchRawSample{true, x, y, nowMs};
    return true;
}

bool TouchGt911::Init(InputTDeck& i2c) noexcept
{
    HardwareBringup& hw = HardwareBringup::Instance();
    m_detected = false;
    m_idleIrqLevel = true;
    m_addr7 = 0u;
    m_productId.fill(0u);
    ResetContact();
    m_lastContactMs = 0u;
    m_lastPollMs = 0u;
    m_lastX = 0;
    m_lastY = 0;

    auto tryProbe = [&]() noexcept -> bool
    {
        for (const u8 addr : kProbeAddresses)
        {
            std::array<u8, 4> id{};
            if (ReadGt911Reg(i2c, addr, kRegProductId.data(), id.data(), id.size()) &&
                IsValidProductId(id.data()))
            {
                m_addr7 = addr;
                m_productId = id;
                m_detected = true;
                static_cast<void>(
                    i2c.I2cWriteBytes(m_addr7, kClearStatusCmd.data(), kClearStatusCmd.size()));
                hw.DelayUs(2000u);
                m_idleIrqLevel = hw.ReadGpio(regs::kPinTouchIrq);
                return true;
            }
        }
        return false;
    };

    // 1. Try probing directly in case GT911 is already awake.
    if (tryProbe())
    {
        return true;
    }
    // 2. Wake pulse on INT (GPIO 16) matching Goodix GT911 wake sequence.
    hw.ConfigureGpioOutput(regs::kPinTouchIrq, true);
    hw.DelayUs(5000u);
    hw.ConfigureGpioInputPullup(regs::kPinTouchIrq);
    hw.DelayUs(50000u);
    if (tryProbe())
    {
        return true;
    }
    // 3. Fallback to 100 kHz I2C0 (LilyGO T-Deck factory bus speed).
    i2c.SetI2cClockKhz(100U);
    hw.DelayUs(20000u);
    return tryProbe();
}

bool TouchGt911::HasIrqActivity() const noexcept
{
#if defined(__XTENSA__)
    return m_detected &&
           (HardwareBringup::Instance().ReadGpio(regs::kPinTouchIrq) != m_idleIrqLevel);
#else
    return false;
#endif
}

void TouchGt911::ResetContact(bool waitForLift) noexcept
{
    m_hasPolled = false;
    m_wasTouched = false;
    m_releasePending = false;
    m_waitForLift = waitForLift;
}

// A ready zero is provisional for one scan. A continuing contact cancels it.
// Idle and failed transfers alone never turn a held finger into an activation.
bool TouchGt911::ConsumeFrame(u8 status, const u8* point, u32 nowMs, TouchRawSample& out) noexcept
{
    const bool ready = (status & 0x80U) != 0U;
    const u8 count = status & 0x0FU;
    if (ready && count > 1U)
    {
        const bool cancel = m_wasTouched;
        ResetContact(true);
        out = {false, m_lastX, m_lastY, nowMs, false, true};
        return cancel;
    }
    if (m_waitForLift)
    {
        if (ready && count == 0U)
            m_waitForLift = false;
        return false;
    }
    if (ready && count == 1U)
    {
        if (!ParsePointSample(status, point, nowMs, out))
            return false;
        out.began = !m_wasTouched;
        m_releasePending = false;
        m_wasTouched = true;
        m_lastContactMs = nowMs;
        m_lastX = out.x;
        m_lastY = out.y;
        return true;
    }
    if (!m_wasTouched)
        return false;
    if (ready && !m_releasePending)
    {
        m_releasePending = true;
        m_lastContactMs = nowMs;
        return false;
    }
    if (m_releasePending && nowMs - m_lastContactMs >= kMinPollIntervalMs)
    {
        out = {false, m_lastX, m_lastY, m_lastContactMs};
    }
    else if (!ready && nowMs - m_lastContactMs >= kStaleContactMs)
    {
        out = {false, m_lastX, m_lastY, nowMs, false, true};
    }
    else
    {
        return false;
    }
    m_wasTouched = false;
    m_releasePending = false;
    return true;
}

bool TouchGt911::Poll(InputTDeck& i2c, u32 nowMs, TouchRawSample& out) noexcept
{
    bool hadActivity = false;
    return PollWithActivity(i2c, nowMs, out, hadActivity);
}

bool TouchGt911::PollWithActivity(InputTDeck& i2c, u32 nowMs, TouchRawSample& out,
                                  bool& outHadActivity) noexcept
{
    const bool irqActive = HasIrqActivity();
    outHadActivity = irqActive;
    if (!m_detected || i2c.IsI2cSuspended())
    {
        return false;
    }
    if (!ShouldPollAt(nowMs, m_lastPollMs, m_hasPolled, irqActive, m_wasTouched))
        return false;

    // Leave a new ready packet in the device until the old contact is delivered.
    if (m_releasePending && nowMs - m_lastContactMs >= kReleaseWindowMs)
        return ConsumeFrame(0U, nullptr, nowMs, out);
    m_hasPolled = true;
    m_lastPollMs = nowMs;
    u8 status = 0U;
    if (!ReadGt911Reg(i2c, m_addr7, kRegStatus.data(), &status, 1U) || (status & 0x80U) == 0U)
        return ConsumeFrame(0U, nullptr, nowMs, out);

    outHadActivity = true;
    std::array<u8, 4> point{};
    if ((status & 0x0FU) == 1U)
    {
        if (!ReadGt911Reg(i2c, m_addr7, kRegPoint0.data(), point.data(), point.size()))
            return ConsumeFrame(0U, nullptr, nowMs, out);
        TouchRawSample next{};
        if (m_releasePending && ParsePointSample(status, point.data(), nowMs, next) &&
            (std::abs(next.x - m_lastX) > 7 || std::abs(next.y - m_lastY) > 7))
        {
            m_hasPolled = false;
            return ConsumeFrame(0U, nullptr, nowMs, out);
        }
    }
    if (!i2c.I2cWriteBytes(m_addr7, kClearStatusCmd.data(), kClearStatusCmd.size()))
        return ConsumeFrame(0U, nullptr, nowMs, out);
    return ConsumeFrame(status, point.data(), nowMs, out);
}

} // namespace gbx::bootloader::esp32s3
