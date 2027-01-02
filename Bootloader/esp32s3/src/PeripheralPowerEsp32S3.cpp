/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   PeripheralPowerEsp32S3.cpp
 *
 * Implements GNSS UART1 UBX backup transitions, GT911 I2C sleep/wake, and
 * LoRa SPI2 power-mode commands with RAII SPI2 register save/restore so the
 * shared display/SD/radio bus stays coherent. Zero heap allocation.
 */

#include "gbx/Bootloader/Esp32S3/PeripheralPowerEsp32S3.hpp"

#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/Registers.hpp"

namespace gbx::bootloader::esp32s3
{
namespace
{

// Verified ESP32-S3 TRM UART1 registers (GPIO 43 TX @ 9600 8N1 from 40 MHz XTAL).
constexpr u32 kUart1Base = 0x60010000u;
constexpr u32 kSystemUart1ClkEn = 1u << 5;
constexpr u32 kSystemUart1Rst = 1u << 5;
constexpr u32 kSigUart1TxdOut = 15u;
// 40 MHz XTAL / (SCLK_DIV_NUM+1 = 2) = 20 MHz -> 20,000,000 / 9600 = 2083 + 5/16.
constexpr u32 kUart1ClkConfXtalDiv2 =
    (1u << 12) | (3u << 20) | (1u << 22) | (1u << 24) | (1u << 25);
constexpr u32 kUart1ClkDiv9600 = 2083u | (5u << 20);
constexpr u32 kUart1Conf08N1 = (3u << 2) | (1u << 4) | (1u << 28);
constexpr u32 kUart1Conf0TxFifoRst = 1u << 18;
constexpr u32 kUart1FsmTxMask = 0xFu << 4;
constexpr u32 kUart1IdRegUpdate = 1u << 31;

constexpr u8 kPinGnssTx = 43u;
constexpr u8 kPinLoraBusy = 13u;
constexpr u8 kPinTouchIrq = 16u;
constexpr u8 kGt911I2cAddr = 0x5Du;

constexpr u32 kI2cTimeoutSpins = 4000u;
constexpr u32 kLoraBusyTimeoutSpins = 8000u;
constexpr u32 kSpi2TimeoutSpins = 200000u;
constexpr u32 kSpi2Clock4Mhz = (9u << regs::kSpiClkCntNShift) | (4u << regs::kSpiClkCntHShift) |
                               (9u << regs::kSpiClkCntLShift);

bool WaitSpi2FlagClear(u32 mask) noexcept
{
    for (u32 spins = kSpi2TimeoutSpins; spins > 0 && (regs::ReadReg(regs::kSpi2CmdReg) & mask) != 0;
         --spins)
    {
    }
    return !(regs::ReadReg(regs::kSpi2CmdReg) & mask);
}

bool SyncSpi2Config() noexcept
{
    regs::WriteReg(regs::kSpi2CmdReg, regs::kSpiCmdUpdate);
    return WaitSpi2FlagClear(regs::kSpiCmdUpdate);
}

struct Spi2LoraGuard
{
    bool spi2WasEnabled{false};
    u32 savedClkGate{0u};
    u32 savedDmaConf{0u};
    u32 savedClock{0u};
    bool ready{};
    u32 savedUser{0u};

    Spi2LoraGuard() noexcept
    {
        spi2WasEnabled =
            (regs::ReadReg(regs::kSystemPeripClkEn0Reg) & regs::kSystemSpi2ClkEn) != 0u;
        regs::SetBits(regs::kSystemPeripClkEn0Reg, regs::kSystemSpi2ClkEn);
        savedClkGate = regs::ReadReg(regs::kSpi2ClkGateReg);
        savedDmaConf = regs::ReadReg(regs::kSpi2DmaConfReg);
        savedClock = regs::ReadReg(regs::kSpi2ClockReg);
        savedUser = regs::ReadReg(regs::kSpi2UserReg);
        regs::WriteReg(regs::kSpi2ClkGateReg, regs::kSpiClkGateEn | regs::kSpiClkGateMstActive);
        regs::WriteReg(regs::kSpi2DmaConfReg, regs::kSpiDmaAfifoRst | regs::kSpiBufAfifoRst);
        regs::WriteReg(regs::kSpi2DmaConfReg, 0u);
        regs::WriteReg(regs::kSpi2ClockReg, kSpi2Clock4Mhz);
        regs::WriteReg(regs::kSpi2CtrlReg, 0u);
        regs::WriteReg(regs::kSpi2UserReg, regs::kSpiUserUsrMosi);
        regs::WriteReg(regs::kSpi2MiscReg, regs::kSpiMiscAllCsDis);
        ready = SyncSpi2Config();
    }

