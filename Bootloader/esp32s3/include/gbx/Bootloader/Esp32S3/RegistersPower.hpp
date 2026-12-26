/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   RegistersPower.hpp
 *
 * Verified bare-metal register definitions for LEDC PWM, APB_SARADC/SENS,
 * RTC_IO analog pads, RTC_CNTL sleep/wakeup/pad-hold, SYSTEM clock gating,
 * and UART1 GNSS control. Pure constexpr definitions; zero OS dependencies.
 */

#pragma once

#include "gbx/Bootloader/Esp32S3/Registers.hpp"

namespace gbx::bootloader::esp32s3::regs
{

// Additional peripheral base addresses
inline constexpr u32 kRtcIoBase = 0x60008400U;
inline constexpr u32 kSensBase = 0x60008800U;
inline constexpr u32 kUart1Base = 0x60010000U;
inline constexpr u32 kLedcBase = 0x60019000U;
inline constexpr u32 kApbSaradcBase = 0x60040000U;

// --- LEDC (Low-Speed Timer 0 & Channel 0 for backlight PWM) ---
inline constexpr u32 kLedcLsCh0Conf0Reg = kLedcBase + 0x00U;
inline constexpr u32 kLedcLsCh0HpointReg = kLedcBase + 0x04U;
inline constexpr u32 kLedcLsCh0DutyReg = kLedcBase + 0x08U;
inline constexpr u32 kLedcLsCh0Conf1Reg = kLedcBase + 0x0CU;
inline constexpr u32 kLedcLsTimer0ConfReg = kLedcBase + 0xA0U;
inline constexpr u32 kLedcConfReg = kLedcBase + 0xD0U;
inline constexpr u32 kSigLedcLsSigOut0 = 73U;

inline constexpr u32 kLedcConfApbClkSelMask = 0x3U;
inline constexpr u32 kLedcConfApbClkSelApb = 1U;
inline constexpr u32 kLedcConfApbClkSelXtal = 3U;
inline constexpr u32 kLedcConfClkEn = 1U << 31U;
inline constexpr u32 kLedcTimerDutyResMask = 0xFU;
inline constexpr u32 kLedcTimerClkDivShift = 4U;
inline constexpr u32 kLedcTimerClkDivMask = 0x3FFFFU << kLedcTimerClkDivShift;
inline constexpr u32 kLedcTimerPause = 1U << 22U;
inline constexpr u32 kLedcTimerRst = 1U << 23U;
inline constexpr u32 kLedcTimerTickSel = 1U << 24U;
inline constexpr u32 kLedcTimerParaUp = 1U << 25U;
inline constexpr u32 kLedcChTimerSelMask = 0x3U;
inline constexpr u32 kLedcChSigOutEn = 1U << 2U;
inline constexpr u32 kLedcChParaUp = 1U << 4U;
inline constexpr u32 kLedcChDutyShift = 4U;
inline constexpr u32 kLedcChDutyStart = 1U << 31U;

// --- APB_SARADC & SENS (bare-metal 12-bit ADC1_CH3 on GPIO 4) ---
inline constexpr u32 kApbSaradcCtrlReg = kApbSaradcBase + 0x00U;
inline constexpr u32 kApbSaradcSarClkGated = 1U << 6U;
inline constexpr u32 kApbSaradcXpdSarForceShift = 27U;
inline constexpr u32 kApbSaradcXpdSarForceMask = 0x3U << kApbSaradcXpdSarForceShift;
inline constexpr u32 kApbSaradcXpdSarForceOff = 0x2U << kApbSaradcXpdSarForceShift;
inline constexpr u32 kApbSaradcXpdSarForceOn = 0x3U << kApbSaradcXpdSarForceShift;

inline constexpr u32 kSensSarReader1CtrlReg = kSensBase + 0x00U;
inline constexpr u32 kSensSarMeas1Ctrl2Reg = kSensBase + 0x0CU;
inline constexpr u32 kSensSarMeas1MuxReg = kSensBase + 0x10U;
inline constexpr u32 kSensSarAtten1Reg = kSensBase + 0x14U;
inline constexpr u32 kSensSarPowerXpdSarReg = kSensBase + 0x3CU;
inline constexpr u32 kSensSarSlaveAddr1Reg = kSensBase + 0x40U;
inline constexpr u32 kSensSarPeriClkGateConfReg = kSensBase + 0x104U;

inline constexpr u32 kSensSar1ClkDivMask = 0xFFU;
inline constexpr u32 kSensSar1ClkGated = 1U << 18U;
inline constexpr u32 kSensSar1DataInv = 1U << 28U;
inline constexpr u32 kSensMeas1DataMask = 0xFFFU;
inline constexpr u32 kSensMeas1DoneSar = 1U << 16U;
inline constexpr u32 kSensMeas1StartSar = 1U << 17U;
inline constexpr u32 kSensMeas1StartForce = 1U << 18U;
inline constexpr u32 kSensSar1EnPadShift = 19U;
inline constexpr u32 kSensSar1EnPadMask = 0xFFFU << kSensSar1EnPadShift;
inline constexpr u32 kSensSar1EnPadForce = 1U << 31U;
inline constexpr u32 kSensSar1DigForce = 1U << 31U;
inline constexpr u32 kSensSarAtten11Db = 0x3U;
inline constexpr u32 kSensForceXpdSarShift = 29U;
inline constexpr u32 kSensForceXpdSarMask = 0x3U << kSensForceXpdSarShift;
inline constexpr u32 kSensForceXpdSarOff = 0x2U << kSensForceXpdSarShift;
inline constexpr u32 kSensForceXpdSarOn = 0x3U << kSensForceXpdSarShift;
inline constexpr u32 kSensSarAdcMeasStatusMask = 0xFFU << 22U;
inline constexpr u32 kSensSarAdcClkEn = 1U << 30U;

// --- RTC_IO (analog pad mux for GPIO 4 & EXT0 pad selection) ---
inline constexpr u32 kRtcIoTouchPad4Reg = kRtcIoBase + 0x94U;
inline constexpr u32 kRtcIoExtWakeup0Reg = kRtcIoBase + 0xDCU;
inline constexpr u32 kRtcIoPadFunIe = 1U << 13U;
inline constexpr u32 kRtcIoPadMuxSel = 1U << 19U;
inline constexpr u32 kRtcIoPadRue = 1U << 27U;
inline constexpr u32 kRtcIoPadRde = 1U << 28U;
inline constexpr u32 kRtcIoExtWakeup0SelShift = 27U;
inline constexpr u32 kRtcIoExtWakeup0SelMask = 0x1FU << kRtcIoExtWakeup0SelShift;

// --- RTC_CNTL sleep, timer, pad-hold, and wakeup registers ---
// Verified ESP32-S3 TRM offsets: RESET_STATE=0x38, WAKEUP_STATE=0x3C, INT_ENA=0x40,
// DIG_PWC=0x90, PAD_HOLD(RTC GPIO 0..21)=0xD8, DIG_PAD_HOLD(GPIO 22..48)=0xDC,
// EXT_WAKEUP1=0xE0, EXT_WAKEUP1_STATUS=0xE4, BROWN_OUT=0xE8, SLP_WAKEUP_CAUSE=0x130.
inline constexpr u32 kRtcCntlSlpTimer0Reg = kRtcCntlBase + 0x04U;
inline constexpr u32 kRtcCntlSlpTimer1Reg = kRtcCntlBase + 0x08U;
inline constexpr u32 kRtcCntlTimeUpdateReg = kRtcCntlBase + 0x0CU;
inline constexpr u32 kRtcCntlTimeLow0Reg = kRtcCntlBase + 0x10U;
inline constexpr u32 kRtcCntlTimeHigh0Reg = kRtcCntlBase + 0x14U;
inline constexpr u32 kRtcCntlState0Reg = kRtcCntlBase + 0x18U;
inline constexpr u32 kRtcCntlWakeupStateReg = kRtcCntlBase + 0x3CU;
inline constexpr u32 kRtcCntlIntRawReg = kRtcCntlBase + 0x44U;
inline constexpr u32 kRtcCntlIntClrReg = kRtcCntlBase + 0x4CU;
inline constexpr u32 kRtcCntlExtWakeupConfReg = kRtcCntlBase + 0x64U;
inline constexpr u32 kRtcCntlSlpRejectConfReg = kRtcCntlBase + 0x68U;
inline constexpr u32 kRtcCntlDigPwcReg = kRtcCntlBase + 0x90U;
inline constexpr u32 kRtcCntlPadHoldReg = kRtcCntlBase + 0xD8U;
inline constexpr u32 kRtcCntlDigPadHoldReg = kRtcCntlBase + 0xDCU;
inline constexpr u32 kRtcCntlExtWakeup1Reg = kRtcCntlBase + 0xE0U;
inline constexpr u32 kRtcCntlExtWakeup1StatusReg = kRtcCntlBase + 0xE4U;
inline constexpr u32 kRtcCntlBrownOutReg = kRtcCntlBase + 0xE8U;
inline constexpr u32 kRtcCntlSlpWakeupCauseReg = kRtcCntlBase + 0x130U;

inline constexpr u32 kRtcCntlSlpValHiMask = 0xFFFFU;
inline constexpr u32 kRtcCntlMainTimerAlarmEn = 1U << 16U;
inline constexpr u32 kRtcCntlTimeUpdate = 1U << 31U;
inline constexpr u32 kRtcCntlTimeHighMask = 0xFFFFU;
inline constexpr u32 kRtcCntlSlpReject = 1U << 30U;
inline constexpr u32 kRtcCntlSleepEn = 1U << 31U;
inline constexpr u32 kRtcCntlWakeupEnaShift = 15U;
inline constexpr u32 kRtcCntlWakeupEnaMask = 0x1FFFFU << kRtcCntlWakeupEnaShift;
inline constexpr u32 kRtcCntlWakeupCauseMask = 0x1FFFFU;
inline constexpr u32 kRtcCntlSlpWakeupIntRaw = 1U << 0U;
inline constexpr u32 kRtcCntlSlpRejectIntRaw = 1U << 1U;
inline constexpr u32 kRtcCntlSlpWakeupIntClr = 1U << 0U;
inline constexpr u32 kRtcCntlSlpRejectIntClr = 1U << 1U;
inline constexpr u32 kRtcCntlGpioWakeupFilter = 1U << 29U;
inline constexpr u32 kRtcCntlExtWakeup0Lv = 1U << 30U;
inline constexpr u32 kRtcCntlExtWakeup1Lv = 1U << 31U;
inline constexpr u32 kRtcCntlDgWrapPdEn = 1U << 31U;
inline constexpr u32 kRtcCntlExtWakeup1SelMask = 0x3FFFFFU;
inline constexpr u32 kRtcCntlExtWakeup1StatusClr = 1U << 22U;

// Verified ESP32-S3 RTC wakeup trigger/cause bitmap bits (soc/rtc.h).
inline constexpr u32 kRtcWakeExt0 = 1U << 0U;
inline constexpr u32 kRtcWakeExt1 = 1U << 1U;
inline constexpr u32 kRtcWakeGpio = 1U << 2U;
inline constexpr u32 kRtcWakeTimer = 1U << 3U;
inline constexpr u32 kRtcWakeUart0 = 1U << 6U;
inline constexpr u32 kRtcWakeUart1 = 1U << 7U;
inline constexpr u32 kRtcWakeUsb = 1U << 14U;

// --- SYSTEM peripheral clock-gating & reset masks (PERIP_RST_EN0/1 mirrors bit positions) ---
inline constexpr u32 kSystemI2s0ClkEn = 1U << 4U;
inline constexpr u32 kSystemUart1ClkEn = 1U << 5U;
inline constexpr u32 kSystemUhci0ClkEn = 1U << 8U;
inline constexpr u32 kSystemRmtClkEn = 1U << 9U;
inline constexpr u32 kSystemPcntClkEn = 1U << 10U;
inline constexpr u32 kSystemLedcClkEn = 1U << 11U;
inline constexpr u32 kSystemUhci1ClkEn = 1U << 12U;
inline constexpr u32 kSystemSpi3ClkEn = 1U << 16U;
inline constexpr u32 kSystemMcpwm0ClkEn = 1U << 17U;
inline constexpr u32 kSystemI2cExt1ClkEn = 1U << 18U;
inline constexpr u32 kSystemTwaiClkEn = 1U << 19U;
inline constexpr u32 kSystemMcpwm1ClkEn = 1U << 20U;
inline constexpr u32 kSystemI2s1ClkEn = 1U << 21U;
inline constexpr u32 kSystemApbSaradcClkEn = 1U << 28U;
inline constexpr u32 kSystemUart1Rst = kSystemUart1ClkEn;
inline constexpr u32 kSystemLedcRst = kSystemLedcClkEn;
inline constexpr u32 kSystemApbSaradcRst = kSystemApbSaradcClkEn;

inline constexpr u32 kSystemCryptoAesClkEn = 1U << 1U;
inline constexpr u32 kSystemCryptoShaClkEn = 1U << 2U;
inline constexpr u32 kSystemCryptoRsaClkEn = 1U << 3U;
inline constexpr u32 kSystemCryptoDsClkEn = 1U << 4U;
inline constexpr u32 kSystemCryptoHmacClkEn = 1U << 5U;
inline constexpr u32 kSystemGdmaClkEn = 1U << 6U;
inline constexpr u32 kSystemSdioHostClkEn = 1U << 7U;
inline constexpr u32 kSystemLcdCamClkEn = 1U << 8U;
inline constexpr u32 kSystemUart2ClkEn = 1U << 9U;
inline constexpr u32 kSystemCryptoAllClkEn = kSystemCryptoAesClkEn | kSystemCryptoShaClkEn |
                                             kSystemCryptoRsaClkEn | kSystemCryptoDsClkEn |
                                             kSystemCryptoHmacClkEn;
inline constexpr u32 kSystemCryptoAllRst = kSystemCryptoAllClkEn;

// --- SYSTEM CPU clock & frequency selection ---
inline constexpr u32 kSystemCpuPeriodSelMask = 0x3U;
inline constexpr u32 kSystemCpuPeriodSel80Mhz = 0U;
inline constexpr u32 kSystemCpuPeriodSel160Mhz = 1U;
inline constexpr u32 kSystemCpuPeriodSel240Mhz = 2U;
inline constexpr u32 kSystemPllFreqSel480Mhz = 1U << 2U;
inline constexpr u32 kSystemSocClkSelXtal = 0U;
inline constexpr u32 kSystemSocClkSelPll = 1U << kSystemSocClkSelShift;

// --- GPIO_PINn_REG light-sleep level wakeup bits ---
inline constexpr u32 kGpioPinIntTypeShift = 7U;
inline constexpr u32 kGpioPinIntTypeMask = 0x7U << kGpioPinIntTypeShift;
inline constexpr u32 kGpioPinIntTypeLowLevel = 4U;
inline constexpr u32 kGpioPinIntTypeHighLevel = 5U;
inline constexpr u32 kGpioPinWakeupEnable = 1U << 10U;

// --- UART1 minimal TX / clock registers ---
inline constexpr u32 kUart1FifoReg = kUart1Base + 0x00U;
inline constexpr u32 kUart1ClkdivReg = kUart1Base + 0x14U;
inline constexpr u32 kUart1StatusReg = kUart1Base + 0x1CU;
inline constexpr u32 kUart1Conf0Reg = kUart1Base + 0x20U;
inline constexpr u32 kUart1Conf1Reg = kUart1Base + 0x24U;
inline constexpr u32 kSigUart1TxdOut = 15U;

// --- LilyGO T-Deck Plus autonomy / peripheral pins ---
inline constexpr u8 kPinBatteryAdc = 4U;
inline constexpr u8 kBatteryAdcChannel = 3U; // GPIO 4 = ADC1_CH3
inline constexpr u8 kPinLoraBusy = 13U;
inline constexpr u8 kPinTouchIrq = 16U;
inline constexpr u8 kPinLoraReset = 17U;
inline constexpr u8 kPinGnssTx = 43U;
inline constexpr u8 kPinGnssRx = 44U;
inline constexpr u8 kPinLoraDio1 = 45U;

} // namespace gbx::bootloader::esp32s3::regs
