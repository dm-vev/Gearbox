/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   UsbFastbootDevice.cpp
 *
 * USB-OTG DWC2 controller initialization, PHY muxing from USB-Serial/JTAG to
 * OTG, and polled IBootTransport entry points for the Fastboot bulk device.
 * Static buffers only; zero heap allocation; single-threaded polled context.
 */

#include "gbx/Bootloader/Esp32S3/UsbFastbootDevice.hpp"

#include <cstring>

#include "UsbFastbootInternal.hpp"
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/Registers.hpp"
#include "gbx/Bootloader/Esp32S3/RomApi.hpp"

namespace gbx::bootloader::esp32s3
{
namespace
{

#if defined(__XTENSA__)
void InitDwc2Core() noexcept
{
    HardwareBringup& hw = HardwareBringup::Instance();

    regs::WriteReg(regs::kUsbOtgPcgcctlReg, 0);
    regs::SetBits(regs::kUsbOtgDctlReg, regs::kUsbOtgDctlSftDiscon);

    usb_internal::WaitAhbIdle();
    regs::WriteReg(regs::kUsbOtgGrstctlReg, regs::kUsbOtgGrstctlCsftRst);
    u32 spins = 200000;
    while ((regs::ReadReg(regs::kUsbOtgGrstctlReg) & regs::kUsbOtgGrstctlCsftRst) != 0)
    {
        if (--spins == 0)
        {
            break;
        }
    }
    usb_internal::WaitAhbIdle();
    hw.DelayUs(2000);

    // Force Device mode with internal full-speed PHY and turnaround time 9.
    u32 gusbcfg = regs::ReadReg(regs::kUsbOtgGusbcfgReg);
    gusbcfg &= ~(regs::kUsbOtgGusbcfgForceHstMode | regs::kUsbOtgGusbcfgTrdtimMask);
    gusbcfg |= regs::kUsbOtgGusbcfgForceDevMode | regs::kUsbOtgGusbcfgPhySel |
               (9u << regs::kUsbOtgGusbcfgTrdtimShift);
    regs::WriteReg(regs::kUsbOtgGusbcfgReg, gusbcfg);
    hw.DelayUs(25000);

    // Slave FIFO mode (DMAEN = 0), global interrupt mask enabled.
    regs::WriteReg(regs::kUsbOtgGahbcfgReg, regs::kUsbOtgGahbcfgGlblIntrMsk);

    // Device speed: Full-Speed internal PHY (3), address 0.
    regs::WriteReg(regs::kUsbOtgDcfgReg, regs::kUsbOtgDcfgDevSpdFsInt);

    // Allocate 224 / 256 FIFO words: RX=128, EP0 TX=32 (@128), EP1 TX=64 (@160).
    regs::WriteReg(regs::kUsbOtgGrxfsizReg, 128u);
    regs::WriteReg(regs::kUsbOtgGnptxfsizReg, (32u << 16) | 128u);
    regs::WriteReg(regs::kUsbOtgDieptxf1Reg, (64u << 16) | 160u);

    usb_internal::FlushTxFifo(0x10u);
    usb_internal::FlushRxFifo();

    regs::WriteReg(regs::kUsbOtgGintstsReg, 0xFFFFFFFFu);
    regs::WriteReg(regs::kUsbOtgDiepint0Reg, 0xFFFFFFFFu);
    regs::WriteReg(regs::kUsbOtgDiepint1Reg, 0xFFFFFFFFu);
    regs::WriteReg(regs::kUsbOtgDoepint0Reg, 0xFFFFFFFFu);
    regs::WriteReg(regs::kUsbOtgDoepint1Reg, 0xFFFFFFFFu);

    regs::WriteReg(regs::kUsbOtgDiepmskReg, regs::kUsbOtgEpIntXferCompl);
    regs::WriteReg(regs::kUsbOtgDoepmskReg, regs::kUsbOtgEpIntXferCompl | regs::kUsbOtgEpIntSetup);
    regs::WriteReg(regs::kUsbOtgDaintmskReg, (1u << 0) | (1u << 16));
    regs::WriteReg(regs::kUsbOtgGintmskReg, usb_internal::kHandledGintMask);

    usb_internal::ArmEp0Out();
    regs::ClearBits(regs::kUsbOtgDctlReg, regs::kUsbOtgDctlSftDiscon);
}
#endif

void ApplyOtgPhyMuxDeviceSignals() noexcept
{
    // Route GPIO matrix OTG signals for forced USB device mode (matches usb_phy.c).
    regs::WriteReg(regs::GpioFuncInSelReg(regs::kSigUsbOtgIddigIn),
                   regs::kGpioInSelMatrixEnable | regs::kGpioMatrixConstOne);
    regs::WriteReg(regs::GpioFuncInSelReg(regs::kSigUsbOtgAvalidIn),
                   regs::kGpioInSelMatrixEnable | regs::kGpioMatrixConstZero);
    regs::WriteReg(regs::GpioFuncInSelReg(regs::kSigUsbSrpBvalidIn),
                   regs::kGpioInSelMatrixEnable | regs::kGpioMatrixConstOne);
    regs::WriteReg(regs::GpioFuncInSelReg(regs::kSigUsbOtgVbusvalidIn),
                   regs::kGpioInSelMatrixEnable | regs::kGpioMatrixConstOne);
    regs::WriteReg(regs::GpioFuncInSelReg(regs::kSigUsbSrpSessendIn),
                   regs::kGpioInSelMatrixEnable | regs::kGpioMatrixConstZero);

    // Internal FSLS PHY shares GPIO 19 (D-) / GPIO 20 (D+): clear pulls, set 40 mA drive.
    const u32 dmMux = regs::IoMuxRegForGpio(regs::kPinUsbDm);
    const u32 dpMux = regs::IoMuxRegForGpio(regs::kPinUsbDp);
    regs::ClearBits(dmMux, regs::kIoMuxFunPu | regs::kIoMuxFunPd | regs::kIoMuxFunDrvMask);
    regs::SetBits(dmMux, 3u << regs::kIoMuxFunDrvShift);
    regs::ClearBits(dpMux, regs::kIoMuxFunPu | regs::kIoMuxFunPd | regs::kIoMuxFunDrvMask);
    regs::SetBits(dpMux, 3u << regs::kIoMuxFunDrvShift);
#if defined(__XTENSA__)
    gpio_pad_unhold(regs::kPinUsbDm);
    gpio_pad_unhold(regs::kPinUsbDp);
#endif

    // Switch internal FSLS PHY mux from USB-Serial/JTAG to USB-OTG.
    regs::SetBits(regs::kUsbSerialJtagConf0Reg, regs::kUsbSerialJtagPhySel);
    regs::ClearBits(regs::kUsbWrapOtgConfReg,
                    regs::kUsbWrapPhySel | regs::kUsbWrapSrpSessendValue |
                        regs::kUsbWrapDfifoForcePd | regs::kUsbWrapPadPullOverride |
                        regs::kUsbWrapDpPullup | regs::kUsbWrapDpPulldown | regs::kUsbWrapDmPullup |
                        regs::kUsbWrapDmPulldown);
    regs::SetBits(regs::kUsbWrapOtgConfReg,
                  regs::kUsbWrapSrpSessendOverride | regs::kUsbWrapUsbPadEnable |
                      regs::kUsbWrapAhbClkForceOn | regs::kUsbWrapPhyClkForceOn |
                      regs::kUsbWrapDfifoForcePu | regs::kUsbWrapClkEn);
    regs::SetBits(regs::kRtcCntlUsbConfReg,
                  regs::kRtcCntlSwHwUsbPhySel | regs::kRtcCntlSwUsbPhySel);
}

} // namespace

void UsbFastbootDevice::SwitchPhyToOtg() noexcept
{
    HardwareBringup& hw = HardwareBringup::Instance();

    // Disable USB-Serial/JTAG console output before detaching its PHY.
    hw.SetUsbSerialEnabled(false);

    // Release internal D+/D- pads from USB-Serial/JTAG.
    regs::SetBits(regs::kSystemPeripClkEn1Reg, regs::kSystemUsbDeviceClkEn);
    regs::ClearBits(regs::kUsbSerialJtagConf0Reg,
                    regs::kUsbSerialJtagPadPullOverride | regs::kUsbSerialJtagDpPullup |
                        regs::kUsbSerialJtagUsbPadEnable | regs::kUsbSerialJtagBridgeEn);
    regs::SetBits(regs::kUsbSerialJtagConf0Reg, regs::kUsbSerialJtagPhySel);

    // Allow host hub to detect full USB disconnect (>10 ms tDDIS).
    hw.DelayUs(20000);

    // Enable USB-OTG clock and reset DWC2 controller.
    regs::SetBits(regs::kSystemPeripClkEn0Reg, regs::kSystemUsbClkEn);
    regs::SetBits(regs::kSystemPeripRstEn0Reg, regs::kSystemUsbRst);
    regs::ClearBits(regs::kSystemPeripRstEn0Reg, regs::kSystemUsbRst);

    ApplyOtgPhyMuxDeviceSignals();

    hw.DelayUs(2000);
}

void UsbFastbootDevice::Init(std::string_view serialNumber) noexcept
{
    if (m_initialized)
    {
        return;
    }

    const usize maxLen = sizeof(usb_internal::g_serialStr) - 1;
    usb_internal::g_serialLen = (serialNumber.size() > maxLen) ? maxLen : serialNumber.size();
    if (usb_internal::g_serialLen > 0)
    {
        std::memcpy(usb_internal::g_serialStr, serialNumber.data(), usb_internal::g_serialLen);
    }
    usb_internal::g_serialStr[usb_internal::g_serialLen] = '\0';

    usb_internal::g_rxHead = 0;
    usb_internal::g_rxTail = 0;
    usb_internal::g_txHead = 0;
    usb_internal::g_txTail = 0;
    usb_internal::g_outEpPaused = false;
    usb_internal::g_txInFlight = false;
    usb_internal::g_configuration = 0;
    usb_internal::g_connected = false;
    usb_internal::g_configured = false;

    SwitchPhyToOtg();

#if defined(__XTENSA__)
    usb_internal::g_setupPending = false;
    InitDwc2Core();
#endif

    m_initialized = true;
}

void UsbFastbootDevice::Poll() noexcept
{
    if (!m_initialized)
    {
        return;
    }

#if defined(__XTENSA__)
    for (int i = 0; i < 32; ++i)
    {
        const u32 gintsts = regs::ReadReg(regs::kUsbOtgGintstsReg) & usb_internal::kHandledGintMask;
        if (gintsts == 0)
        {
            break;
        }
        if ((gintsts & regs::kUsbOtgGintRxflvl) != 0)
        {
            usb_internal::HandleRxFifo();
        }
        if ((gintsts & regs::kUsbOtgGintUsbrst) != 0)
        {
            regs::WriteReg(regs::kUsbOtgGintstsReg, regs::kUsbOtgGintUsbrst);
            usb_internal::HandleUsbReset();
        }
        if ((gintsts & regs::kUsbOtgGintEnumDone) != 0)
        {
            regs::WriteReg(regs::kUsbOtgGintstsReg, regs::kUsbOtgGintEnumDone);
            usb_internal::ArmEp0Out();
        }
        if ((gintsts & regs::kUsbOtgGintOepInt) != 0)
        {
            usb_internal::HandleOutEpInterrupts();
        }
        if ((gintsts & regs::kUsbOtgGintIepInt) != 0)
        {
            usb_internal::HandleInEpInterrupts();
        }
    }

    if (usb_internal::g_outEpPaused && usb_internal::RxFree() >= kFastbootBulkMaxPacket)
    {
        usb_internal::g_outEpPaused = false;
        usb_internal::ArmBulkOut();
    }
    usb_internal::KickBulkIn();
#endif
}

usize UsbFastbootDevice::AvailableBytes() noexcept
{
    Poll();
    return usb_internal::RxCount();
}

usize UsbFastbootDevice::Read(u8* dst, usize maxLen) noexcept
{
    Poll();
    if (dst == nullptr || maxLen == 0)
    {
        return 0;
    }

    usize count = 0;
    while (count < maxLen && usb_internal::g_rxTail != usb_internal::g_rxHead)
    {
        dst[count++] = usb_internal::g_rxRing[usb_internal::g_rxTail];
        usb_internal::g_rxTail = (usb_internal::g_rxTail + 1) % usb_internal::kRxRingCapacity;
    }

#if defined(__XTENSA__)
    if (usb_internal::g_outEpPaused && usb_internal::RxFree() >= kFastbootBulkMaxPacket)
    {
        usb_internal::g_outEpPaused = false;
        usb_internal::ArmBulkOut();
    }
#endif

    return count;
}

usize UsbFastbootDevice::Write(const u8* src, usize len) noexcept
{
    Poll();
    if (src == nullptr || len == 0 || !usb_internal::g_configured)
    {
        return 0;
    }

    HardwareBringup& hw = HardwareBringup::Instance();
    const u32 startMs = hw.MonotonicMs();
    usize written = 0;

    while (written < len)
    {
        while (usb_internal::TxFreeSlots() == 0)
        {
            if (!usb_internal::g_configured || (hw.MonotonicMs() - startMs) >= 500u)
            {
                return written;
            }
            hw.FeedWatchdog();
            Poll();
        }

        const usize remaining = len - written;
        const usize chunk =
            (remaining > kFastbootBulkMaxPacket) ? kFastbootBulkMaxPacket : remaining;
        usb_internal::TxPacket& slot = usb_internal::g_txQueue[usb_internal::g_txHead];
        std::memcpy(slot.data, src + written, chunk);
        slot.len = static_cast<u8>(chunk);
        usb_internal::g_txHead = (usb_internal::g_txHead + 1) % usb_internal::kTxQueueCapacity;
        written += chunk;

#if defined(__XTENSA__)
        usb_internal::KickBulkIn();
#endif
    }

    return written;
}

bool UsbFastbootDevice::IsConnected() noexcept
{
    Poll();
    return usb_internal::g_configured || usb_internal::g_connected;
}

} // namespace gbx::bootloader::esp32s3
