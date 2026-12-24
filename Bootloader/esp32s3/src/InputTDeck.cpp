#include "gbx/Bootloader/Esp32S3/InputTDeck.hpp"

#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/Registers.hpp"

namespace gbx::bootloader::esp32s3
{
namespace
{

constexpr u32 kI2cPollIntervalMs = 15;
constexpr u32 kI2cTimeoutSpins = 4000;
constexpr u32 kVerticalPulseCooldownMs = 45;
constexpr u32 kHorizontalPulseCooldownMs = 65;
constexpr u32 kCrossAxisLockoutMs = 90;
constexpr u32 kClickDebounceMs = 30;

} // namespace

void InputTDeck::Init(bool enableI2cKeyboard) noexcept
{
    HardwareBringup& hw = HardwareBringup::Instance();
    hw.ConfigureGpioInputPullup(regs::kPinTrackballUp);
    hw.ConfigureGpioInputPullup(regs::kPinTrackballDown);
    hw.ConfigureGpioInputPullup(regs::kPinTrackballLeft);
    hw.ConfigureGpioInputPullup(regs::kPinTrackballRight);
    hw.ConfigureGpioInputPullup(regs::kPinTrackballClick);

    // Sample resting Hall-effect levels at init so magnets resting LOW never fire fake boot events.
    m_prevHallLevels = {
        hw.ReadGpio(regs::kPinTrackballUp),
        hw.ReadGpio(regs::kPinTrackballDown),
        hw.ReadGpio(regs::kPinTrackballLeft),
        hw.ReadGpio(regs::kPinTrackballRight),
    };
    m_lastAxisPulseMs.fill(0);
    m_lastVerticalPulseMs = 0;
    m_clickPressed = !hw.ReadGpio(regs::kPinTrackballClick);
    m_lastClickChangeMs = 0;
    m_pendingReleaseKey = BootInputKey::None;
    m_lastI2cPollMs = hw.MonotonicMs();

    m_i2cEnabled = enableI2cKeyboard;
    if (m_i2cEnabled)
    {
        InitI2c0();
    }
}

void InputTDeck::ConfigureOpenDrainPin(u8 gpio, u32 signalIdx) noexcept
{
    // Enable open-drain driver with internal pull-up; output stays enabled for open-drain release.
    HardwareBringup::Instance().WriteGpio(gpio, true);

    const u32 mux = (regs::kIoMuxFuncGpio << regs::kIoMuxMcuSelShift) | regs::kIoMuxFunIe |
                    regs::kIoMuxFunPu | (2u << regs::kIoMuxFunDrvShift);
    regs::WriteReg(regs::IoMuxRegForGpio(gpio), mux);
    regs::SetBits(regs::GpioPinReg(gpio), regs::kGpioPinPadDriverOpenDrain);
    regs::WriteReg(regs::GpioFuncOutSelReg(gpio), signalIdx);
    regs::WriteReg(regs::GpioFuncInSelReg(signalIdx), regs::kGpioInSelMatrixEnable | gpio);

    if (gpio < 32)
    {
        regs::WriteReg(regs::kGpioEnableW1tsReg, 1u << gpio);
    }
    else
    {
        regs::WriteReg(regs::kGpioEnable1W1tsReg, 1u << (gpio - 32));
    }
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

    // Master mode, open-drain SDA/SCL, peripheral clock enabled.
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

bool InputTDeck::ReadKeyboardByte(u8& outChar) noexcept
{
    outChar = 0;
    if (!m_i2cEnabled)
    {
        return false;
    }

#if defined(__XTENSA__)
    if ((regs::ReadReg(regs::kI2c0SrReg) & regs::kI2cSrBusBusy) != 0)
    {
        InitI2c0();
        return false;
    }

    ResetI2cFifos();
    regs::WriteReg(regs::kI2c0IntClrReg, 0xFFFFFFFF);

    // Queue slave read address byte: (0x55 << 1) | 1 = 0xAB.
    regs::WriteReg(regs::kI2c0DataReg, (static_cast<u32>(regs::kKeyboardI2cAddr) << 1) | 1u);

    // Command sequence: RSTART -> WRITE(1, check ACK=0) -> READ(1, send NACK=1) -> STOP.
    regs::WriteReg(regs::kI2c0Comd0Reg + 0,
                   regs::I2cMakeCmd(regs::kI2cCmdRestart, 0, false, false, false));
    regs::WriteReg(regs::kI2c0Comd0Reg + 4,
                   regs::I2cMakeCmd(regs::kI2cCmdWrite, 1, true, false, false));
    regs::WriteReg(regs::kI2c0Comd0Reg + 8,
                   regs::I2cMakeCmd(regs::kI2cCmdRead, 1, false, false, true));
    regs::WriteReg(regs::kI2c0Comd0Reg + 12,
                   regs::I2cMakeCmd(regs::kI2cCmdStop, 0, false, false, false));

    regs::SetBits(regs::kI2c0CtrReg, regs::kI2cCtrConfUpgate);
    regs::SetBits(regs::kI2c0CtrReg, regs::kI2cCtrTransStart);

    constexpr u32 kErrMask =
        regs::kI2cIntNackRaw | regs::kI2cIntTimeOutRaw | regs::kI2cIntArbLostRaw;
    u32 spins = kI2cTimeoutSpins;

    while (spins-- > 0)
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
            const u32 rxCount = (regs::ReadReg(regs::kI2c0SrReg) & regs::kI2cSrRxFifoCntMask) >>
                                regs::kI2cSrRxFifoCntShift;
            if (rxCount == 0)
            {
                return false;
            }

            const u8 value = static_cast<u8>(regs::ReadReg(regs::kI2c0DataReg) & 0xFF);
            if (value == 0)
            {
                return false;
            }

            outChar = value;
            return true;
        }
    }

