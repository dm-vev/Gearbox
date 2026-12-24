#pragma once

#include <cstdint>

#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader::esp32s3::regs
{

// Verified bare-metal register offsets for ESP32-S3 (QFN56, rev v0.2).
// Zero FreeRTOS / ESP-IDF OS runtime dependencies.

// --- Base addresses ---
inline constexpr u32 kUart0Base = 0x60000000;
inline constexpr u32 kGpioBase = 0x60004000;
inline constexpr u32 kEfuseBase = 0x60007000;
inline constexpr u32 kRtcCntlBase = 0x60008000;
inline constexpr u32 kIoMuxBase = 0x60009000;
inline constexpr u32 kI2c0Base = 0x60013000;
inline constexpr u32 kTimg0Base = 0x6001F000;
inline constexpr u32 kTimg1Base = 0x60020000;
inline constexpr u32 kSystimerBase = 0x60023000;
inline constexpr u32 kSpi2Base = 0x60024000;
inline constexpr u32 kUsbSerialJtagBase = 0x60038000;
inline constexpr u32 kUsbWrapBase = 0x60039000;
inline constexpr u32 kUsbOtgBase = 0x60080000;
inline constexpr u32 kSystemBase = 0x600C0000;

// --- MMIO helpers ---
[[nodiscard]] inline u32 ReadReg(u32 addr) noexcept
{
#if defined(__XTENSA__)
    return *reinterpret_cast<volatile u32*>(static_cast<uintptr_t>(addr));
#else
    (void)addr;
    return 0;
#endif
}

inline void WriteReg(u32 addr, u32 value) noexcept
{
#if defined(__XTENSA__)
    *reinterpret_cast<volatile u32*>(static_cast<uintptr_t>(addr)) = value;
#else
    (void)addr;
    (void)value;
#endif
}

inline void SetBits(u32 addr, u32 mask) noexcept
{
    WriteReg(addr, ReadReg(addr) | mask);
}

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

// --- SPI2 (GP-SPI2 / FSPI) ---
inline constexpr u32 kSpi2CmdReg = kSpi2Base + 0x00;
inline constexpr u32 kSpi2CtrlReg = kSpi2Base + 0x08;
inline constexpr u32 kSpi2ClockReg = kSpi2Base + 0x0C;
inline constexpr u32 kSpi2UserReg = kSpi2Base + 0x10;
inline constexpr u32 kSpi2User1Reg = kSpi2Base + 0x14;
inline constexpr u32 kSpi2MsDlenReg = kSpi2Base + 0x1C;
inline constexpr u32 kSpi2MiscReg = kSpi2Base + 0x20;
inline constexpr u32 kSpi2DmaConfReg = kSpi2Base + 0x30;
inline constexpr u32 kSpi2W0Reg = kSpi2Base + 0x98;
inline constexpr u32 kSpi2ClkGateReg = kSpi2Base + 0xE8;

inline constexpr u32 kSpiCmdUpdate = 1u << 23;
inline constexpr u32 kSpiCmdUsr = 1u << 24;
inline constexpr u32 kSpiClockEquSysclk = 1u << 31;
inline constexpr u32 kSpiClkDivPreShift = 18;
inline constexpr u32 kSpiClkCntNShift = 12;
inline constexpr u32 kSpiClkCntHShift = 6;
inline constexpr u32 kSpiClkCntLShift = 0;
inline constexpr u32 kSpiUserUsrMosi = 1u << 27;
inline constexpr u32 kSpiUserUsrMiso = 1u << 28;
inline constexpr u32 kSpiUserDoutDin = 1u << 0;
inline constexpr u32 kSpiUserCkOutEdge = 1u << 9;
inline constexpr u32 kSpiMiscCkIdleEdge = 1u << 29;
inline constexpr u32 kSpiMiscAllCsDis = 0x3F;
inline constexpr u32 kSpiDmaAfifoRst = 1u << 31;
inline constexpr u32 kSpiBufAfifoRst = 1u << 30;
inline constexpr u32 kSpiClkGateEn = 1u << 0;
inline constexpr u32 kSpiClkGateMstActive = 1u << 1;
inline constexpr u32 kSpiClkGateMstSelPll80M = 1u << 2;

// --- I2C0 ---
inline constexpr u32 kI2c0SclLowPeriodReg = kI2c0Base + 0x00;
inline constexpr u32 kI2c0CtrReg = kI2c0Base + 0x04;
inline constexpr u32 kI2c0SrReg = kI2c0Base + 0x08;
inline constexpr u32 kI2c0ToReg = kI2c0Base + 0x0C;
inline constexpr u32 kI2c0FifoStReg = kI2c0Base + 0x14;
inline constexpr u32 kI2c0FifoConfReg = kI2c0Base + 0x18;
inline constexpr u32 kI2c0DataReg = kI2c0Base + 0x1C;
inline constexpr u32 kI2c0IntRawReg = kI2c0Base + 0x20;
inline constexpr u32 kI2c0IntClrReg = kI2c0Base + 0x24;
inline constexpr u32 kI2c0SdaHoldReg = kI2c0Base + 0x30;
inline constexpr u32 kI2c0SdaSampleReg = kI2c0Base + 0x34;
inline constexpr u32 kI2c0SclHighPeriodReg = kI2c0Base + 0x38;
inline constexpr u32 kI2c0SclStartHoldReg = kI2c0Base + 0x40;
inline constexpr u32 kI2c0SclRstartSetupReg = kI2c0Base + 0x44;
inline constexpr u32 kI2c0SclStopHoldReg = kI2c0Base + 0x48;
inline constexpr u32 kI2c0SclStopSetupReg = kI2c0Base + 0x4C;
inline constexpr u32 kI2c0FilterCfgReg = kI2c0Base + 0x50;
inline constexpr u32 kI2c0ClkConfReg = kI2c0Base + 0x54;
inline constexpr u32 kI2c0Comd0Reg = kI2c0Base + 0x58;

inline constexpr u32 kI2cCtrSdaForceOut = 1u << 0;
inline constexpr u32 kI2cCtrSclForceOut = 1u << 1;
inline constexpr u32 kI2cCtrMsMode = 1u << 4;
inline constexpr u32 kI2cCtrTransStart = 1u << 5;
inline constexpr u32 kI2cCtrClkEn = 1u << 8;
inline constexpr u32 kI2cCtrConfUpgate = 1u << 11;

inline constexpr u32 kI2cSrBusBusy = 1u << 4;
inline constexpr u32 kI2cSrRxFifoCntShift = 8;
inline constexpr u32 kI2cSrRxFifoCntMask = 0x3Fu << kI2cSrRxFifoCntShift;
inline constexpr u32 kI2cSrTxFifoCntShift = 18;
inline constexpr u32 kI2cSrTxFifoCntMask = 0x3Fu << kI2cSrTxFifoCntShift;

inline constexpr u32 kI2cToTimeOutEn = 1u << 5;
inline constexpr u32 kI2cFifoConfNonfifoEn = 1u << 10;
inline constexpr u32 kI2cFifoConfRxRst = 1u << 12;
inline constexpr u32 kI2cFifoConfTxRst = 1u << 13;

inline constexpr u32 kI2cIntEndDetectRaw = 1u << 3;
inline constexpr u32 kI2cIntArbLostRaw = 1u << 5;
inline constexpr u32 kI2cIntTransCompleteRaw = 1u << 7;
inline constexpr u32 kI2cIntTimeOutRaw = 1u << 8;
inline constexpr u32 kI2cIntNackRaw = 1u << 10;

inline constexpr u32 kI2cFilterSclEn = 1u << 8;
inline constexpr u32 kI2cFilterSdaEn = 1u << 9;
inline constexpr u32 kI2cClkConfSclkActive = 1u << 21;

// Verified ESP32-S3 I2C command opcodes (hal/i2c_ll.h)
inline constexpr u32 kI2cCmdWrite = 1;
inline constexpr u32 kI2cCmdStop = 2;
inline constexpr u32 kI2cCmdRead = 3;
inline constexpr u32 kI2cCmdEnd = 4;
inline constexpr u32 kI2cCmdRestart = 6;

[[nodiscard]] constexpr u32 I2cMakeCmd(u32 opCode, u8 byteNum, bool ackCheckEn, bool ackExp,
                                       bool ackVal) noexcept
{
    return (static_cast<u32>(byteNum) & 0xFF) | (ackCheckEn ? (1u << 8) : 0) |
           (ackExp ? (1u << 9) : 0) | (ackVal ? (1u << 10) : 0) | ((opCode & 0x7) << 11);
}

// --- eFuse ---
inline constexpr u32 kEfuseRdRepeatData0Reg = kEfuseBase + 0x30;
inline constexpr u32 kEfuseRdRepeatData1Reg = kEfuseBase + 0x34;
inline constexpr u32 kEfuseRdRepeatData2Reg = kEfuseBase + 0x38;
inline constexpr u32 kEfuseRdRepeatData3Reg = kEfuseBase + 0x3C;
inline constexpr u32 kEfuseRdRepeatData4Reg = kEfuseBase + 0x40;
inline constexpr u32 kEfuseRdMacSpiSys0Reg = kEfuseBase + 0x44;
inline constexpr u32 kEfuseRdMacSpiSys1Reg = kEfuseBase + 0x48;

inline constexpr u32 kEfuseSpiBootCryptCntShift = 18;
inline constexpr u32 kEfuseSpiBootCryptCntMask = 0x7;
inline constexpr u32 kEfuseKeyPurpose0Shift = 24;
inline constexpr u32 kEfuseKeyPurpose1Shift = 28;
inline constexpr u32 kEfuseKeyPurpose2Shift = 0;
inline constexpr u32 kEfuseKeyPurpose3Shift = 4;
inline constexpr u32 kEfuseKeyPurpose4Shift = 8;
inline constexpr u32 kEfuseKeyPurpose5Shift = 12;
inline constexpr u32 kEfuseSecureBootEn = 1u << 20;
inline constexpr u32 kEfuseSecureVersionShift = 14;
inline constexpr u32 kEfuseSecureVersionMask = 0xFFFF;

// Verified ESP32-S3 eFuse key purpose values (esp_efuse_chip.h)
inline constexpr u32 kEfuseKeyPurposeHmacDownAll = 5;
inline constexpr u32 kEfuseKeyPurposeHmacDownJtag = 6;
inline constexpr u32 kEfuseKeyPurposeHmacDownDs = 7;
inline constexpr u32 kEfuseKeyPurposeHmacUp = 8;

// --- USB-Serial/JTAG ---
inline constexpr u32 kUsbSerialJtagEp1Reg = kUsbSerialJtagBase + 0x00;
inline constexpr u32 kUsbSerialJtagEp1ConfReg = kUsbSerialJtagBase + 0x04;
inline constexpr u32 kUsbSerialJtagConf0Reg = kUsbSerialJtagBase + 0x18;
inline constexpr u32 kUsbSerialJtagWrDone = 1u << 0;
inline constexpr u32 kUsbSerialJtagInEpDataFree = 1u << 1;
inline constexpr u32 kUsbSerialJtagOutEpDataAvail = 1u << 2;
inline constexpr u32 kUsbSerialJtagPhySel = 1u << 0;
inline constexpr u32 kUsbSerialJtagPadPullOverride = 1u << 8;
inline constexpr u32 kUsbSerialJtagDpPullup = 1u << 9;
inline constexpr u32 kUsbSerialJtagDpPulldown = 1u << 10;
inline constexpr u32 kUsbSerialJtagDmPullup = 1u << 11;
inline constexpr u32 kUsbSerialJtagDmPulldown = 1u << 12;
inline constexpr u32 kUsbSerialJtagUsbPadEnable = 1u << 14;
inline constexpr u32 kUsbSerialJtagBridgeEn = 1u << 16;

// --- USB-Wrap (OTG PHY selection) ---
inline constexpr u32 kUsbWrapOtgConfReg = kUsbWrapBase + 0x00;
inline constexpr u32 kUsbWrapSrpSessendOverride = 1u << 0;
inline constexpr u32 kUsbWrapSrpSessendValue = 1u << 1;
inline constexpr u32 kUsbWrapPhySel = 1u << 2;
inline constexpr u32 kUsbWrapDfifoForcePd = 1u << 3;
inline constexpr u32 kUsbWrapPadPullOverride = 1u << 12;
inline constexpr u32 kUsbWrapDpPullup = 1u << 13;
inline constexpr u32 kUsbWrapDpPulldown = 1u << 14;
inline constexpr u32 kUsbWrapDmPullup = 1u << 15;
inline constexpr u32 kUsbWrapDmPulldown = 1u << 16;
inline constexpr u32 kUsbWrapUsbPadEnable = 1u << 18;
inline constexpr u32 kUsbWrapAhbClkForceOn = 1u << 19;
inline constexpr u32 kUsbWrapPhyClkForceOn = 1u << 20;
inline constexpr u32 kUsbWrapDfifoForcePu = 1u << 22;
inline constexpr u32 kUsbWrapClkEn = 1u << 31;

// --- USB-OTG DWC2 ---
inline constexpr u32 kUsbOtgGahbcfgReg = kUsbOtgBase + 0x008;
inline constexpr u32 kUsbOtgGusbcfgReg = kUsbOtgBase + 0x00C;
inline constexpr u32 kUsbOtgGrstctlReg = kUsbOtgBase + 0x010;
inline constexpr u32 kUsbOtgGintstsReg = kUsbOtgBase + 0x014;
inline constexpr u32 kUsbOtgGintmskReg = kUsbOtgBase + 0x018;
inline constexpr u32 kUsbOtgGrxstspReg = kUsbOtgBase + 0x020;
inline constexpr u32 kUsbOtgGrxfsizReg = kUsbOtgBase + 0x024;
inline constexpr u32 kUsbOtgGnptxfsizReg = kUsbOtgBase + 0x028;
inline constexpr u32 kUsbOtgDieptxf1Reg = kUsbOtgBase + 0x104;
inline constexpr u32 kUsbOtgDcfgReg = kUsbOtgBase + 0x800;
inline constexpr u32 kUsbOtgDctlReg = kUsbOtgBase + 0x804;
inline constexpr u32 kUsbOtgDiepmskReg = kUsbOtgBase + 0x810;
inline constexpr u32 kUsbOtgDoepmskReg = kUsbOtgBase + 0x814;
inline constexpr u32 kUsbOtgDaintReg = kUsbOtgBase + 0x818;
inline constexpr u32 kUsbOtgDaintmskReg = kUsbOtgBase + 0x81C;
inline constexpr u32 kUsbOtgDiepctl0Reg = kUsbOtgBase + 0x900;
inline constexpr u32 kUsbOtgDiepint0Reg = kUsbOtgBase + 0x908;
inline constexpr u32 kUsbOtgDieptsiz0Reg = kUsbOtgBase + 0x910;
inline constexpr u32 kUsbOtgDiepctl1Reg = kUsbOtgBase + 0x920;
inline constexpr u32 kUsbOtgDiepint1Reg = kUsbOtgBase + 0x928;
inline constexpr u32 kUsbOtgDieptsiz1Reg = kUsbOtgBase + 0x930;
inline constexpr u32 kUsbOtgDoepctl0Reg = kUsbOtgBase + 0xB00;
inline constexpr u32 kUsbOtgDoepint0Reg = kUsbOtgBase + 0xB08;
inline constexpr u32 kUsbOtgDoeptsiz0Reg = kUsbOtgBase + 0xB10;
inline constexpr u32 kUsbOtgDoepctl1Reg = kUsbOtgBase + 0xB20;
inline constexpr u32 kUsbOtgDoepint1Reg = kUsbOtgBase + 0xB28;
inline constexpr u32 kUsbOtgDoeptsiz1Reg = kUsbOtgBase + 0xB30;
inline constexpr u32 kUsbOtgPcgcctlReg = kUsbOtgBase + 0xE00;
inline constexpr u32 kUsbOtgFifo0Reg = kUsbOtgBase + 0x1000;
inline constexpr u32 kUsbOtgFifo1Reg = kUsbOtgBase + 0x2000;

inline constexpr u32 kUsbOtgGahbcfgGlblIntrMsk = 1u << 0;
inline constexpr u32 kUsbOtgGusbcfgPhySel = 1u << 6;
inline constexpr u32 kUsbOtgGusbcfgTrdtimShift = 10;
inline constexpr u32 kUsbOtgGusbcfgTrdtimMask = 0xFu << kUsbOtgGusbcfgTrdtimShift;
inline constexpr u32 kUsbOtgGusbcfgForceHstMode = 1u << 29;
inline constexpr u32 kUsbOtgGusbcfgForceDevMode = 1u << 30;

inline constexpr u32 kUsbOtgGrstctlCsftRst = 1u << 0;
inline constexpr u32 kUsbOtgGrstctlRxFflsh = 1u << 4;
inline constexpr u32 kUsbOtgGrstctlTxFflsh = 1u << 5;
inline constexpr u32 kUsbOtgGrstctlTxFnumShift = 6;
inline constexpr u32 kUsbOtgGrstctlAhbIdle = 1u << 31;

inline constexpr u32 kUsbOtgGintRxflvl = 1u << 4;
inline constexpr u32 kUsbOtgGintUsbrst = 1u << 12;
inline constexpr u32 kUsbOtgGintEnumDone = 1u << 13;
inline constexpr u32 kUsbOtgGintIepInt = 1u << 18;
inline constexpr u32 kUsbOtgGintOepInt = 1u << 19;

inline constexpr u32 kUsbOtgDcfgDevSpdFsInt = 3u;
inline constexpr u32 kUsbOtgDcfgDevAddrShift = 4;
inline constexpr u32 kUsbOtgDcfgDevAddrMask = 0x7Fu << kUsbOtgDcfgDevAddrShift;
inline constexpr u32 kUsbOtgDctlSftDiscon = 1u << 1;

inline constexpr u32 kUsbOtgEpIntXferCompl = 1u << 0;
inline constexpr u32 kUsbOtgEpIntSetup = 1u << 3;

inline constexpr u32 kUsbOtgEpCtlUsbActEp = 1u << 15;
inline constexpr u32 kUsbOtgEpCtlEpTypeShift = 18;
inline constexpr u32 kUsbOtgEpCtlStall = 1u << 21;
inline constexpr u32 kUsbOtgEpCtlTxFnumShift = 22;
inline constexpr u32 kUsbOtgEpCtlCnak = 1u << 26;
inline constexpr u32 kUsbOtgEpCtlSnak = 1u << 27;
inline constexpr u32 kUsbOtgEpCtlSetD0Pid = 1u << 28;
inline constexpr u32 kUsbOtgEpCtlEpena = 1u << 31;

// GPIO matrix constant inputs & USB-OTG device signals (gpio_pins.h / gpio_sig_map.h)
inline constexpr u32 kGpioMatrixConstOne = 0x38;
inline constexpr u32 kGpioMatrixConstZero = 0x3C;
inline constexpr u32 kSigUsbOtgIddigIn = 58;
inline constexpr u32 kSigUsbOtgAvalidIn = 59;
inline constexpr u32 kSigUsbSrpBvalidIn = 60;
inline constexpr u32 kSigUsbOtgVbusvalidIn = 61;
inline constexpr u32 kSigUsbSrpSessendIn = 62;

// --- EXTMEM (External Memory Cache & Bus Control) ---
inline constexpr u32 kExtmemBase = 0x600C4000;
inline constexpr u32 kExtmemDcacheCtrl1Reg = kExtmemBase + 0x04;
inline constexpr u32 kExtmemDcacheShutCore0Bus = 1u << 0;
inline constexpr u32 kExtmemDcacheShutCore1Bus = 1u << 1;
inline constexpr u32 kExtmemIcacheCtrl1Reg = kExtmemBase + 0x64;
inline constexpr u32 kExtmemIcacheShutCore0Bus = 1u << 0;
inline constexpr u32 kExtmemIcacheShutCore1Bus = 1u << 1;

// --- LilyGO T-Deck Plus fixed boot pins ---
inline constexpr u8 kPinPowerOn = 10;
inline constexpr u8 kPinSpiSck = 40;
inline constexpr u8 kPinSpiMosi = 41;
inline constexpr u8 kPinSpiMiso = 38;
inline constexpr u8 kPinDisplayCs = 12;
inline constexpr u8 kPinDisplayDc = 11;
inline constexpr u8 kPinDisplayBacklight = 42;
inline constexpr u8 kPinMicroSdCs = 39;
inline constexpr u8 kPinLoraCs = 9;
inline constexpr u8 kPinI2cSda = 18;
inline constexpr u8 kPinI2cScl = 8;
inline constexpr u8 kPinTrackballUp = 3;
inline constexpr u8 kPinTrackballDown = 15;
inline constexpr u8 kPinTrackballLeft = 1;
inline constexpr u8 kPinTrackballRight = 2;
inline constexpr u8 kPinTrackballClick = 0;
inline constexpr u8 kPinUsbDm = 19;
inline constexpr u8 kPinUsbDp = 20;
inline constexpr u8 kKeyboardI2cAddr = 0x55;

} // namespace gbx::bootloader::esp32s3::regs
