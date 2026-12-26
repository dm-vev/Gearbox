/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   UsbFastbootTransfers.cpp
 *
 * DWC2 FIFO read/write primitives, EP0 control/bulk endpoint arming, USB reset
 * handling, and ring-buffer state for the polled Fastboot USB device.
 * Static storage only; zero heap allocation; polled single-threaded access.
 */

#include "UsbFastbootInternal.hpp"

#include "gbx/Bootloader/Esp32S3/Registers.hpp"

namespace gbx::bootloader::esp32s3::usb_internal
{

u8 g_serialStr[24];
usize g_serialLen = 0;

u8 g_rxRing[kRxRingCapacity];
volatile usize g_rxHead = 0;
volatile usize g_rxTail = 0;
volatile bool g_outEpPaused = false;

TxPacket g_txQueue[kTxQueueCapacity];
volatile usize g_txHead = 0;
volatile usize g_txTail = 0;
volatile bool g_txInFlight = false;

const u8* g_ep0TxPtr = nullptr;
usize g_ep0TxRem = 0;
bool g_ep0TxZlp = false;

u8 g_configuration = 0;
volatile bool g_connected = false;
volatile bool g_configured = false;

#if defined(__XTENSA__)
UsbSetupPacket g_setupPacket{};
bool g_setupPending = false;

void WriteFifo(u32 fifoReg, const u8* data, u32 len) noexcept
{
    const u32 words = (len + 3u) / 4u;
    for (u32 w = 0; w < words; ++w)
    {
        const u32 base = w * 4u;
        u32 word = 0;
        for (u32 b = 0; b < 4u; ++b)
        {
            if (base + b < len)
            {
                word |= static_cast<u32>(data[base + b]) << (b * 8u);
            }
        }
        regs::WriteReg(fifoReg, word);
    }
}

void ReadFifo(u8* dst, u32 len) noexcept
{
    const u32 words = (len + 3u) / 4u;
    for (u32 w = 0; w < words; ++w)
    {
        const u32 word = regs::ReadReg(regs::kUsbOtgFifo0Reg);
        if (dst == nullptr)
        {
            continue;
        }
        const u32 base = w * 4u;
        for (u32 b = 0; b < 4u; ++b)
        {
            if (base + b < len)
            {
                dst[base + b] = static_cast<u8>((word >> (b * 8u)) & 0xFFu);
            }
        }
    }
}

void ArmEp0Out() noexcept
{
    regs::WriteReg(regs::kUsbOtgDoeptsiz0Reg, (3u << 29) | (1u << 19) | static_cast<u32>(kEp0Mps));
    regs::WriteReg(regs::kUsbOtgDoepctl0Reg, regs::kUsbOtgEpCtlEpena | regs::kUsbOtgEpCtlCnak);
}

void ArmBulkOut() noexcept
{
    regs::WriteReg(regs::kUsbOtgDoeptsiz1Reg,
                   (1u << 19) | static_cast<u32>(kFastbootBulkMaxPacket));
    regs::SetBits(regs::kUsbOtgDoepctl1Reg, regs::kUsbOtgEpCtlEpena | regs::kUsbOtgEpCtlCnak);
}

void SendEp0InPacket(const u8* data, u32 len) noexcept
{
    regs::WriteReg(regs::kUsbOtgDieptsiz0Reg, (1u << 19) | (len & 0x7Fu));
    regs::WriteReg(regs::kUsbOtgDiepctl0Reg, regs::kUsbOtgEpCtlEpena | regs::kUsbOtgEpCtlSnak);
    if (len > 0 && data != nullptr)
    {
        WriteFifo(regs::kUsbOtgFifo0Reg, data, len);
    }
    regs::WriteReg(regs::kUsbOtgDiepctl0Reg, regs::kUsbOtgEpCtlEpena | regs::kUsbOtgEpCtlCnak);
}

void StallEp0() noexcept
{
    regs::SetBits(regs::kUsbOtgDiepctl0Reg, regs::kUsbOtgEpCtlStall);
    ArmEp0Out();
}

void Ep0SendNext() noexcept
{
    if (g_ep0TxRem > 0 && g_ep0TxPtr != nullptr)
    {
        const u32 chunk = (g_ep0TxRem > kEp0Mps) ? kEp0Mps : static_cast<u32>(g_ep0TxRem);
        const u8* ptr = g_ep0TxPtr;
        g_ep0TxPtr += chunk;
        g_ep0TxRem -= chunk;
        SendEp0InPacket(ptr, chunk);
        return;
    }

    if (g_ep0TxZlp)
    {
        g_ep0TxZlp = false;
        SendEp0InPacket(nullptr, 0);
    }
}

void Ep0StartTx(const u8* data, usize availLen, u16 reqLen) noexcept
{
    const usize sendLen = (availLen < reqLen) ? availLen : reqLen;
    g_ep0TxPtr = data;
    g_ep0TxRem = sendLen;
    g_ep0TxZlp = (sendLen < reqLen) && (sendLen > 0) && ((sendLen % kEp0Mps) == 0);
    Ep0SendNext();
}

void Ep0SendZlp() noexcept
{
    g_ep0TxPtr = nullptr;
    g_ep0TxRem = 0;
    g_ep0TxZlp = false;
    SendEp0InPacket(nullptr, 0);
}

void ConfigureBulkEndpoints() noexcept
{
    regs::WriteReg(regs::kUsbOtgDiepctl1Reg,
                   static_cast<u32>(kFastbootBulkMaxPacket) | regs::kUsbOtgEpCtlUsbActEp |
                       (2u << regs::kUsbOtgEpCtlEpTypeShift) |
                       (1u << regs::kUsbOtgEpCtlTxFnumShift) | regs::kUsbOtgEpCtlSetD0Pid |
                       regs::kUsbOtgEpCtlSnak);
    regs::WriteReg(regs::kUsbOtgDoepctl1Reg,
                   static_cast<u32>(kFastbootBulkMaxPacket) | regs::kUsbOtgEpCtlUsbActEp |
                       (2u << regs::kUsbOtgEpCtlEpTypeShift) | regs::kUsbOtgEpCtlSetD0Pid);
    regs::WriteReg(regs::kUsbOtgDaintmskReg, (1u << 0) | (1u << 1) | (1u << 16) | (1u << 17));
    ArmBulkOut();
}

void KickBulkIn() noexcept
{
    if (!g_configured || g_txInFlight || TxQueued() == 0)
    {
        return;
    }

    const TxPacket& pkt = g_txQueue[g_txTail];
    const u32 chunk = pkt.len;
    g_txTail = (g_txTail + 1) % kTxQueueCapacity;
    g_txInFlight = true;

    regs::WriteReg(regs::kUsbOtgDieptsiz1Reg, (1u << 19) | chunk);
    regs::SetBits(regs::kUsbOtgDiepctl1Reg, regs::kUsbOtgEpCtlEpena | regs::kUsbOtgEpCtlSnak);
    if (chunk > 0)
    {
        WriteFifo(regs::kUsbOtgFifo1Reg, pkt.data, chunk);
    }
    regs::SetBits(regs::kUsbOtgDiepctl1Reg, regs::kUsbOtgEpCtlCnak);
}

void HandleRxFifo() noexcept
{
    while ((regs::ReadReg(regs::kUsbOtgGintstsReg) & regs::kUsbOtgGintRxflvl) != 0)
    {
        const u32 grxstsp = regs::ReadReg(regs::kUsbOtgGrxstspReg);
        const u32 ep = grxstsp & 0x0Fu;
        const u32 bcnt = (grxstsp >> 4) & 0x7FFu;
        const u32 pktsts = (grxstsp >> 17) & 0x0Fu;

        if (pktsts == 6u) // SETUP data packet
        {
            if (bcnt == sizeof(UsbSetupPacket))
            {
                ReadFifo(reinterpret_cast<u8*>(&g_setupPacket), sizeof(UsbSetupPacket));
                g_setupPending = true;
            }
            else if (bcnt > 0)
            {
                ReadFifo(nullptr, bcnt);
            }
        }
        else if (pktsts == 2u) // OUT data packet
        {
            if (ep == 1u && bcnt > 0 && bcnt <= kFastbootBulkMaxPacket)
            {
                u8 pkt[kFastbootBulkMaxPacket];
                ReadFifo(pkt, bcnt);
                for (u32 i = 0; i < bcnt; ++i)
                {
                    if (RxFree() == 0)
                    {
                        break;
                    }
                    g_rxRing[g_rxHead] = pkt[i];
                    g_rxHead = (g_rxHead + 1) % kRxRingCapacity;
                }
            }
            else if (bcnt > 0)
            {
                ReadFifo(nullptr, bcnt);
            }
        }
    }
}

void HandleUsbReset() noexcept
{
    u32 dcfg = regs::ReadReg(regs::kUsbOtgDcfgReg);
    dcfg &= ~regs::kUsbOtgDcfgDevAddrMask;
    regs::WriteReg(regs::kUsbOtgDcfgReg, dcfg);

    g_configuration = 0;
    g_configured = false;
    g_connected = true;
    g_txHead = 0;
    g_txTail = 0;
    g_txInFlight = false;
    g_outEpPaused = false;
    g_ep0TxPtr = nullptr;
    g_ep0TxRem = 0;
    g_ep0TxZlp = false;
    g_setupPending = false;

    FlushTxFifo(0x10u);
    FlushRxFifo();
    regs::ClearBits(regs::kUsbOtgDiepctl1Reg, regs::kUsbOtgEpCtlStall | regs::kUsbOtgEpCtlUsbActEp);
    regs::ClearBits(regs::kUsbOtgDoepctl1Reg, regs::kUsbOtgEpCtlStall | regs::kUsbOtgEpCtlUsbActEp);
    regs::WriteReg(regs::kUsbOtgDaintmskReg, (1u << 0) | (1u << 16));
    ArmEp0Out();
}

void HandleOutEpInterrupts() noexcept
{
    const u32 daint = regs::ReadReg(regs::kUsbOtgDaintReg);
    if ((daint & (1u << 16)) != 0)
    {
        const u32 doepint0 = regs::ReadReg(regs::kUsbOtgDoepint0Reg);
        regs::WriteReg(regs::kUsbOtgDoepint0Reg, doepint0);
        if ((doepint0 & regs::kUsbOtgEpIntSetup) != 0 && g_setupPending)
        {
            g_setupPending = false;
            HandleEp0Setup(g_setupPacket);
        }
        else if ((doepint0 & regs::kUsbOtgEpIntXferCompl) != 0)
        {
            ArmEp0Out();
        }
    }

    if ((daint & (1u << 17)) != 0)
    {
        const u32 doepint1 = regs::ReadReg(regs::kUsbOtgDoepint1Reg);
        regs::WriteReg(regs::kUsbOtgDoepint1Reg, doepint1);
        if ((doepint1 & regs::kUsbOtgEpIntXferCompl) != 0)
        {
            if (RxFree() >= kFastbootBulkMaxPacket)
            {
                ArmBulkOut();
            }
            else
            {
                g_outEpPaused = true;
            }
        }
    }
}

void HandleInEpInterrupts() noexcept
{
    const u32 daint = regs::ReadReg(regs::kUsbOtgDaintReg);
    if ((daint & (1u << 0)) != 0)
    {
        const u32 diepint0 = regs::ReadReg(regs::kUsbOtgDiepint0Reg);
        regs::WriteReg(regs::kUsbOtgDiepint0Reg, diepint0);
        if ((diepint0 & regs::kUsbOtgEpIntXferCompl) != 0)
        {
            Ep0SendNext();
        }
    }

    if ((daint & (1u << 1)) != 0)
    {
        const u32 diepint1 = regs::ReadReg(regs::kUsbOtgDiepint1Reg);
        regs::WriteReg(regs::kUsbOtgDiepint1Reg, diepint1);
        if ((diepint1 & regs::kUsbOtgEpIntXferCompl) != 0)
        {
            g_txInFlight = false;
            KickBulkIn();
        }
    }
}
#endif

} // namespace gbx::bootloader::esp32s3::usb_internal