    ~Spi2LoraGuard() noexcept
    {
        regs::WriteReg(regs::kSpi2DmaConfReg, regs::kSpiBufAfifoRst);
        (void)regs::ReadReg(regs::kSpi2DmaConfReg);
        regs::WriteReg(regs::kSpi2DmaConfReg, savedDmaConf);
        (void)regs::ReadReg(regs::kSpi2DmaConfReg);
        regs::WriteReg(regs::kSpi2ClkGateReg, savedClkGate);
        regs::WriteReg(regs::kSpi2ClockReg, savedClock);
        regs::WriteReg(regs::kSpi2UserReg, savedUser);
        SyncSpi2Config();
        if (!spi2WasEnabled)
        {
            regs::ClearBits(regs::kSystemPeripClkEn0Reg, regs::kSystemSpi2ClkEn);
        }
    }
};

} // namespace

bool PeripheralPowerEsp32S3::InitUart1GnssTx() noexcept
{
    HardwareBringup& hw = HardwareBringup::Instance();
    regs::SetBits(regs::kSystemPeripClkEn0Reg, kSystemUart1ClkEn);
    regs::SetBits(regs::kSystemPeripRstEn0Reg, kSystemUart1Rst);
    regs::ClearBits(regs::kSystemPeripRstEn0Reg, kSystemUart1Rst);
    hw.ConfigureGpioOutput(kPinGnssTx, true);
    regs::WriteReg(regs::GpioFuncOutSelReg(kPinGnssTx), kSigUart1TxdOut);

    regs::WriteReg(kUart1Base + 0x78u, kUart1ClkConfXtalDiv2);
    regs::WriteReg(kUart1Base + 0x14u, kUart1ClkDiv9600);
    regs::WriteReg(kUart1Base + 0x20u, kUart1Conf08N1 | kUart1Conf0TxFifoRst);
    regs::WriteReg(kUart1Base + 0x20u, kUart1Conf08N1);
    regs::WriteReg(kUart1Base + 0x10u, 0xFFFFFFFFu);
#if defined(__XTENSA__)
    regs::SetBits(kUart1Base + 0x80u, kUart1IdRegUpdate);
    for (u32 spins = 4000; spins; --spins)
        if (!(regs::ReadReg(kUart1Base + 0x80u) & kUart1IdRegUpdate))
            return true;
    return false;
#else
    return true;
#endif
}

bool PeripheralPowerEsp32S3::WriteUart1Bytes(const u8* data, usize len) noexcept
{
#if defined(__XTENSA__)
    for (usize i = 0; i < len; ++i)
    {
        u32 spins = 4000u;
        while (((regs::ReadReg(kUart1Base + 0x1Cu) & regs::kUartTxFifoCntMask) >>
                regs::kUartTxFifoCntShift) >= 120u)
        {
            if (--spins == 0)
            {
                return false;
            }
        }
        regs::WriteReg(kUart1Base, data[i]);
    }
#else
    (void)data;
    (void)len;
#endif
    return true;
}

bool PeripheralPowerEsp32S3::WaitUart1TxIdle() noexcept
{
#if defined(__XTENSA__)
    for (u32 poll = 0; poll < 2500; ++poll)
    {
        if (!(regs::ReadReg(kUart1Base + 0x1Cu) & regs::kUartTxFifoCntMask) &&
            !(regs::ReadReg(kUart1Base + 0x6Cu) & kUart1FsmTxMask))
            return true;
        HardwareBringup::Instance().DelayUs(10);
    }
    return false;
#else
    return true;
#endif
}

bool PeripheralPowerEsp32S3::SetGpsBackupMode(bool backup) noexcept
{
    constexpr auto cmd = BuildUbxRxmPmreqBackup();
    const u8 wake = 0xff;
    if (!InitUart1GnssTx() ||
        !WriteUart1Bytes(backup ? cmd.data() : &wake, backup ? cmd.size() : 1) ||
        !WaitUart1TxIdle())
        return false;
    if (backup)
        regs::ClearBits(regs::kSystemPeripClkEn0Reg, kSystemUart1ClkEn);
    m_gpsInBackup = backup;
    return true;
}

void PeripheralPowerEsp32S3::SetTouchSleep(bool sleep) noexcept
{
    HardwareBringup& hw = HardwareBringup::Instance();
    if (!sleep)
    {
        hw.ConfigureGpioOutput(kPinTouchIrq, true);
        hw.DelayUs(5000u);
        hw.ConfigureGpioInputPullup(kPinTouchIrq);
        hw.DelayUs(5000u);
        m_touchSleeping = false;
        return;
    }

#if defined(__XTENSA__)
    const bool i2cWasEnabled =
        (regs::ReadReg(regs::kSystemPeripClkEn0Reg) & regs::kSystemI2cExt0ClkEn) != 0u;
    regs::SetBits(regs::kSystemPeripClkEn0Reg, regs::kSystemI2cExt0ClkEn);

    if ((regs::ReadReg(regs::kI2c0SrReg) & regs::kI2cSrBusBusy) == 0u)
    {
        regs::SetBits(regs::kI2c0FifoConfReg, regs::kI2cFifoConfTxRst | regs::kI2cFifoConfRxRst);
        regs::ClearBits(regs::kI2c0FifoConfReg, regs::kI2cFifoConfTxRst | regs::kI2cFifoConfRxRst);
        regs::WriteReg(regs::kI2c0IntClrReg, 0xFFFFFFFFu);

        const std::array<u8, 3> cmd = BuildGt911SleepCommand();
        regs::WriteReg(regs::kI2c0DataReg, static_cast<u32>(kGt911I2cAddr) << 1);
        for (u8 byte : cmd)
        {
            regs::WriteReg(regs::kI2c0DataReg, byte);
        }
        regs::WriteReg(regs::kI2c0Comd0Reg + 0u,
                       regs::I2cMakeCmd(regs::kI2cCmdRestart, 0u, false, false, false));
        regs::WriteReg(regs::kI2c0Comd0Reg + 4u,
                       regs::I2cMakeCmd(regs::kI2cCmdWrite, 4u, true, false, false));
        regs::WriteReg(regs::kI2c0Comd0Reg + 8u,
                       regs::I2cMakeCmd(regs::kI2cCmdStop, 0u, false, false, false));
        regs::SetBits(regs::kI2c0CtrReg, regs::kI2cCtrConfUpgate);
        regs::SetBits(regs::kI2c0CtrReg, regs::kI2cCtrTransStart);

        constexpr u32 kDoneMask = regs::kI2cIntTransCompleteRaw | regs::kI2cIntNackRaw |
                                  regs::kI2cIntTimeOutRaw | regs::kI2cIntArbLostRaw;
        for (u32 spins = kI2cTimeoutSpins;
             spins > 0 && (regs::ReadReg(regs::kI2c0IntRawReg) & kDoneMask) == 0u; --spins)
        {
        }
        regs::WriteReg(regs::kI2c0IntClrReg, 0xFFFFFFFFu);
    }
    if (!i2cWasEnabled)
    {
        regs::ClearBits(regs::kSystemPeripClkEn0Reg, regs::kSystemI2cExt0ClkEn);
    }
#endif
    m_touchSleeping = true;
}

bool PeripheralPowerEsp32S3::WaitLoraBusy() noexcept
{
#if defined(__XTENSA__)
    const HardwareBringup& hw = HardwareBringup::Instance();
    for (u32 spins = kLoraBusyTimeoutSpins; spins; --spins)
        if (!hw.ReadGpio(kPinLoraBusy))
            return true;
    return false;
#else
    return true;
#endif
}

bool PeripheralPowerEsp32S3::SendLoraSpiCommand(const u8* data, usize len) noexcept
{
    if (data == nullptr || len == 0 || len > 16u || !WaitLoraBusy())
    {
        return false;
    }

    HardwareBringup& hw = HardwareBringup::Instance();
    const usize words = (len + 3u) / 4u;
    for (usize w = 0; w < words; ++w)
    {
        u32 word = 0;
        for (usize b = 0; b < 4u; ++b)
        {
            const usize idx = (w * 4u) + b;
            if (idx < len)
            {
                word |= static_cast<u32>(data[idx]) << (b * 8u);
            }
        }
        regs::WriteReg(regs::kSpi2W0Reg + static_cast<u32>(w * 4u), word);
    }

    regs::WriteReg(regs::kSpi2MsDlenReg, static_cast<u32>((len * 8u) - 1u));
    if (!SyncSpi2Config())
        return false;
    hw.WriteGpio(regs::kPinLoraCs, false);
    regs::WriteReg(regs::kSpi2CmdReg, regs::kSpiCmdUsr);
    const bool ok = WaitSpi2FlagClear(regs::kSpiCmdUsr);
    hw.WriteGpio(regs::kPinLoraCs, true);
    return ok;
}

bool PeripheralPowerEsp32S3::ConfigureLoraPowerMode(LoraHardwarePowerMode mode) noexcept
{
    HardwareBringup& hw = HardwareBringup::Instance();
    hw.ConfigureGpioOutput(regs::kPinDisplayCs, true);
    hw.ConfigureGpioOutput(regs::kPinMicroSdCs, true);
    hw.ConfigureGpioOutput(regs::kPinLoraCs, true);
    hw.ConfigureGpioInputPullup(kPinLoraBusy);

    const Spi2LoraGuard spiGuard{};

    if (m_loraMode == LoraHardwarePowerMode::ColdSleep ||
        m_loraMode == LoraHardwarePowerMode::WarmSleep)
    {
        hw.WriteGpio(regs::kPinLoraCs, false);
        hw.DelayUs(100u);
        hw.WriteGpio(regs::kPinLoraCs, true);
    }
    if (!spiGuard.ready || !WaitLoraBusy())
        return false;
    const u8 dcDcCmd[2] = {0x96u, 0x01u};
    if (!SendLoraSpiCommand(dcDcCmd, sizeof(dcDcCmd)))
        return false;
    const u8 rxGain = (mode == LoraHardwarePowerMode::BoostedRx) ? 0x96u : 0x94u;
    const u8 gainCmd[4] = {0x0Du, 0x08u, 0xACu, rxGain};
    if (!SendLoraSpiCommand(gainCmd, sizeof(gainCmd)))
        return false;

    if (mode == LoraHardwarePowerMode::ColdSleep || mode == LoraHardwarePowerMode::WarmSleep)
    {
        const u8 sleepCfg = (mode == LoraHardwarePowerMode::WarmSleep) ? 0x04u : 0x00u;
        const u8 sleepCmd[2] = {0x84u, sleepCfg};
        if (!SendLoraSpiCommand(sleepCmd, sizeof(sleepCmd)))
            return false;
        hw.DelayUs(500u);
    }
    else if (mode == LoraHardwarePowerMode::RxDutyCycle)
    {
        // rxPeriod = 1024 steps (16 ms), sleepPeriod = 30720 steps (480 ms).
        const u8 dutyCmd[7] = {0x94u, 0x00u, 0x04u, 0x00u, 0x00u, 0x78u, 0x00u};
        if (!SendLoraSpiCommand(dutyCmd, sizeof(dutyCmd)))
            return false;
        if (!WaitLoraBusy())
            return false;
    }
    else
    {
        const u8 rxCmd[4] = {0x82u, 0xFFu, 0xFFu, 0xFFu};
        if (!SendLoraSpiCommand(rxCmd, sizeof(rxCmd)))
            return false;
        if (!WaitLoraBusy())
            return false;
    }

    m_loraMode = mode;
    return true;
}

} // namespace gbx::bootloader::esp32s3
