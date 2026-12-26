/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   Registers.hpp
 *
 * Verified bare-metal MMIO accessors and core SoC register definitions (UART0,
 * RTC_CNTL, TIMG0/1 WDT, SYSTEM clocks, SYSTIMER, GPIO, IO_MUX). On non-Xtensa
 * hosts MMIO ops compile to safe no-ops for unit testing.
 */

#pragma once

#include <cstdint>

#include "gbx/Bootloader/BootTypes.hpp"
#include "gbx/Bootloader/Esp32S3/RegistersBase.hpp"

namespace gbx::bootloader::esp32s3::regs
{

// Zero FreeRTOS / ESP-IDF OS runtime dependencies.

/// Reads a 32-bit volatile MMIO register (returns 0 on non-Xtensa hosts).
[[nodiscard]] inline u32 ReadReg(u32 addr) noexcept
{
#if defined(__XTENSA__)
    return *reinterpret_cast<volatile u32*>(static_cast<uintptr_t>(addr));
#else
    (void)addr;
    return 0;
#endif
}

/// Writes a 32-bit volatile MMIO register (no-op on non-Xtensa hosts).
inline void WriteReg(u32 addr, u32 value) noexcept
{
#if defined(__XTENSA__)
    *reinterpret_cast<volatile u32*>(static_cast<uintptr_t>(addr)) = value;
#else
    (void)addr;
    (void)value;
#endif
}

/// Read-modify-writes `addr`, setting all bits in `mask`.
inline void SetBits(u32 addr, u32 mask) noexcept
{
    WriteReg(addr, ReadReg(addr) | mask);
}

/// Read-modify-writes `addr`, clearing all bits in `mask`.
inline void ClearBits(u32 addr, u32 mask) noexcept
{
    WriteReg(addr, ReadReg(addr) & ~mask);
}

// --- UART0 ---
inline constexpr u32 kUart0FifoReg = kUart0Base + 0x00;
inline constexpr u32 kUart0StatusReg = kUart0Base + 0x1C;
inline constexpr u32 kUartTxFifoCntShift = 16;
inline constexpr u32 kUartTxFifoCntMask = 0x3FFu << kUartTxFifoCntShift;

// --- RTC_CNTL ---
inline constexpr u32 kRtcCntlOptions0Reg = kRtcCntlBase + 0x00;
inline constexpr u32 kRtcCntlSwSysRst = 1u << 31;
inline constexpr u32 kRtcCntlResetStateReg = kRtcCntlBase + 0x38;
inline constexpr u32 kRtcCntlStore0Reg = kRtcCntlBase + 0x50;
inline constexpr u32 kRtcCntlStore1Reg = kRtcCntlBase + 0x54;
inline constexpr u32 kRtcCntlStore2Reg = kRtcCntlBase + 0x58;
inline constexpr u32 kRtcCntlStore3Reg = kRtcCntlBase + 0x5C;
inline constexpr u32 kRtcCntlWdtConfig0Reg = kRtcCntlBase + 0x98;
inline constexpr u32 kRtcCntlWdtWProtectReg = kRtcCntlBase + 0xB0;
inline constexpr u32 kRtcCntlSwdConfReg = kRtcCntlBase + 0xB4;
inline constexpr u32 kRtcCntlSwdWProtectReg = kRtcCntlBase + 0xB8;
inline constexpr u32 kRtcCntlStore4Reg = kRtcCntlBase + 0xC0;
inline constexpr u32 kRtcCntlStore5Reg = kRtcCntlBase + 0xC4;
inline constexpr u32 kRtcCntlStore6Reg = kRtcCntlBase + 0xC8;
inline constexpr u32 kRtcCntlStore7Reg = kRtcCntlBase + 0xCC;
inline constexpr u32 kRtcCntlUsbConfReg = kRtcCntlBase + 0x120;
inline constexpr u32 kRtcCntlSwUsbPhySel = 1u << 19;
inline constexpr u32 kRtcCntlSwHwUsbPhySel = 1u << 20;
inline constexpr u32 kRtcCntlWdtWKey = 0x50D83AA1;
inline constexpr u32 kRtcCntlSwdWKey = 0x8F1D312A;
inline constexpr u32 kRtcCntlWdtEn = 1u << 31;
inline constexpr u32 kRtcCntlSwdDisable = 1u << 30;
inline constexpr u32 kRtcCntlSwdAutoFeedEn = 1u << 31;

// --- TIMG0 / TIMG1 Watchdogs ---
inline constexpr u32 kTimg0WdtConfig0Reg = kTimg0Base + 0x48;
inline constexpr u32 kTimg0WdtConfig1Reg = kTimg0Base + 0x4C;
inline constexpr u32 kTimg0WdtConfig2Reg = kTimg0Base + 0x50;
inline constexpr u32 kTimg0WdtFeedReg = kTimg0Base + 0x60;
inline constexpr u32 kTimg0WdtWProtectReg = kTimg0Base + 0x64;
inline constexpr u32 kTimg1WdtConfig0Reg = kTimg1Base + 0x48;
inline constexpr u32 kTimg1WdtWProtectReg = kTimg1Base + 0x64;
inline constexpr u32 kTimgWdtWKey = 0x50D83AA1;
inline constexpr u32 kTimgWdtEn = 1u << 31;
inline constexpr u32 kTimgWdtStg0ResetSys = 3u << 29;
inline constexpr u32 kTimgWdtSysResetLenMax = 7u << 15;
inline constexpr u32 kTimgWdtCpuResetLenMax = 7u << 18;
inline constexpr u32 kTimgWdtClkPrescaleShift = 16;
inline constexpr u32 kTimgWdtDefaultPrescaler = 40000u;

// --- SYSTEM clocks & resets ---
inline constexpr u32 kSystemCpuPerConfReg = kSystemBase + 0x10;
inline constexpr u32 kSystemPeripClkEn0Reg = kSystemBase + 0x18;
inline constexpr u32 kSystemPeripClkEn1Reg = kSystemBase + 0x1C;
inline constexpr u32 kSystemPeripRstEn0Reg = kSystemBase + 0x20;
inline constexpr u32 kSystemPeripRstEn1Reg = kSystemBase + 0x24;
inline constexpr u32 kSystemSysclkConfReg = kSystemBase + 0x60;

inline constexpr u32 kSystemSpi2ClkEn = 1u << 6;
inline constexpr u32 kSystemSpi2Rst = 1u << 6;
inline constexpr u32 kSystemI2cExt0ClkEn = 1u << 7;
inline constexpr u32 kSystemI2cExt0Rst = 1u << 7;
inline constexpr u32 kSystemUsbClkEn = 1u << 23;
inline constexpr u32 kSystemUsbRst = 1u << 23;
inline constexpr u32 kSystemSystimerClkEn = 1u << 29;
inline constexpr u32 kSystemSystimerRst = 1u << 29;
inline constexpr u32 kSystemUsbDeviceClkEn = 1u << 10;
inline constexpr u32 kSystemUsbDeviceRst = 1u << 10;
inline constexpr u32 kSystemSocClkSelShift = 10;
inline constexpr u32 kSystemSocClkSelMask = 0x3u << kSystemSocClkSelShift;

// --- SYSTIMER (16 MHz monotonic counter) ---
inline constexpr u32 kSystimerConfReg = kSystimerBase + 0x00;
inline constexpr u32 kSystimerUnit0OpReg = kSystimerBase + 0x04;
inline constexpr u32 kSystimerUnit0ValueHiReg = kSystimerBase + 0x40;
inline constexpr u32 kSystimerUnit0ValueLoReg = kSystimerBase + 0x44;
inline constexpr u32 kSystimerClkEn = 1u << 31;
inline constexpr u32 kSystimerUnit0WorkEn = 1u << 30;
inline constexpr u32 kSystimerUnit0Update = 1u << 30;
inline constexpr u32 kSystimerUnit0ValueValid = 1u << 29;
inline constexpr u32 kSystimerTicksPerMs = 16000;

// --- GPIO ---
inline constexpr u32 kGpioOutReg = kGpioBase + 0x04;
inline constexpr u32 kGpioOutW1tsReg = kGpioBase + 0x08;
inline constexpr u32 kGpioOutW1tcReg = kGpioBase + 0x0C;
inline constexpr u32 kGpioOut1Reg = kGpioBase + 0x10;
inline constexpr u32 kGpioOut1W1tsReg = kGpioBase + 0x14;
inline constexpr u32 kGpioOut1W1tcReg = kGpioBase + 0x18;
inline constexpr u32 kGpioEnableReg = kGpioBase + 0x20;
inline constexpr u32 kGpioEnableW1tsReg = kGpioBase + 0x24;
inline constexpr u32 kGpioEnableW1tcReg = kGpioBase + 0x28;
inline constexpr u32 kGpioEnable1Reg = kGpioBase + 0x2C;
inline constexpr u32 kGpioEnable1W1tsReg = kGpioBase + 0x30;
inline constexpr u32 kGpioEnable1W1tcReg = kGpioBase + 0x34;
inline constexpr u32 kGpioInReg = kGpioBase + 0x3C;
inline constexpr u32 kGpioIn1Reg = kGpioBase + 0x40;
inline constexpr u32 kGpioPin0Reg = kGpioBase + 0x74;
inline constexpr u32 kGpioFunc0InSelCfgReg = kGpioBase + 0x154;
inline constexpr u32 kGpioFunc0OutSelCfgReg = kGpioBase + 0x554;

inline constexpr u32 kGpioPinPadDriverOpenDrain = 1u << 2;
inline constexpr u32 kGpioInSelMatrixEnable = 1u << 7;
inline constexpr u32 kGpioOutSelOenSel = 1u << 10;
inline constexpr u32 kGpioSigOutIdx = 256;

// GPIO matrix peripheral signal indices (verified in gpio_sig_map.h)
inline constexpr u32 kSigI2cExt0Scl = 89;
inline constexpr u32 kSigI2cExt0Sda = 90;
inline constexpr u32 kSigFspiClkOut = 101;
inline constexpr u32 kSigFspiQIn = 102;
inline constexpr u32 kSigFspiDOut = 103;

[[nodiscard]] constexpr u32 GpioPinReg(u8 gpio) noexcept
{
    return kGpioPin0Reg + (static_cast<u32>(gpio) * 4);
}

[[nodiscard]] constexpr u32 GpioFuncInSelReg(u32 signalIdx) noexcept
{
    return kGpioFunc0InSelCfgReg + (signalIdx * 4);
}

[[nodiscard]] constexpr u32 GpioFuncOutSelReg(u8 gpio) noexcept
{
    return kGpioFunc0OutSelCfgReg + (static_cast<u32>(gpio) * 4);
}

// --- IO_MUX (ESP32-S3 offsets are non-linear; verified from io_mux_reg.h) ---
inline constexpr u32 kIoMuxFunPd = 1u << 7;
inline constexpr u32 kIoMuxFunPu = 1u << 8;
inline constexpr u32 kIoMuxFunIe = 1u << 9;
inline constexpr u32 kIoMuxFunDrvShift = 10;
inline constexpr u32 kIoMuxFunDrvMask = 0x3u << kIoMuxFunDrvShift;
inline constexpr u32 kIoMuxMcuSelShift = 12;
inline constexpr u32 kIoMuxFuncGpio = 1;

[[nodiscard]] constexpr u32 IoMuxRegForGpio(u8 gpio) noexcept
{
    switch (gpio)
    {
    case 0:
        return kIoMuxBase + 0x04;
    case 1:
        return kIoMuxBase + 0x08;
    case 2:
        return kIoMuxBase + 0x0C;
    case 3:
        return kIoMuxBase + 0x10;
    case 8:
        return kIoMuxBase + 0x24;
    case 9:
        return kIoMuxBase + 0x28;
    case 10:
        return kIoMuxBase + 0x2C;
    case 11:
        return kIoMuxBase + 0x30;
    case 12:
        return kIoMuxBase + 0x34;
    case 15:
        return kIoMuxBase + 0x40; // PERIPHS_IO_MUX_XTAL_32K_P_U
    case 18:
        return kIoMuxBase + 0x4C; // PERIPHS_IO_MUX_DAC_2_U
    case 19:
        return kIoMuxBase + 0x50; // PERIPHS_IO_MUX_GPIO19_U (USB D-)
    case 20:
        return kIoMuxBase + 0x54; // PERIPHS_IO_MUX_GPIO20_U (USB D+)
    case 38:
        return kIoMuxBase + 0x9C;
    case 39:
        return kIoMuxBase + 0xA0; // MTCK
    case 40:
        return kIoMuxBase + 0xA4; // MTDO
    case 41:
        return kIoMuxBase + 0xA8; // MTDI
    case 42:
        return kIoMuxBase + 0xAC; // MTMS
    default:
        return kIoMuxBase + 0x04 + (static_cast<u32>(gpio) * 4);
    }
}

} // namespace gbx::bootloader::esp32s3::regs

#include "gbx/Bootloader/Esp32S3/RegistersPeripherals.hpp"
