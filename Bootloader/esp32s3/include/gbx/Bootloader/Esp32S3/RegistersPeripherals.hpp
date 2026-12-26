/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   RegistersPeripherals.hpp
 *
 * Verified bare-metal peripheral register maps for SPI2/GDMA, I2C0, eFuse,
 * USB-Serial/JTAG, USB-Wrap, USB-OTG DWC2, EXTMEM, and fixed boot pin mappings.
 * Pure constexpr definitions with zero FreeRTOS / ESP-IDF runtime dependencies.
 */

#pragma once

#include "gbx/Bootloader/BootTypes.hpp"
#include "gbx/Bootloader/Esp32S3/RegistersBase.hpp"

namespace gbx::bootloader::esp32s3::regs
{

// SPI2 (GP-SPI2 / FSPI)
inline constexpr u32 kSpi2CmdReg = kSpi2Base + 0x00;
inline constexpr u32 kSpi2CtrlReg = kSpi2Base + 0x08;
inline constexpr u32 kSpi2ClockReg = kSpi2Base + 0x0C;
inline constexpr u32 kSpi2UserReg = kSpi2Base + 0x10;
inline constexpr u32 kSpi2User1Reg = kSpi2Base + 0x14;
inline constexpr u32 kSpi2MsDlenReg = kSpi2Base + 0x1C;
inline constexpr u32 kSpi2MiscReg = kSpi2Base + 0x20;
inline constexpr u32 kSpi2DmaConfReg = kSpi2Base + 0x30;
inline constexpr u32 kSpi2DmaIntClrReg = kSpi2Base + 0x38;
inline constexpr u32 kSpi2DmaIntRawReg = kSpi2Base + 0x3C;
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
inline constexpr u32 kSpiDmaTxEna = 1u << 28;
inline constexpr u32 kSpiDmaAfifoRst = 1u << 31;
inline constexpr u32 kSpiBufAfifoRst = 1u << 30;
inline constexpr u32 kSpiDmaOutfifoEmpty = 1u << 0;
inline constexpr u32 kSpiDmaInfifoFullErrInt = 1u << 0;
inline constexpr u32 kSpiDmaOutfifoEmptyErrInt = 1u << 1;
inline constexpr u32 kSpiTransDoneInt = 1u << 12;
inline constexpr u32 kSpiClkGateEn = 1u << 0;
inline constexpr u32 kSpiClkGateMstActive = 1u << 1;
inline constexpr u32 kSpiClkGateMstSelPll80M = 1u << 2;

// --- GDMA (General DMA TX Channel 0 -> SPI2) ---
inline constexpr u32 kGdmaBase = 0x6003F000u;
inline constexpr u32 kSystemDmaClkEn = 1u << 6;
inline constexpr u32 kSystemDmaRst = 1u << 6;
inline constexpr u32 kGdmaOutConf0Ch0Reg = kGdmaBase + 0x60u;
inline constexpr u32 kGdmaOutIntRawCh0Reg = kGdmaBase + 0x68u;
inline constexpr u32 kGdmaOutIntClrCh0Reg = kGdmaBase + 0x74u;
inline constexpr u32 kGdmaOutFifoStatusCh0Reg = kGdmaBase + 0x78u;
inline constexpr u32 kGdmaOutLinkCh0Reg = kGdmaBase + 0x80u;
inline constexpr u32 kGdmaOutPeriSelCh0Reg = kGdmaBase + 0xA8u;
inline constexpr u32 kGdmaMiscConfReg = kGdmaBase + 0x3C8u;

inline constexpr u32 kGdmaOutRst = 1u << 0;
inline constexpr u32 kGdmaOutEofMode = 1u << 3;
inline constexpr u32 kGdmaOutDscrBurstEn = 1u << 4;
inline constexpr u32 kGdmaOutDataBurstEn = 1u << 5;
inline constexpr u32 kGdmaOutDoneInt = 1u << 0;
inline constexpr u32 kGdmaOutEofInt = 1u << 1;
inline constexpr u32 kGdmaOutDscrErrInt = 1u << 2;
inline constexpr u32 kGdmaOutTotalEofInt = 1u << 3;
inline constexpr u32 kGdmaOutFifoOvfInt = 1u << 6;
inline constexpr u32 kGdmaOutFifoUdfInt = 1u << 7;
inline constexpr u32 kGdmaOutFifoEmptyL1 = 1u << 1;
inline constexpr u32 kGdmaOutFifoEmptyL2 = 1u << 3;
inline constexpr u32 kGdmaOutFifoEmptyL3 = 1u << 5;
inline constexpr u32 kGdmaOutLinkAddrMask = 0xFFFFFu;
inline constexpr u32 kGdmaOutLinkStop = 1u << 20;
inline constexpr u32 kGdmaOutLinkStart = 1u << 21;
inline constexpr u32 kGdmaOutLinkPark = 1u << 23;
inline constexpr u32 kGdmaPeriSelSpi2 = 0u;
inline constexpr u32 kGdmaClkEn = 1u << 4;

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
