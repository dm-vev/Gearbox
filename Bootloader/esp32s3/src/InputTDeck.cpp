#include "gbx/Bootloader/Esp32S3/InputTDeck.hpp"

#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/Registers.hpp"

namespace gbx::bootloader::esp32s3
{
namespace
{

constexpr u32 kVerticalPulseCooldownMs = 28;
constexpr u32 kHorizontalPulseCooldownMs = 36;
constexpr u32 kCrossAxisLockoutMs = 50;
constexpr u32 kClickDebounceMs = 25;
constexpr u8 kKeyboardBacklightCmd = 0x01;
constexpr usize kI2cMaxFifoPayload = 16;

constexpr std::array<u8, 4> kHallPins = {regs::kPinTrackballUp, regs::kPinTrackballDown,
                                         regs::kPinTrackballLeft, regs::kPinTrackballRight};
constexpr std::array<BootInputKey, 4> kHallKeys = {BootInputKey::Up, BootInputKey::Down,
                                                   BootInputKey::Left, BootInputKey::Right};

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
    regs::SetBits(regs::kSystemPeripClkEn0Reg, regs::kSystemI2cExt0ClkEn);
    regs::SetBits(regs::kSystemPeripRstEn0Reg, regs::kSystemI2cExt0Rst);
    regs::ClearBits(regs::kSystemPeripRstEn0Reg, regs::kSystemI2cExt0Rst);
    ConfigureOpenDrainPin(regs::kPinI2cSda, regs::kSigI2cExt0Sda);
    ConfigureOpenDrainPin(regs::kPinI2cScl, regs::kSigI2cExt0Scl);
    regs::WriteReg(regs::kI2c0CtrReg, regs::kI2cCtrMsMode | regs::kI2cCtrSdaForceOut |
                                          regs::kI2cCtrSclForceOut | regs::kI2cCtrClkEn);
    // 40 MHz XTAL -> 400 kHz Fast Mode (100 cycles/bit).
    constexpr std::array<RegWrite, 12> kTiming{{
        {regs::kI2c0ClkConfReg, regs::kI2cClkConfSclkActive},
        {regs::kI2c0SclLowPeriodReg, 50u},
        {regs::kI2c0SclHighPeriodReg, 44u | (6u << 9)},
        {regs::kI2c0SdaHoldReg, 12u},
        {regs::kI2c0SdaSampleReg, 12u},
        {regs::kI2c0SclStartHoldReg, 25u},
        {regs::kI2c0SclRstartSetupReg, 25u},
        {regs::kI2c0SclStopHoldReg, 25u},
        {regs::kI2c0SclStopSetupReg, 25u},
        {regs::kI2c0ToReg, 16u | regs::kI2cToTimeOutEn},
        {regs::kI2c0FilterCfgReg, regs::kI2cFilterSclEn | regs::kI2cFilterSdaEn | (2u << 4) | 2u},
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

bool InputTDeck::RunI2cTransaction() noexcept
{
#if defined(__XTENSA__)
    constexpr u32 kI2cTimeoutSpins = 4000;
    regs::SetBits(regs::kI2c0CtrReg, regs::kI2cCtrConfUpgate | regs::kI2cCtrTransStart);
    constexpr u32 kErrMask =
        regs::kI2cIntNackRaw | regs::kI2cIntTimeOutRaw | regs::kI2cIntArbLostRaw;
    for (u32 spins = kI2cTimeoutSpins; spins > 0; --spins)
    {
        const u32 raw = regs::ReadReg(regs::kI2c0IntRawReg);
        if ((raw & (kErrMask | regs::kI2cIntTransCompleteRaw)) != 0)
        {
            regs::WriteReg(regs::kI2c0IntClrReg, 0xFFFFFFFF);
            return (raw & kErrMask) == 0;
        }
    }
    regs::WriteReg(regs::kI2c0IntClrReg, 0xFFFFFFFF);
#endif
    return false;
}

bool InputTDeck::I2cWriteBytes(u8 addr7, const u8* data, usize len) noexcept
{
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
    return RunI2cTransaction();
}

bool InputTDeck::I2cWriteRead(u8 addr7, const u8* tx, usize txLen, u8* rx, usize rxLen) noexcept
{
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
    const u32 rxCount = RunI2cTransaction()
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

bool InputTDeck::ReadKeyboardByte(u8& outChar) noexcept
{
    u8 value = 0;
    const bool ok = I2cWriteRead(regs::kKeyboardI2cAddr, nullptr, 0u, &value, 1u) && value != 0u;
    outChar = ok ? value : 0u;
    return ok;
}

void InputTDeck::SetKeyboardBacklight(u8 level) noexcept
{
    if (!m_i2cEnabled || m_i2cSuspended)
    {
        return;
    }
    m_keyboardBacklightLevel = level;
    const std::array<u8, 2> packet{kKeyboardBacklightCmd, level};
    static_cast<void>(I2cWriteBytes(regs::kKeyboardI2cAddr, packet.data(), packet.size()));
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
        const bool isVert = (i < 2);
        const u32 cool = isVert ? kVerticalPulseCooldownMs : kHorizontalPulseCooldownMs;
        if ((nowMs - m_lastAxisPulseMs[i]) < cool ||
            (!isVert && (nowMs - m_lastVerticalPulseMs) < kCrossAxisLockoutMs))
        {
            continue;
        }
        m_lastAxisPulseMs[i] = nowMs;
        m_lastVerticalPulseMs = isVert ? nowMs : m_lastVerticalPulseMs;
        m_pendingReleaseKey = kHallKeys[i];
        return BootInputEvent{kHallKeys[i], true, false, nowMs};
    }
    return BootInputEvent{BootInputKey::None, false, false, nowMs};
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
