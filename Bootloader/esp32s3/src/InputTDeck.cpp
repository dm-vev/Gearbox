/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   InputTDeck.cpp
 *
 * Implements I2C0 keyboard polling with clock fallback on repeated NACKs and
 * edge-latched GPIO trackball decoding into a bounded ring buffer. Uses fixed
 * static state only (zero heap); polled single-threaded context assumed.
 */

#include "gbx/Bootloader/Esp32S3/InputTDeck.hpp"

#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/Registers.hpp"

namespace gbx::bootloader::esp32s3
{
namespace
{

constexpr usize kI2cMaxFifoPayload = 16;

constexpr std::array<u8, 4> kHallPins = {regs::kPinTrackballUp, regs::kPinTrackballDown,
                                         regs::kPinTrackballLeft, regs::kPinTrackballRight};
struct RegWrite
{
    u32 reg;
    u32 val;
};
void QueueI2cCmd(u32 slot, u32 op, u8 bytes, bool ackChk, bool ackVal) noexcept
{
    regs::WriteReg(regs::kI2c0Comd0Reg + (slot * 4u),
                   regs::I2cMakeCmd(op, bytes, ackChk, false, ackVal));
}
void PushI2cTxBytes(u8 addrByte, const u8* data, usize len) noexcept
{
    regs::WriteReg(regs::kI2c0DataReg, addrByte);
    for (usize i = 0; i < len; ++i)
    {
        regs::WriteReg(regs::kI2c0DataReg, data[i]);
    }
}
bool CheckBusReady(bool enabled, bool suspended, bool badArgs) noexcept
{
    return enabled && !suspended && !badArgs;
}

} // namespace

void InputTDeck::ResetTrackball() noexcept
{
    HardwareBringup& hw = HardwareBringup::Instance();
    for (usize i = 0; i < kHallPins.size(); ++i)
    {
        hw.ConfigureGpioInputPullup(kHallPins[i]);
        m_prevHallLevels[i] = hw.ReadGpio(kHallPins[i]);
    }
    hw.ConfigureGpioInputPullup(regs::kPinTrackballClick);
    ConfigureTrackballEdgeLatches();
    m_lastAxisPulseMs.fill(0);
    m_seenAxes = 0;
    m_clickCandidate = false;
#if defined(__XTENSA__)
    m_clickPressed = !hw.ReadGpio(regs::kPinTrackballClick);
#else
    m_clickPressed = false;
#endif
    m_lastClickChangeMs = 0;
    m_pendingReleaseKey = BootInputKey::None;
    m_tbHead = 0;
    m_tbTail = 0;
    m_tbCount = 0;
}

void InputTDeck::Init(bool enableI2cKeyboard) noexcept
{
    ResetTrackball();
    m_retryBacklight = false;
    m_droppedPulses = 0;
    m_lastI2cPollMs = HardwareBringup::Instance().MonotonicMs() - m_i2cPollIntervalMs;
    m_i2cSuspended = false;
    m_keyboardBacklightLevel = 0;
    m_i2cClockKhz = kDefaultI2cKhz;
    m_i2cEnabled = enableI2cKeyboard;
    if (m_i2cEnabled)
    {
        InitI2c0();
    }
}

void InputTDeck::ConfigureOpenDrainPin(u8 gpio, u32 signalIdx) noexcept
{
    HardwareBringup::Instance().WriteGpio(gpio, true);
    const u32 mux = (regs::kIoMuxFuncGpio << regs::kIoMuxMcuSelShift) | regs::kIoMuxFunIe |
                    regs::kIoMuxFunPu | (2u << regs::kIoMuxFunDrvShift);
    regs::WriteReg(regs::IoMuxRegForGpio(gpio), mux);
    regs::SetBits(regs::GpioPinReg(gpio), regs::kGpioPinPadDriverOpenDrain);
    regs::WriteReg(regs::GpioFuncOutSelReg(gpio), signalIdx);
    regs::WriteReg(regs::GpioFuncInSelReg(signalIdx), regs::kGpioInSelMatrixEnable | gpio);
    regs::WriteReg((gpio < 32) ? regs::kGpioEnableW1tsReg : regs::kGpioEnable1W1tsReg,
                   1u << (gpio & 31u));
}

void InputTDeck::ResetI2cFifos() noexcept
{
    regs::SetBits(regs::kI2c0FifoConfReg, regs::kI2cFifoConfTxRst | regs::kI2cFifoConfRxRst);
    regs::ClearBits(regs::kI2c0FifoConfReg, regs::kI2cFifoConfTxRst | regs::kI2cFifoConfRxRst);
}

void InputTDeck::InitI2c0() noexcept
{
    const I2c0TimingConfig t = ComputeI2c0Timing(m_i2cClockKhz);
    m_i2cClockKhz = t.busKhz;
    regs::SetBits(regs::kSystemPeripClkEn0Reg, regs::kSystemI2cExt0ClkEn);
    regs::SetBits(regs::kSystemPeripRstEn0Reg, regs::kSystemI2cExt0Rst);
    regs::ClearBits(regs::kSystemPeripRstEn0Reg, regs::kSystemI2cExt0Rst);
    ConfigureOpenDrainPin(regs::kPinI2cSda, regs::kSigI2cExt0Sda);
    ConfigureOpenDrainPin(regs::kPinI2cScl, regs::kSigI2cExt0Scl);
    regs::WriteReg(regs::kI2c0CtrReg, regs::kI2cCtrMsMode | regs::kI2cCtrSdaForceOut |
                                          regs::kI2cCtrSclForceOut | regs::kI2cCtrClkEn);
    const std::array<RegWrite, 12> kTiming{{
        {regs::kI2c0ClkConfReg, regs::kI2cClkConfSclkActive},
        {regs::kI2c0SclLowPeriodReg, t.sclLowPeriod},
        {regs::kI2c0SclHighPeriodReg,
         static_cast<u32>(t.sclHighPeriod) | (static_cast<u32>(t.sclWaitHighPeriod) << 9)},
        {regs::kI2c0SdaHoldReg, t.sdaHold},
        {regs::kI2c0SdaSampleReg, t.sdaSample},
        {regs::kI2c0SclStartHoldReg, t.sclStartHold},
        {regs::kI2c0SclRstartSetupReg, t.sclRstartSetup},
        {regs::kI2c0SclStopHoldReg, t.sclStopHold},
        {regs::kI2c0SclStopSetupReg, t.sclStopSetup},
        {regs::kI2c0ToReg, 16u | regs::kI2cToTimeOutEn},
        {regs::kI2c0FilterCfgReg, regs::kI2cFilterSclEn | regs::kI2cFilterSdaEn |
                                      (static_cast<u32>(t.filterThreshold) << 4) |
                                      t.filterThreshold},
        {regs::kI2c0FifoConfReg, 0u},
    }};
    for (const RegWrite& rw : kTiming)
    {
        regs::WriteReg(rw.reg, rw.val);
    }
    ResetI2cFifos();
    regs::SetBits(regs::kI2c0CtrReg, regs::kI2cCtrConfUpgate);
    regs::WriteReg(regs::kI2c0IntClrReg, 0xFFFFFFFF);
}

bool InputTDeck::PrepareI2cTransfer() noexcept
{
#if defined(__XTENSA__)
    if ((regs::ReadReg(regs::kI2c0SrReg) & regs::kI2cSrBusBusy) != 0)
    {
        InitI2c0();
        return false;
    }
    ResetI2cFifos();
    regs::WriteReg(regs::kI2c0IntClrReg, 0xFFFFFFFF);
    return true;
#else
    return false;
#endif
}

bool InputTDeck::RunI2cTransaction(bool* outNack) noexcept
{
    if (outNack != nullptr)
    {
        *outNack = false;
    }
#if defined(__XTENSA__)
    constexpr u32 kI2cTimeoutSpins = 40000;
    regs::SetBits(regs::kI2c0CtrReg, regs::kI2cCtrConfUpgate | regs::kI2cCtrTransStart);
    constexpr u32 kErrMask =
        regs::kI2cIntNackRaw | regs::kI2cIntTimeOutRaw | regs::kI2cIntArbLostRaw;
    for (u32 spins = kI2cTimeoutSpins; spins > 0; --spins)
    {
        const u32 raw = regs::ReadReg(regs::kI2c0IntRawReg);
        if ((raw & (kErrMask | regs::kI2cIntTransCompleteRaw)) != 0)
        {
            if (outNack != nullptr && (raw & regs::kI2cIntNackRaw) != 0)
            {
                *outNack = true;
            }
            regs::WriteReg(regs::kI2c0IntClrReg, 0xFFFFFFFF);
            return (raw & kErrMask) == 0;
        }
    }
    regs::WriteReg(regs::kI2c0IntClrReg, 0xFFFFFFFF);
#endif
    return false;
}

bool InputTDeck::I2cWriteBytes(u8 addr7, const u8* data, usize len, bool* outNack) noexcept
{
#if !defined(__XTENSA__)
    // Model the keyboard LED register on the host.
    if (m_i2cEnabled && !m_i2cSuspended && addr7 == regs::kKeyboardI2cAddr && data && len == 2U &&
        data[0] == 0x01U)
    {
        if (outNack)
            *outNack = !m_hostBacklightAck;
        return m_hostBacklightAck;
    }
#endif
    if (!CheckBusReady(m_i2cEnabled, m_i2cSuspended,
                       data == nullptr || len == 0u || len > kI2cMaxFifoPayload) ||
        !PrepareI2cTransfer())
    {
        return false;
    }
    PushI2cTxBytes(static_cast<u8>(addr7 << 1), data, len);
    QueueI2cCmd(0, regs::kI2cCmdRestart, 0, false, false);
    QueueI2cCmd(1, regs::kI2cCmdWrite, static_cast<u8>(len + 1u), true, false);
    QueueI2cCmd(2, regs::kI2cCmdStop, 0, false, false);
    return RunI2cTransaction(outNack);
}

bool InputTDeck::I2cWriteRead(u8 addr7, const u8* tx, usize txLen, u8* rx, usize rxLen,
                              bool* outNack) noexcept
{
#if !defined(__XTENSA__)
    // Consume one injected byte only on a real keyboard read with an active bus.
    if (m_i2cEnabled && !m_i2cSuspended && addr7 == regs::kKeyboardI2cAddr && !txLen && rx &&
        rxLen == 1U && m_hostKeyboardByte)
    {
        if (outNack)
            *outNack = false;
        *rx = m_hostKeyboardByte;
        m_hostKeyboardByte = 0U;
        return true;
    }
#endif
    const bool bad = rx == nullptr || rxLen == 0u || rxLen > kI2cMaxFifoPayload ||
                     txLen > kI2cMaxFifoPayload || (txLen > 0u && tx == nullptr);
    if (!CheckBusReady(m_i2cEnabled, m_i2cSuspended, bad) || !PrepareI2cTransfer())
    {
        return false;
    }
    u32 slot = 0;
    if (txLen > 0u)
    {
        PushI2cTxBytes(static_cast<u8>(addr7 << 1), tx, txLen);
        QueueI2cCmd(slot++, regs::kI2cCmdRestart, 0, false, false);
        QueueI2cCmd(slot++, regs::kI2cCmdWrite, static_cast<u8>(txLen + 1u), true, false);
    }
    regs::WriteReg(regs::kI2c0DataReg, (static_cast<u32>(addr7) << 1) | 1u);
    QueueI2cCmd(slot++, regs::kI2cCmdRestart, 0, false, false);
    QueueI2cCmd(slot++, regs::kI2cCmdWrite, 1, true, false);
    if (rxLen > 1u)
    {
        QueueI2cCmd(slot++, regs::kI2cCmdRead, static_cast<u8>(rxLen - 1u), false, false);
    }
    QueueI2cCmd(slot++, regs::kI2cCmdRead, 1, false, true);
    QueueI2cCmd(slot, regs::kI2cCmdStop, 0, false, false);
    const u32 rxCount = RunI2cTransaction(outNack)
                            ? ((regs::ReadReg(regs::kI2c0SrReg) & regs::kI2cSrRxFifoCntMask) >>
                               regs::kI2cSrRxFifoCntShift)
                            : 0u;
    if (rxCount < rxLen)
    {
        return false;
    }
    for (usize i = 0; i < rxLen; ++i)
    {
        rx[i] = static_cast<u8>(regs::ReadReg(regs::kI2c0DataReg) & 0xFFu);
    }
    return true;
}

void InputTDeck::SetI2cSuspended(bool suspended) noexcept
{
    if (m_i2cSuspended == suspended || !m_i2cEnabled)
    {
        m_i2cSuspended = suspended;
        return;
    }
    m_i2cSuspended = suspended;
    suspended ? regs::ClearBits(regs::kSystemPeripClkEn0Reg, regs::kSystemI2cExt0ClkEn)
              : InitI2c0();
}

BootInputKey InputTDeck::MapAsciiToKey(u8 ch) noexcept
{
    const u8 lo = (ch >= 'A' && ch <= 'Z') ? static_cast<u8>(ch + ('a' - 'A')) : ch;
    return (ch == 0x0D || ch == 0x0A)               ? BootInputKey::Enter
           : (ch == 0x08 || ch == 0x7F || ch == 27) ? BootInputKey::Back
           : (lo == 'w' || lo == 'k')               ? BootInputKey::Up
           : (lo == 's' || lo == 'j')               ? BootInputKey::Down
           : (lo == 'a' || lo == 'h')               ? BootInputKey::Left
           : (lo == 'd' || lo == 'l')               ? BootInputKey::Right
                                                    : BootInputKey::None;
}

BootTrackballState InputTDeck::ReadBootTrackball() noexcept
{
    return BootTrackballState{!HardwareBringup::Instance().ReadGpio(regs::kPinTrackballClick)};
}

bool InputTDeck::PollRawAscii(u8& outChar) noexcept
{
    outChar = 0;
    const u32 nowMs = HardwareBringup::Instance().MonotonicMs();
    if (!m_i2cEnabled || m_i2cSuspended || (nowMs - m_lastI2cPollMs) < m_i2cPollIntervalMs)
    {
        return false;
    }
    m_lastI2cPollMs = nowMs;
    return ReadKeyboardByte(outChar);
}

BootInputEvent InputTDeck::PollTrackball() noexcept
{
    const u32 nowMs = HardwareBringup::Instance().MonotonicMs();
    CaptureTrackballEdges(nowMs);
    if (m_pendingReleaseKey != BootInputKey::None)
    {
        const BootInputKey key = m_pendingReleaseKey;
        m_pendingReleaseKey = BootInputKey::None;
        return BootInputEvent{key, false, false, nowMs};
    }
    BootInputEvent ev{BootInputKey::None, false, false, nowMs};
    if (PopTrackballEvent(ev) && ev.pressed && ev.key != BootInputKey::Click)
    {
        m_pendingReleaseKey = ev.key;
    }
    return ev;
}

BootInputEvent InputTDeck::Poll() noexcept
{
    if (const BootInputEvent tb = PollTrackball(); tb.key != BootInputKey::None)
    {
        return tb;
    }
    u8 ascii = 0;
    const BootInputKey mapped = PollRawAscii(ascii) ? MapAsciiToKey(ascii) : BootInputKey::None;
    const u32 nowMs = HardwareBringup::Instance().MonotonicMs();
    if (mapped != BootInputKey::None)
    {
        m_pendingReleaseKey = mapped;
        return BootInputEvent{mapped, true, false, nowMs};
    }
    return BootInputEvent{BootInputKey::None, false, false, nowMs};
}

} // namespace gbx::bootloader::esp32s3
