/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0) | Module: GbxBootloader
 * File:   HardwareBringup.cpp — Watchdogs, SYSTIMER, GPIO, dual log, reset/poweroff.
 */
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/Registers.hpp"
#include "gbx/Bootloader/Esp32S3/RomApi.hpp"
namespace gbx::bootloader::esp32s3
{
namespace
{
constinit HardwareBringup g_hardware{};
} // namespace
HardwareBringup& HardwareBringup::Instance() noexcept
{
    return g_hardware;
}

void HardwareBringup::FlushUsbSerial() noexcept
{
#if defined(__XTENSA__)
    if (!m_usbSerialEnabled || m_usbSerialPending == 0)
    {
        return;
    }

    regs::WriteReg(regs::kUsbSerialJtagEp1ConfReg, regs::kUsbSerialJtagWrDone);
    m_usbSerialPending = 0;
#endif
}

void HardwareBringup::WriteUsbSerialChar(char ch) noexcept
{
#if defined(__XTENSA__)
    if (!m_usbSerialEnabled)
    {
        return;
    }

    u32 spins = 2000;
    while ((regs::ReadReg(regs::kUsbSerialJtagEp1ConfReg) & regs::kUsbSerialJtagInEpDataFree) == 0)
    {
        if (--spins == 0)
        {
            return;
        }
    }

    regs::WriteReg(regs::kUsbSerialJtagEp1Reg, static_cast<u8>(ch));
    ++m_usbSerialPending;
    if (ch == '\n' || m_usbSerialPending >= 48)
    {
        FlushUsbSerial();
    }
#else
    (void)ch;
#endif
}

void HardwareBringup::WriteUart0Char(char ch) const noexcept
{
#if defined(__XTENSA__)
    u32 spins = 2000;
    while (((regs::ReadReg(regs::kUart0StatusReg) & regs::kUartTxFifoCntMask) >>
            regs::kUartTxFifoCntShift) >= 120)
    {
        if (--spins == 0)
        {
            return;
        }
    }

    regs::WriteReg(regs::kUart0FifoReg, static_cast<u8>(ch));
#else
    (void)ch;
#endif
}

void HardwareBringup::EarlyInit() noexcept
{
    DisableWatchdogs();
    EnableSystimer();
    LatchBoardPower();
}

void HardwareBringup::DisableWatchdogs() noexcept
{
    regs::WriteReg(regs::kRtcCntlWdtWProtectReg, regs::kRtcCntlWdtWKey); // RTC WDT
    regs::WriteReg(regs::kRtcCntlWdtConfig0Reg, 0);
    regs::WriteReg(regs::kRtcCntlWdtWProtectReg, 0);
    regs::WriteReg(regs::kRtcCntlSwdWProtectReg, regs::kRtcCntlSwdWKey); // Super WDT
    regs::SetBits(regs::kRtcCntlSwdConfReg, regs::kRtcCntlSwdAutoFeedEn | regs::kRtcCntlSwdDisable);
    regs::WriteReg(regs::kRtcCntlSwdWProtectReg, 0);
    regs::WriteReg(regs::kTimg0WdtWProtectReg, regs::kTimgWdtWKey); // TIMG0 WDT
    regs::WriteReg(regs::kTimg0WdtConfig0Reg, 0);
    regs::WriteReg(regs::kTimg0WdtWProtectReg, 0);
    regs::WriteReg(regs::kTimg1WdtWProtectReg, regs::kTimgWdtWKey); // TIMG1 WDT
    regs::WriteReg(regs::kTimg1WdtConfig0Reg, 0);
    regs::WriteReg(regs::kTimg1WdtWProtectReg, 0);
}

void HardwareBringup::ConfigureWatchdog(u32 timeoutMs) noexcept
{
    // TIMG0 MWDT runs at 80 MHz / 40000 = 2000 Hz (0.5 ms per tick).
    const u32 safeTimeoutMs = (timeoutMs == 0) ? 1000u : timeoutMs;
    const u32 stage0HoldTicks = safeTimeoutMs * 2u;

    regs::WriteReg(regs::kTimg0WdtWProtectReg, regs::kTimgWdtWKey);
    regs::WriteReg(regs::kTimg0WdtConfig0Reg, 0);
    regs::WriteReg(regs::kTimg0WdtConfig1Reg,
                   regs::kTimgWdtDefaultPrescaler << regs::kTimgWdtClkPrescaleShift);
    regs::WriteReg(regs::kTimg0WdtConfig2Reg, stage0HoldTicks);
    regs::WriteReg(regs::kTimg0WdtConfig0Reg, regs::kTimgWdtEn | regs::kTimgWdtStg0ResetSys |
                                                  regs::kTimgWdtSysResetLenMax |
                                                  regs::kTimgWdtCpuResetLenMax);
    regs::WriteReg(regs::kTimg0WdtFeedReg, 1u);
    regs::WriteReg(regs::kTimg0WdtWProtectReg, 0);
}

void HardwareBringup::FeedWatchdog() noexcept
{
    regs::WriteReg(regs::kTimg0WdtWProtectReg, regs::kTimgWdtWKey);
    regs::WriteReg(regs::kTimg0WdtFeedReg, 1u);
    regs::WriteReg(regs::kTimg0WdtWProtectReg, 0);
}

void HardwareBringup::DisableActiveWatchdog() noexcept
{
    regs::WriteReg(regs::kTimg0WdtWProtectReg, regs::kTimgWdtWKey);
    regs::WriteReg(regs::kTimg0WdtConfig0Reg, 0);
    regs::WriteReg(regs::kTimg0WdtWProtectReg, 0);
}

void HardwareBringup::EnableSystimer() noexcept
{
    regs::SetBits(regs::kSystemPeripClkEn0Reg, regs::kSystemSystimerClkEn);
    regs::ClearBits(regs::kSystemPeripRstEn0Reg, regs::kSystemSystimerRst);
    regs::SetBits(regs::kSystimerConfReg, regs::kSystimerClkEn | regs::kSystimerUnit0WorkEn);
}

void HardwareBringup::LatchBoardPower() noexcept
{
    // LilyGO T-Deck Plus BOARD_POWERON (GPIO 10) must be HIGH to power screen, keyboard, SD, LoRa.
    ConfigureGpioOutput(regs::kPinPowerOn, true);

    // Keep all SPI2 chip-selects deasserted HIGH so peripherals never contend on the shared bus.
    ConfigureGpioOutput(regs::kPinLoraCs, true);
    ConfigureGpioOutput(regs::kPinDisplayCs, true);
    ConfigureGpioOutput(regs::kPinMicroSdCs, true);
    ConfigureGpioOutput(regs::kPinDisplayDc, false);
    ConfigureGpioOutput(regs::kPinDisplayBacklight, true);

    DelayUs(100000);
}

void HardwareBringup::ConfigureGpioOutput(u8 gpio, bool initialHigh) noexcept
{
    // Drive output level before enabling output driver to prevent power-on glitches.
    WriteGpio(gpio, initialHigh);

    const u32 mux =
        (regs::kIoMuxFuncGpio << regs::kIoMuxMcuSelShift) | (2u << regs::kIoMuxFunDrvShift);
    regs::WriteReg(regs::IoMuxRegForGpio(gpio), mux);
    regs::WriteReg(regs::GpioFuncOutSelReg(gpio), regs::kGpioSigOutIdx);
    regs::ClearBits(regs::GpioPinReg(gpio), regs::kGpioPinPadDriverOpenDrain);

    if (gpio < 32)
    {
        regs::WriteReg(regs::kGpioEnableW1tsReg, 1u << gpio);
    }
    else
    {
        regs::WriteReg(regs::kGpioEnable1W1tsReg, 1u << (gpio - 32));
    }
}

void HardwareBringup::ConfigureGpioInputPullup(u8 gpio) noexcept
{
    if (gpio < 32)
    {
        regs::WriteReg(regs::kGpioEnableW1tcReg, 1u << gpio);
    }
    else
    {
        regs::WriteReg(regs::kGpioEnable1W1tcReg, 1u << (gpio - 32));
    }

    const u32 mux = (regs::kIoMuxFuncGpio << regs::kIoMuxMcuSelShift) | regs::kIoMuxFunIe |
                    regs::kIoMuxFunPu | (2u << regs::kIoMuxFunDrvShift);
    regs::WriteReg(regs::IoMuxRegForGpio(gpio), mux);
}

void HardwareBringup::WriteGpio(u8 gpio, bool high) noexcept
{
    if (gpio < 32)
    {
        const u32 mask = 1u << gpio;
        regs::WriteReg(high ? regs::kGpioOutW1tsReg : regs::kGpioOutW1tcReg, mask);
    }
    else
    {
        const u32 mask = 1u << (gpio - 32);
        regs::WriteReg(high ? regs::kGpioOut1W1tsReg : regs::kGpioOut1W1tcReg, mask);
    }
}

bool HardwareBringup::ReadGpio(u8 gpio) const noexcept
{
    if (gpio < 32)
    {
        return (regs::ReadReg(regs::kGpioInReg) & (1u << gpio)) != 0;
    }

    return (regs::ReadReg(regs::kGpioIn1Reg) & (1u << (gpio - 32))) != 0;
}

void HardwareBringup::SetUsbSerialEnabled(bool enabled) noexcept
{
    m_usbSerialEnabled = enabled;
}

void HardwareBringup::LogChar(char ch) noexcept
{
    WriteUart0Char(ch);
    WriteUsbSerialChar(ch);
}

void HardwareBringup::Log(std::string_view text) noexcept
{
    for (char ch : text)
    {
        if (ch == '\n')
        {
            LogChar('\r');
        }
        LogChar(ch);
    }

    FlushUsbSerial();
}

void HardwareBringup::LogLine(std::string_view text) noexcept
{
    Log(text);
    LogChar('\r');
    LogChar('\n');
    FlushUsbSerial();
}

void HardwareBringup::LogHex(u32 value) noexcept
{
    TextBuffer<12> text;
    text.AppendHex(value, true, true, 8);
    Log(text.View());
}

void HardwareBringup::DelayUs(u32 us) const noexcept
{
#if defined(__XTENSA__)
    ets_delay_us(us);
#else
    (void)us;
#endif
}

void HardwareBringup::AccountSleep(u32 beforeMs, u32 rtcElapsedMs) noexcept
{
    const u32 elapsed = MonotonicMs() - beforeMs;
    if (rtcElapsedMs > elapsed)
        m_sleepOffsetMs += rtcElapsedMs - elapsed;
}

u32 HardwareBringup::MonotonicMs() const noexcept
{
#if defined(__XTENSA__)
    regs::WriteReg(regs::kSystimerUnit0OpReg, regs::kSystimerUnit0Update);

    u32 spins = 1000;
    while ((regs::ReadReg(regs::kSystimerUnit0OpReg) & regs::kSystimerUnit0ValueValid) == 0)
    {
        if (--spins == 0)
        {
            break;
        }
    }

    const u32 hi = regs::ReadReg(regs::kSystimerUnit0ValueHiReg);
    const u32 lo = regs::ReadReg(regs::kSystimerUnit0ValueLoReg);
    const u64 ticks = (static_cast<u64>(hi) << 32) | lo;
    return static_cast<u32>(ticks / regs::kSystimerTicksPerMs) + m_sleepOffsetMs;
#else
    return 0;
#endif
}

u32 HardwareBringup::ResetReasonCpu0() const noexcept
{
#if defined(__XTENSA__)
    return rtc_get_reset_reason(0);
#else
    return 0;
#endif
}

u32 HardwareBringup::CpuFrequencyMhz() const noexcept
{
#if defined(__XTENSA__)
    return ets_get_cpu_frequency();
#else
    return 0;
#endif
}

void HardwareBringup::Reboot() noexcept
{
#if defined(__XTENSA__)
    FlushUsbSerial();
    uart_tx_wait_idle(0);
    DelayUs(2000);
    // Restore internal FSLS PHY mux to USB-Serial/JTAG before SW reset so /dev/ttyACM0 returns.
    regs::ClearBits(regs::kRtcCntlUsbConfReg,
                    regs::kRtcCntlSwHwUsbPhySel | regs::kRtcCntlSwUsbPhySel);
    regs::ClearBits(regs::kUsbSerialJtagConf0Reg, regs::kUsbSerialJtagPhySel);
    software_reset();
    regs::SetBits(regs::kRtcCntlOptions0Reg, regs::kRtcCntlSwSysRst);
    for (;;)
    {
    }
#endif
}

void HardwareBringup::PowerOff() noexcept
{
    DisableActiveWatchdog();
    LogLine("Board power rail disabled. Halted.");
    FlushUsbSerial();
    WriteGpio(regs::kPinDisplayBacklight, false);
    WriteGpio(regs::kPinPowerOn, false);

#if defined(__XTENSA__)
    for (;;)
    {
        __asm__ volatile("waiti 0");
    }
#endif
}

} // namespace gbx::bootloader::esp32s3
