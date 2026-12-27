/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloaderEsp32S3Drivers
 * File:   InputTDeckEdgeI2c.cpp
 *
 * Non-blocking GPIO edge-latched trackball capture queue and I2C0 timing/fallback
 * policy (400 kHz primary with automatic safe drop to 200 kHz on keyboard NACK).
 *
 * Invariants:
 *   - Zero blocking delays during trackball capture; safe for polling or ISR hooks.
 *   - Fixed 16-entry ring buffer prevents dropped pulses during rapid scroll bursts.
 */

#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/InputTDeck.hpp"
#include "gbx/Bootloader/Esp32S3/Registers.hpp"
#include "gbx/Bootloader/Esp32S3/RegistersPower.hpp"
#include "gbx/Bootloader/Esp32S3/RegistersSocDma.hpp"

namespace gbx::bootloader::esp32s3
{
namespace
{

namespace r = regs;

constexpr u32 kXtalKhz = 40000U;
constexpr u32 kClickDebounceMs = 20U;
constexpr std::array<u8, 4> kHallPins = {r::kPinTrackballUp, r::kPinTrackballDown,
                                         r::kPinTrackballLeft, r::kPinTrackballRight};
constexpr std::array<BootInputKey, 4> kHallKeys = {BootInputKey::Up, BootInputKey::Down,
                                                   BootInputKey::Left, BootInputKey::Right};

} // namespace

I2c0TimingConfig InputTDeck::ComputeI2c0Timing(u32 busKhz) noexcept
{
    const u32 safeKhz = (busKhz >= 300U) ? 400U : ((busKhz >= 150U) ? 200U : 100U);
    const u32 totalCycles = kXtalKhz / safeKhz;
    const u16 lowPeriod = static_cast<u16>(totalCycles / 2U);
    const u16 waitHigh = (safeKhz >= 400U) ? 6U : 8U;
    const u16 highPeriod = static_cast<u16>(totalCycles - lowPeriod - waitHigh);
    const u16 quarter = static_cast<u16>(totalCycles / 4U);
    const u16 eighth = static_cast<u16>(totalCycles / 8U);
    const u8 filter = (safeKhz >= 400U) ? 2U : 4U;

    return I2c0TimingConfig{safeKhz, lowPeriod, highPeriod, waitHigh, eighth, eighth,
                            quarter, quarter,   quarter,    quarter,  filter};
}

void InputTDeck::NoteKeyboardNack() noexcept
{
    if (m_i2cClockKhz > kFallbackI2cKhz)
    {
        SetI2cClockKhz(kFallbackI2cKhz);
    }
}

void InputTDeck::SetI2cClockKhz(u32 busKhz) noexcept
{
    const u32 clamped = (busKhz < 100U) ? 100U : ((busKhz > 400U) ? 400U : busKhz);
    if (m_i2cClockKhz != clamped)
    {
        m_i2cClockKhz = clamped;
        if (m_i2cEnabled && !m_i2cSuspended)
        {
            InitI2c0();
        }
    }
}

bool InputTDeck::ReadKeyboardByte(u8& outChar) noexcept
{
    u8 value = 0U;
    bool nack = false;
    bool ok = I2cWriteRead(r::kKeyboardI2cAddr, nullptr, 0U, &value, 1U, &nack);
    if (!ok && nack && m_i2cClockKhz > kFallbackI2cKhz)
    {
        NoteKeyboardNack();
        ok = I2cWriteRead(r::kKeyboardI2cAddr, nullptr, 0U, &value, 1U, nullptr);
    }
    ok = ok && (value != 0U);
    outChar = ok ? value : 0U;
    return ok;
}

void InputTDeck::SetKeyboardBacklight(u8 level) noexcept
{
    if (!m_i2cEnabled || m_i2cSuspended)
    {
        return;
    }
    m_keyboardBacklightLevel = level;
    constexpr u8 kKeyboardBacklightCmd = 0x01U;
    const std::array<u8, 2> packet{kKeyboardBacklightCmd, level};
    bool nack = false;
    if (!I2cWriteBytes(r::kKeyboardI2cAddr, packet.data(), packet.size(), &nack) && nack &&
        m_i2cClockKhz > kFallbackI2cKhz)
    {
        NoteKeyboardNack();
        static_cast<void>(I2cWriteBytes(r::kKeyboardI2cAddr, packet.data(), packet.size()));
    }
}

void InputTDeck::ConfigureTrackballEdgeLatches() noexcept
{
#if defined(__XTENSA__)
    u32 clearMask = 1U << r::kPinTrackballClick;
    const auto armAnyEdge = [](u8 pin) noexcept
    {
        const u32 pinReg = r::GpioPinReg(pin);
        const u32 cfg = (r::ReadReg(pinReg) & ~r::kGpioPinIntTypeMask) |
                        (r::kGpioPinIntTypeAnyEdge << r::kGpioPinIntTypeShift);
        r::WriteReg(pinReg, cfg);
    };
    armAnyEdge(r::kPinTrackballClick);
    for (u8 pin : kHallPins)
    {
        armAnyEdge(pin);
        clearMask |= (1U << pin);
    }
    r::WriteReg(r::kGpioStatusW1tcReg, clearMask);
#endif
}

bool InputTDeck::PushTrackballEvent(const BootInputEvent& ev) noexcept
{
    if (m_tbCount >= kTrackballQueueCapacity)
    {
        ++m_droppedPulses;
        return false;
    }
    m_tbQueue[m_tbTail] = ev;
    m_tbTail = static_cast<u8>((m_tbTail + 1U) % kTrackballQueueCapacity);
    ++m_tbCount;
    return true;
}

bool InputTDeck::PopTrackballEvent(BootInputEvent& outEv) noexcept
{
    if (m_tbCount == 0U)
    {
        return false;
    }
    outEv = m_tbQueue[m_tbHead];
    m_tbHead = static_cast<u8>((m_tbHead + 1U) % kTrackballQueueCapacity);
    --m_tbCount;
    return true;
}

bool InputTDeck::InjectTrackballEdge(BootInputKey key, bool pressed, u32 nowMs) noexcept
{
    return PushTrackballEvent(BootInputEvent{key, pressed, false, nowMs});
}

void InputTDeck::CaptureTrackballEdges(u32 nowMs) noexcept
{
    const HardwareBringup& hw = HardwareBringup::Instance();
    u32 latched = 0U;
#if defined(__XTENSA__)
    constexpr u32 kTrackballPinMask = (1U << r::kPinTrackballClick) | (1U << r::kPinTrackballUp) |
                                      (1U << r::kPinTrackballDown) | (1U << r::kPinTrackballLeft) |
                                      (1U << r::kPinTrackballRight);
    latched = r::ReadReg(r::kGpioStatusReg) & kTrackballPinMask;
    if (latched != 0U)
    {
        r::WriteReg(r::kGpioStatusW1tcReg, latched);
    }
#endif

    const bool clickNow = !hw.ReadGpio(r::kPinTrackballClick);
    if (clickNow != m_clickPressed && (nowMs - m_lastClickChangeMs) >= kClickDebounceMs)
    {
        m_clickPressed = clickNow;
        m_lastClickChangeMs = nowMs;
        (void)PushTrackballEvent(BootInputEvent{BootInputKey::Click, clickNow, false, nowMs});
    }

    for (usize i = 0U; i < kHallPins.size(); ++i)
    {
        const bool level = hw.ReadGpio(kHallPins[i]);
        const bool edgeLatched = (latched & (1U << kHallPins[i])) != 0U;
        if (!edgeLatched && level == m_prevHallLevels[i])
        {
            continue;
        }
        m_prevHallLevels[i] = level;
        m_lastAxisPulseMs[i] = nowMs;
        (void)PushTrackballEvent(BootInputEvent{kHallKeys[i], true, false, nowMs});
    }
}

} // namespace gbx::bootloader::esp32s3