    // Timeout: clear state so subsequent polls never get stuck.
    regs::WriteReg(regs::kI2c0IntClrReg, 0xFFFFFFFF);
    return false;
#else
    return false;
#endif
}

BootInputKey InputTDeck::MapAsciiToKey(u8 ch) noexcept
{
    switch (ch)
    {
    case 0x0D: // CR / Enter
    case 0x0A: // LF
        return BootInputKey::Enter;
    case 0x08: // Backspace
    case 0x7F: // DEL
    case 0x1B: // Esc
        return BootInputKey::Back;
    case 'w':
    case 'W':
    case 'k':
    case 'K':
        return BootInputKey::Up;
    case 's':
    case 'S':
    case 'j':
    case 'J':
        return BootInputKey::Down;
    case 'a':
    case 'A':
    case 'h':
    case 'H':
        return BootInputKey::Left;
    case 'd':
    case 'D':
    case 'l':
    case 'L':
        return BootInputKey::Right;
    default:
        return BootInputKey::None;
    }
}

BootTrackballState InputTDeck::ReadBootTrackball() noexcept
{
    // On LilyGO T-Deck Plus, GPIOs 1/2/3/15 are Hall sensors whose resting state
    // depends on the magnet angle. Only CLICK (GPIO 0) is a reliable held boot trigger.
    const HardwareBringup& hw = HardwareBringup::Instance();
    BootTrackballState state{};
    state.click = !hw.ReadGpio(regs::kPinTrackballClick);
    return state;
}

bool InputTDeck::PollRawAscii(u8& outChar) noexcept
{
    outChar = 0;
    const u32 nowMs = HardwareBringup::Instance().MonotonicMs();
    if (!m_i2cEnabled || (nowMs - m_lastI2cPollMs) < kI2cPollIntervalMs)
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

    // Emit matching synthetic release for discrete Hall-effect & I2C impulses so
    // RecoveryMenu::Tick() never triggers runaway auto-repeat.
    if (m_pendingReleaseKey != BootInputKey::None)
    {
        const BootInputKey key = m_pendingReleaseKey;
        m_pendingReleaseKey = BootInputKey::None;
        return BootInputEvent{key, false, false, nowMs};
    }

    // 1. Mechanical trackball CLICK pushbutton (GPIO 0, active-LOW with debounce).
    const bool clickNow = !hw.ReadGpio(regs::kPinTrackballClick);
    if (clickNow != m_clickPressed && (nowMs - m_lastClickChangeMs) >= kClickDebounceMs)
    {
        m_clickPressed = clickNow;
        m_lastClickChangeMs = nowMs;
        return BootInputEvent{BootInputKey::Click, clickNow, false, nowMs};
    }

    // 2. Hall-effect trackball axes: emit one pulse on any level transition (HIGH<->LOW).
    constexpr std::array<u8, 4> kHallPins = {
        regs::kPinTrackballUp,
        regs::kPinTrackballDown,
        regs::kPinTrackballLeft,
        regs::kPinTrackballRight,
    };
    constexpr std::array<BootInputKey, 4> kHallKeys = {
        BootInputKey::Up,
        BootInputKey::Down,
        BootInputKey::Left,
        BootInputKey::Right,
    };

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
        if ((nowMs - m_lastAxisPulseMs[i]) < cooldownMs)
        {
            continue;
        }
        if (!isVertical && (nowMs - m_lastVerticalPulseMs) < kCrossAxisLockoutMs)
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

    // 3. Poll ESP32-C3 I2C keyboard (0x55); synthesize release on next Poll().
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
