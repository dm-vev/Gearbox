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
    constexpr u8 kKeyboardBacklightCmd = 0x01U;
    const std::array<u8, 2> packet{kKeyboardBacklightCmd, level};
    bool nack = false;
    bool ok = I2cWriteBytes(r::kKeyboardI2cAddr, packet.data(), packet.size(), &nack);
    if (!ok && nack && m_i2cClockKhz > kFallbackI2cKhz)
    {
        NoteKeyboardNack();
        ok = I2cWriteBytes(r::kKeyboardI2cAddr, packet.data(), packet.size());
    }
    if (ok)
    {
        m_keyboardBacklightLevel = level;
    }
    m_retryBacklight = !ok;
}

void InputTDeck::SyncKeyboardBacklight(u8 level, u32 nowMs) noexcept
{
    if (m_i2cSuspended || !m_i2cEnabled ||
        (!m_retryBacklight && level == m_keyboardBacklightLevel) ||
        (m_retryBacklight && nowMs - m_lastBacklightAttemptMs < 50U))
    {
        return;
    }
    m_lastBacklightAttemptMs = nowMs;
    SetKeyboardBacklight(level);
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

bool InputTDeck::HasAnyTrackballActivity() const noexcept
{
    if (m_tbCount > 0u || m_clickCandidate || LatchedTrackballPins() != 0U)
    {
        return true;
    }
#if defined(__XTENSA__)
    const HardwareBringup& hw = HardwareBringup::Instance();
    if (hw.ReadGpio(regs::kPinTrackballClick) == m_clickPressed)
    {
        return true;
    }
    for (usize i = 0; i < kHallPins.size(); ++i)
    {
        if (hw.ReadGpio(kHallPins[i]) != m_prevHallLevels[i])
        {
            return true;
        }
    }
#endif
    return false;
}

u32 InputTDeck::LatchedTrackballPins() noexcept
{
#if defined(__XTENSA__)
    constexpr u32 mask = (1U << r::kPinTrackballClick) | (1U << r::kPinTrackballUp) |
                         (1U << r::kPinTrackballDown) | (1U << r::kPinTrackballLeft) |
                         (1U << r::kPinTrackballRight);
    return r::ReadReg(r::kGpioStatusReg) & mask;
#else
    return 0U;
#endif
}

void InputTDeck::CaptureTrackballEdges(u32 nowMs) noexcept
{
#if defined(__XTENSA__)
    const HardwareBringup& hw = HardwareBringup::Instance();
    const u32 latched = LatchedTrackballPins();
    if (latched != 0U)
    {
        r::WriteReg(r::kGpioStatusW1tcReg, latched);
    }
    u8 edges = 0U;
    for (usize i = 0U; i < kHallPins.size(); ++i)
    {
        const bool level = hw.ReadGpio(kHallPins[i]);
        if ((latched & (1U << kHallPins[i])) != 0U || level != m_prevHallLevels[i])
        {
            edges |= static_cast<u8>(1U << i);
        }
        m_prevHallLevels[i] = level;
    }
    // A bounce that returns to the candidate level restarts the stability timer.
    if ((latched & (1U << r::kPinTrackballClick)) != 0U)
    {
        m_clickCandidate = false;
    }
    SampleTrackball(edges, !hw.ReadGpio(r::kPinTrackballClick), nowMs);
#else
    (void)nowMs;
#endif
}

void InputTDeck::SampleTrackball(u8 edges, bool clickPressed, u32 nowMs) noexcept
{
    if (clickPressed == m_clickPressed)
    {
        m_clickCandidate = false;
    }
    else if (!m_clickCandidate)
    {
        m_clickCandidate = true;
        m_lastClickChangeMs = nowMs;
    }
    else if (nowMs - m_lastClickChangeMs >= kClickDebounceMs && m_tbCount < kTrackballQueueCapacity)
    {
        // Commit only when queued. A full queue must not strand a held click.
        if (PushTrackballEvent({BootInputKey::Click, clickPressed, false, nowMs}))
        {
            m_clickPressed = clickPressed;
            m_clickCandidate = false;
        }
    }

    // Prefer the recent axis on a simultaneous edge. Ignore contradictory pairs.
    constexpr u32 kPinCooldownMs = 2U;
    constexpr u32 kCrossAxisMs = 4U;
    const bool recent = m_seenAxes != 0U && nowMs - m_lastAxisPulseMs[m_lastAxis] < kCrossAxisMs;
    if ((edges & 3U) == 3U)
        edges &= 12U;
    if ((edges & 12U) == 12U)
        edges &= 3U;
    for (usize i = 0; i < kHallPins.size(); ++i)
    {
        const auto bit = static_cast<u8>(1U << i);
        if ((edges & bit) == 0U || (recent && (i / 2U != m_lastAxis / 2U)) ||
            ((m_seenAxes & bit) && nowMs - m_lastAxisPulseMs[i] < kPinCooldownMs))
        {
            continue;
        }
        if (PushTrackballEvent({kHallKeys[i], true, false, nowMs}))
        {
            m_seenAxes |= bit;
            m_lastAxis = static_cast<u8>(i);
            m_lastAxisPulseMs[i] = nowMs;
        }
        break;
    }
}

} // namespace gbx::bootloader::esp32s3
