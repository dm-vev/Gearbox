#include "gbx/Bootloader/Esp32S3/InputTDeck.hpp"

#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/Registers.hpp"

namespace gbx::bootloader::esp32s3
{
namespace
{

constexpr u32 kI2cTimeoutSpins = 4000;
constexpr u32 kVerticalPulseCooldownMs = 45;
constexpr u32 kHorizontalPulseCooldownMs = 65;
constexpr u32 kCrossAxisLockoutMs = 90;
constexpr u32 kClickDebounceMs = 30;
constexpr u8 kKeyboardBacklightCmd = 0x01;

constexpr std::array<u8, 4> kHallPins = {regs::kPinTrackballUp, regs::kPinTrackballDown,
                                         regs::kPinTrackballLeft, regs::kPinTrackballRight};
constexpr std::array<BootInputKey, 4> kHallKeys = {BootInputKey::Up, BootInputKey::Down,
                                                   BootInputKey::Left, BootInputKey::Right};
constexpr std::array<u8, 21> kKeyChars = {0x0D, 0x0A, 0x08, 0x7F, 0x1B, 'w', 'W',
                                          'k',  'K',  's',  'S',  'j',  'J', 'a',
                                          'A',  'h',  'H',  'd',  'D',  'l', 'L'};
constexpr std::array<BootInputKey, 21> kKeyValues = {
    BootInputKey::Enter, BootInputKey::Enter, BootInputKey::Back,  BootInputKey::Back,
    BootInputKey::Back,  BootInputKey::Up,    BootInputKey::Up,    BootInputKey::Up,
    BootInputKey::Up,    BootInputKey::Down,  BootInputKey::Down,  BootInputKey::Down,
    BootInputKey::Down,  BootInputKey::Left,  BootInputKey::Left,  BootInputKey::Left,
    BootInputKey::Left,  BootInputKey::Right, BootInputKey::Right, BootInputKey::Right,
    BootInputKey::Right};

void QueueI2cCmd(u32 slot, u32 op, u8 bytes, bool ackChk, bool ackVal) noexcept
{
    regs::WriteReg(regs::kI2c0Comd0Reg + (slot * 4u),
                   regs::I2cMakeCmd(op, bytes, ackChk, false, ackVal));
}

} // namespace

void InputTDeck::Init(bool enableI2cKeyboard) noexcept
{
    HardwareBringup& hw = HardwareBringup::Instance();
    for (usize i = 0; i < kHallPins.size(); ++i)
    {
        hw.ConfigureGpioInputPullup(kHallPins[i]);
        m_prevHallLevels[i] = hw.ReadGpio(kHallPins[i]);
    }
    hw.ConfigureGpioInputPullup(regs::kPinTrackballClick);

    m_lastAxisPulseMs.fill(0);
    m_lastVerticalPulseMs = 0;
    m_clickPressed = !hw.ReadGpio(regs::kPinTrackballClick);
    m_lastClickChangeMs = 0;
    m_pendingReleaseKey = BootInputKey::None;
    m_lastI2cPollMs = hw.MonotonicMs();
    m_i2cSuspended = false;
    m_keyboardBacklightLevel = 0;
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
    const u32 enReg = (gpio < 32) ? regs::kGpioEnableW1tsReg : regs::kGpioEnable1W1tsReg;
    regs::WriteReg(enReg, 1u << (gpio & 31u));
}

void InputTDeck::ResetI2cFifos() noexcept
{
    regs::SetBits(regs::kI2c0FifoConfReg, regs::kI2cFifoConfTxRst | regs::kI2cFifoConfRxRst);
    regs::ClearBits(regs::kI2c0FifoConfReg, regs::kI2cFifoConfTxRst | regs::kI2cFifoConfRxRst);
}

void InputTDeck::InitI2c0() noexcept
{
    regs::SetBits(regs::kSystemPeripClkEn0Reg, regs::kSystemI2cExt0ClkEn);
    regs::SetBits(regs::kSystemPeripRstEn0Reg, regs::kSystemI2cExt0Rst);
    regs::ClearBits(regs::kSystemPeripRstEn0Reg, regs::kSystemI2cExt0Rst);

    ConfigureOpenDrainPin(regs::kPinI2cSda, regs::kSigI2cExt0Sda);
    ConfigureOpenDrainPin(regs::kPinI2cScl, regs::kSigI2cExt0Scl);
    regs::WriteReg(regs::kI2c0CtrReg, regs::kI2cCtrMsMode | regs::kI2cCtrSdaForceOut |
                                          regs::kI2cCtrSclForceOut | regs::kI2cCtrClkEn);
    // I2C0 source clock is 40 MHz XTAL (sclk_sel = 0). 100 kHz -> 400 cycles/bit.
    regs::WriteReg(regs::kI2c0ClkConfReg, regs::kI2cClkConfSclkActive);
    regs::WriteReg(regs::kI2c0SclLowPeriodReg, 200);
    regs::WriteReg(regs::kI2c0SclHighPeriodReg, 192u | (8u << 9));
    regs::WriteReg(regs::kI2c0SdaHoldReg, 50);
    regs::WriteReg(regs::kI2c0SdaSampleReg, 50);
    regs::WriteReg(regs::kI2c0SclStartHoldReg, 100);
    regs::WriteReg(regs::kI2c0SclRstartSetupReg, 100);
    regs::WriteReg(regs::kI2c0SclStopHoldReg, 100);
    regs::WriteReg(regs::kI2c0SclStopSetupReg, 100);
    regs::WriteReg(regs::kI2c0ToReg, 16u | regs::kI2cToTimeOutEn);
    regs::WriteReg(regs::kI2c0FilterCfgReg,
                   regs::kI2cFilterSclEn | regs::kI2cFilterSdaEn | (4u << 4) | 4u);
    regs::WriteReg(regs::kI2c0FifoConfReg, 0);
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

bool InputTDeck::RunI2cTransaction() noexcept
{
#if defined(__XTENSA__)
    regs::SetBits(regs::kI2c0CtrReg, regs::kI2cCtrConfUpgate);
    regs::SetBits(regs::kI2c0CtrReg, regs::kI2cCtrTransStart);
    constexpr u32 kErrMask =
        regs::kI2cIntNackRaw | regs::kI2cIntTimeOutRaw | regs::kI2cIntArbLostRaw;
    for (u32 spins = kI2cTimeoutSpins; spins > 0; --spins)
    {
        const u32 raw = regs::ReadReg(regs::kI2c0IntRawReg);
        if ((raw & kErrMask) != 0)
        {
            regs::WriteReg(regs::kI2c0IntClrReg, 0xFFFFFFFF);
            return false;
        }
        if ((raw & regs::kI2cIntTransCompleteRaw) != 0)
        {
            regs::WriteReg(regs::kI2c0IntClrReg, 0xFFFFFFFF);
            return true;
        }
    }
    regs::WriteReg(regs::kI2c0IntClrReg, 0xFFFFFFFF);
#endif
    return false;
}

bool InputTDeck::ReadKeyboardByte(u8& outChar) noexcept
{
    outChar = 0;
    if (!m_i2cEnabled || m_i2cSuspended || !PrepareI2cTransfer())
    {
        return false;
    }
    regs::WriteReg(regs::kI2c0DataReg, (static_cast<u32>(regs::kKeyboardI2cAddr) << 1) | 1u);
    QueueI2cCmd(0, regs::kI2cCmdRestart, 0, false, false);
    QueueI2cCmd(1, regs::kI2cCmdWrite, 1, true, false);
    QueueI2cCmd(2, regs::kI2cCmdRead, 1, false, true);
    QueueI2cCmd(3, regs::kI2cCmdStop, 0, false, false);
    if (!RunI2cTransaction())
    {
        return false;
    }

    const u32 rxCount =
        (regs::ReadReg(regs::kI2c0SrReg) & regs::kI2cSrRxFifoCntMask) >> regs::kI2cSrRxFifoCntShift;
    const u8 value = (rxCount > 0) ? static_cast<u8>(regs::ReadReg(regs::kI2c0DataReg) & 0xFF) : 0u;
    if (value == 0)
    {
        return false;
    }
    outChar = value;
    return true;
}

void InputTDeck::SetKeyboardBacklight(u8 level) noexcept
{
    if (!m_i2cEnabled || m_i2cSuspended)
    {
        return;
    }
    m_keyboardBacklightLevel = level;
    if (!PrepareI2cTransfer())
    {
        return;
    }
    regs::WriteReg(regs::kI2c0DataReg, static_cast<u32>(regs::kKeyboardI2cAddr) << 1);
    regs::WriteReg(regs::kI2c0DataReg, kKeyboardBacklightCmd);
    regs::WriteReg(regs::kI2c0DataReg, level);
    QueueI2cCmd(0, regs::kI2cCmdRestart, 0, false, false);
    QueueI2cCmd(1, regs::kI2cCmdWrite, 3, true, false);
    QueueI2cCmd(2, regs::kI2cCmdStop, 0, false, false);
    (void)RunI2cTransaction();
}

void InputTDeck::SetI2cSuspended(bool suspended) noexcept
{
    if (m_i2cSuspended == suspended)
    {
        return;
    }
    m_i2cSuspended = suspended;
    if (!m_i2cEnabled)
    {
        return;
    }
    if (suspended)
    {
        regs::ClearBits(regs::kSystemPeripClkEn0Reg, regs::kSystemI2cExt0ClkEn);
    }
    else
    {
        InitI2c0();
    }
}

bool InputTDeck::HasAnyTrackballActivity() const noexcept
{
    const HardwareBringup& hw = HardwareBringup::Instance();
    if (!hw.ReadGpio(regs::kPinTrackballClick))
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
    return false;
}

BootInputKey InputTDeck::MapAsciiToKey(u8 ch) noexcept
{
    for (usize i = 0; i < kKeyChars.size(); ++i)
    {
        if (kKeyChars[i] == ch)
        {
            return kKeyValues[i];
        }
    }
    return BootInputKey::None;
}

BootTrackballState InputTDeck::ReadBootTrackball() noexcept
{
    BootTrackballState state{};
    state.click = !HardwareBringup::Instance().ReadGpio(regs::kPinTrackballClick);
    return state;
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
    const HardwareBringup& hw = HardwareBringup::Instance();
    const u32 nowMs = hw.MonotonicMs();
    if (m_pendingReleaseKey != BootInputKey::None)
    {
        const BootInputKey key = m_pendingReleaseKey;
        m_pendingReleaseKey = BootInputKey::None;
        return BootInputEvent{key, false, false, nowMs};
    }

    const bool clickNow = !hw.ReadGpio(regs::kPinTrackballClick);
    if (clickNow != m_clickPressed && (nowMs - m_lastClickChangeMs) >= kClickDebounceMs)
    {
        m_clickPressed = clickNow;
        m_lastClickChangeMs = nowMs;
        return BootInputEvent{BootInputKey::Click, clickNow, false, nowMs};
    }

    for (usize i = 0; i < kHallPins.size(); ++i)
    {
        const bool level = hw.ReadGpio(kHallPins[i]);
        if (level == m_prevHallLevels[i])
        {
            continue;
        }
        m_prevHallLevels[i] = level;

        const bool isVertical = (i < 2);
        const u32 cooldownMs = isVertical ? kVerticalPulseCooldownMs : kHorizontalPulseCooldownMs;
        if ((nowMs - m_lastAxisPulseMs[i]) < cooldownMs ||
            (!isVertical && (nowMs - m_lastVerticalPulseMs) < kCrossAxisLockoutMs))
        {
            continue;
        }

        m_lastAxisPulseMs[i] = nowMs;
        if (isVertical)
        {
            m_lastVerticalPulseMs = nowMs;
        }
        m_pendingReleaseKey = kHallKeys[i];
        return BootInputEvent{kHallKeys[i], true, false, nowMs};
    }
    return BootInputEvent{BootInputKey::None, false, false, nowMs};
}

BootInputEvent InputTDeck::Poll() noexcept
{
    const BootInputEvent tb = PollTrackball();
    if (tb.key != BootInputKey::None)
    {
        return tb;
    }

    u8 ascii = 0;
    if (PollRawAscii(ascii))
    {
        const BootInputKey mapped = MapAsciiToKey(ascii);
        if (mapped != BootInputKey::None)
        {
            m_pendingReleaseKey = mapped;
            return BootInputEvent{mapped, true, false, HardwareBringup::Instance().MonotonicMs()};
        }
    }
    return BootInputEvent{BootInputKey::None, false, false, tb.timestampMs};
}

} // namespace gbx::bootloader::esp32s3
