/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   UsbFastbootInternal.hpp
 *
 * Shared internal state, descriptors, ring-buffer helpers, and DWC2 FIFO
 * transfer prototypes for the USB-OTG Fastboot device split across
 * UsbFastbootDevice.cpp, UsbFastbootDescriptors.cpp, and UsbFastbootTransfers.cpp.
 */

#pragma once

#include "gbx/Bootloader/BootTypes.hpp"
#include "gbx/Bootloader/Esp32S3/Registers.hpp"
#include "gbx/Bootloader/FastbootProtocol.hpp"

namespace gbx::bootloader::esp32s3::usb_internal
{

inline constexpr u16 kEp0Mps = 64;
inline constexpr usize kRxRingCapacity = 4096;
inline constexpr usize kTxQueueCapacity = 40;

struct UsbSetupPacket
{
    u8 bmRequestType;
    u8 bRequest;
    u16 wValue;
    u16 wIndex;
    u16 wLength;
} __attribute__((packed));

static_assert(sizeof(UsbSetupPacket) == 8);

struct TxPacket
{
    u8 data[kFastbootBulkMaxPacket];
    u8 len;
};

extern const u8 kDeviceDescriptor[18];
extern const u8 kConfigDescriptor[32];
extern const u8 kLangIdDescriptor[4];

extern u8 g_strDescBuf[64];
extern u8 g_ep0Status[2];
extern u8 g_serialStr[24];
extern usize g_serialLen;

extern u8 g_rxRing[kRxRingCapacity];
extern volatile usize g_rxHead;
extern volatile usize g_rxTail;
extern volatile bool g_outEpPaused;

extern TxPacket g_txQueue[kTxQueueCapacity];
extern volatile usize g_txHead;
extern volatile usize g_txTail;
extern volatile bool g_txInFlight;

extern const u8* g_ep0TxPtr;
extern usize g_ep0TxRem;
extern bool g_ep0TxZlp;

extern u8 g_configuration;
extern volatile bool g_connected;
extern volatile bool g_configured;

inline usize RxCount() noexcept
{
    return (g_rxHead + kRxRingCapacity - g_rxTail) % kRxRingCapacity;
}

inline usize RxFree() noexcept
{
    return (kRxRingCapacity - 1) - RxCount();
}

inline usize TxQueued() noexcept
{
    return (g_txHead + kTxQueueCapacity - g_txTail) % kTxQueueCapacity;
}

inline usize TxFreeSlots() noexcept
{
    return (kTxQueueCapacity - 1) - TxQueued();
}

u8 BuildStringDescriptor(const char* ascii, usize len) noexcept;

#if defined(__XTENSA__)
inline constexpr u32 kHandledGintMask = regs::kUsbOtgGintRxflvl | regs::kUsbOtgGintUsbrst |
                                        regs::kUsbOtgGintEnumDone | regs::kUsbOtgGintIepInt |
                                        regs::kUsbOtgGintOepInt;

extern UsbSetupPacket g_setupPacket;
extern bool g_setupPending;

void WaitAhbIdle() noexcept;
void FlushTxFifo(u32 fifoNum) noexcept;
void FlushRxFifo() noexcept;
void WriteFifo(u32 fifoReg, const u8* data, u32 len) noexcept;
void ReadFifo(u8* dst, u32 len) noexcept;
void ArmEp0Out() noexcept;
void ArmBulkOut() noexcept;
void SendEp0InPacket(const u8* data, u32 len) noexcept;
void StallEp0() noexcept;
void Ep0SendNext() noexcept;
void Ep0StartTx(const u8* data, usize availLen, u16 reqLen) noexcept;
void Ep0SendZlp() noexcept;
void ConfigureBulkEndpoints() noexcept;
void KickBulkIn() noexcept;
void HandleEp0Setup(const UsbSetupPacket& setup) noexcept;
void HandleRxFifo() noexcept;
void HandleUsbReset() noexcept;
void HandleOutEpInterrupts() noexcept;
void HandleInEpInterrupts() noexcept;
#endif

} // namespace gbx::bootloader::esp32s3::usb_internal
