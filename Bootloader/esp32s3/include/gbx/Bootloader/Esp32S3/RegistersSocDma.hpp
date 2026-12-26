/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloaderEsp32S3Drivers
 * File:   RegistersSocDma.hpp
 *
 * Supplementary ESP32-S3 TRM register definitions for MSPI0 external Flash/PSRAM,
 * EXTMEM cache/MMU tables, GPIO edge-latch status, eFuse BLOCK2 ADC1 calibration,
 * USB-Serial/JTAG frame activity, and RTC Light Sleep reject control.
 *
 * Invariants:
 *   - Complements `RegistersBase.hpp`, `RegistersPeripherals.hpp`, and `RegistersPower.hpp`
 *     without duplicating any symbol already declared in those headers.
 *   - Zero external OS or runtime dependencies.
 */

#pragma once

#include "gbx/Bootloader/Esp32S3/Registers.hpp"

namespace gbx::bootloader::esp32s3::regs
{

/// @brief MSPI1 base address used for user-mode Flash/PSRAM commands.
inline constexpr u32 kSpi1Base = 0x60002000U;
/// @brief MSPI0 base address governing XIP Flash and Octal PSRAM transactions.
inline constexpr u32 kSpi0Base = 0x60003000U;
/// @brief EXTMEM unified IBus/DBus MMU table base (512 entries, 64 KiB pages).
inline constexpr u32 kExtmemMmuBase = 0x600C5000U;

// --- MSPI0 (Flash QIO 80 MHz & Octal PSRAM OPI 80 MHz) ---
inline constexpr u32 kSpi0CtrlReg = kSpi0Base + 0x08U;
inline constexpr u32 kSpi0ClockReg = kSpi0Base + 0x14U;
inline constexpr u32 kSpi0CacheSctrlReg = kSpi0Base + 0x34U;
inline constexpr u32 kSpi0SramCmdReg = kSpi0Base + 0x38U;
inline constexpr u32 kSpi0SramDrdCmdReg = kSpi0Base + 0x3CU;
inline constexpr u32 kSpi0SramDwrCmdReg = kSpi0Base + 0x40U;
inline constexpr u32 kSpi0SramClkReg = kSpi0Base + 0x44U;
inline constexpr u32 kSpi0DdrReg = kSpi0Base + 0xDCU;

inline constexpr u32 kSpiMemCtrlFreadQio = 1U << 24U;
inline constexpr u32 kSpiMemCtrlFreadQuad = 1U << 20U;
inline constexpr u32 kSpiMemCtrlFastrdMode = 1U << 13U;
inline constexpr u32 kSpiMemClockEquSysclk = 1U << 31U;
inline constexpr u32 kSpiMemSramOctMask = (1U << 12U) | (1U << 13U) | (1U << 14U) | (1U << 15U);

// --- MSPI1 (User-mode command channel for Octal PSRAM APS6408L init) ---
inline constexpr u32 kSpi1CmdReg = kSpi1Base + 0x00U;
inline constexpr u32 kSpi1AddrReg = kSpi1Base + 0x04U;
inline constexpr u32 kSpi1CtrlReg = kSpi1Base + 0x08U;
inline constexpr u32 kSpi1UserReg = kSpi1Base + 0x18U;
inline constexpr u32 kSpi1User1Reg = kSpi1Base + 0x1CU;
inline constexpr u32 kSpi1User2Reg = kSpi1Base + 0x20U;
inline constexpr u32 kSpi1MosiDlenReg = kSpi1Base + 0x24U;
inline constexpr u32 kSpi1MisoDlenReg = kSpi1Base + 0x28U;
inline constexpr u32 kSpi1MiscReg = kSpi1Base + 0x34U;
inline constexpr u32 kSpi1W0Reg = kSpi1Base + 0x58U;

// --- EXTMEM ICache / DCache & Unified MMU (ESP32-S3 TRM / soc/mmu.h) ---
// Verified silicon encoding: bit 14 = INVALID (0=valid, 1=invalid), bit 15 = SPIRAM (1=PSRAM).
inline constexpr u32 kExtmemDcacheCtrlReg = kExtmemBase + 0x00U;
inline constexpr u32 kExtmemIcacheCtrlReg = kExtmemBase + 0x58U;
inline constexpr u32 kExtmemCacheEnable = 1U << 0U;
inline constexpr u32 kExtmemMmuEntryCount = 512U;
inline constexpr u32 kExtmemMmuInvalidBit = 1U << 14U;
inline constexpr u32 kExtmemMmuSpiramBit = 1U << 15U;

// --- GPIO hardware edge-latch status & interrupt type values ---
inline constexpr u32 kGpioStatusReg = kGpioBase + 0x44U;
inline constexpr u32 kGpioStatusW1tcReg = kGpioBase + 0x4CU;
inline constexpr u32 kGpioPinIntTypeAnyEdge = 3U;

// --- RTC_CNTL Light Sleep reject configuration bits ---
inline constexpr u32 kRtcCntlGpioRejectEn = 1U << 14U;
inline constexpr u32 kRtcCntlLightSlpRejectEn = 1U << 30U;

// --- eFuse BLOCK2 (EFUSE_RD_SYS_PART1_DATA0..7, ADC1 factory calibration) ---
inline constexpr u32 kEfuseRdSysPart1Data0Reg = kEfuseBase + 0x5CU;
inline constexpr u32 kEfuseSysPart1WordCount = 8U;

// --- USB-Serial/JTAG SOF frame counter (detects active USB host/VBUS) ---
inline constexpr u32 kUsbSerialJtagFramNumReg = kUsbSerialJtagBase + 0x24U;

} // namespace gbx::bootloader::esp32s3::regs
