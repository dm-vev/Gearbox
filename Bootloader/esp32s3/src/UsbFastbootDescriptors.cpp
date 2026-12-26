/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   UsbFastbootDescriptors.cpp
 *
 * USB 2.0 Full-Speed device, configuration, interface, endpoint, and UTF-16LE
 * string descriptors plus EP0 control-transfer handlers for Fastboot.
 * Zero heap allocation; static buffers only; polled single-threaded context.
 */

#include "UsbFastbootInternal.hpp"

#include "gbx/Bootloader/Esp32S3/BoardConfig.hpp"
#include "gbx/Bootloader/Esp32S3/Registers.hpp"

namespace gbx::bootloader::esp32s3::usb_internal
{

const u8 kDeviceDescriptor[18] = {
    18,                       // bLength
    0x01,                     // bDescriptorType (Device)
    0x00,                     // bcdUSB lo
    0x02,                     // bcdUSB hi (2.00)
    0x00,                     // bDeviceClass (per interface)
    0x00,                     // bDeviceSubClass
    0x00,                     // bDeviceProtocol
    static_cast<u8>(kEp0Mps), // bMaxPacketSize0
    static_cast<u8>(kFastbootUsbVendorId & 0xFF),
    static_cast<u8>(kFastbootUsbVendorId >> 8),
    static_cast<u8>(kFastbootUsbProductId & 0xFF),
    static_cast<u8>(kFastbootUsbProductId >> 8),
    0x00, // bcdDevice lo
    0x01, // bcdDevice hi (1.00)
    1,    // iManufacturer
    2,    // iProduct
    3,    // iSerialNumber
    1,    // bNumConfigurations
};

const u8 kConfigDescriptor[32] = {
    // Configuration descriptor (9 B)
    9,
    0x02,
    32,
    0x00,
    1,
    1,
    0,
    0xC0,
    250,
    // Interface descriptor (9 B) - Android Fastboot (0xFF / 0x42 / 0x03)
    9,
    0x04,
    0,
    0,
    2,
    kFastbootUsbClass,
    kFastbootUsbSubClass,
    kFastbootUsbProtocol,
    2,
    // Bulk OUT endpoint (7 B) - 0x01
    7,
    0x05,
    kFastbootBulkOutEndpoint,
    0x02,
    static_cast<u8>(kFastbootBulkMaxPacket & 0xFF),
    static_cast<u8>(kFastbootBulkMaxPacket >> 8),
    0,
    // Bulk IN endpoint (7 B) - 0x81
    7,
    0x05,
    kFastbootBulkInEndpoint,
    0x02,
    static_cast<u8>(kFastbootBulkMaxPacket & 0xFF),
    static_cast<u8>(kFastbootBulkMaxPacket >> 8),
    0,
};

const u8 kLangIdDescriptor[4] = {4, 0x03, 0x09, 0x04};

u8 g_strDescBuf[64];
u8 g_ep0Status[2] = {0x00, 0x00}; // Single-context polled EP0 GET_STATUS buffer.

u8 BuildStringDescriptor(const char* ascii, usize len) noexcept
{
    const usize maxChars = (sizeof(g_strDescBuf) - 2) / 2;
    const usize count = (len > maxChars) ? maxChars : len;
    const u8 total = static_cast<u8>(2 + (count * 2));

    g_strDescBuf[0] = total;
    g_strDescBuf[1] = 0x03;
    for (usize i = 0; i < count; ++i)
    {
        g_strDescBuf[2 + (i * 2)] = static_cast<u8>(ascii[i]);
        g_strDescBuf[3 + (i * 2)] = 0;
    }

    return total;
}

#if defined(__XTENSA__)
void WaitAhbIdle() noexcept
{
    u32 spins = 200000;
    while ((regs::ReadReg(regs::kUsbOtgGrstctlReg) & regs::kUsbOtgGrstctlAhbIdle) == 0)
    {
        if (--spins == 0)
        {
            break;
        }
    }
}

void FlushTxFifo(u32 fifoNum) noexcept
{
    WaitAhbIdle();
    regs::WriteReg(regs::kUsbOtgGrstctlReg,
                   regs::kUsbOtgGrstctlTxFflsh |
                       ((fifoNum & 0x1Fu) << regs::kUsbOtgGrstctlTxFnumShift));
    u32 spins = 100000;
    while ((regs::ReadReg(regs::kUsbOtgGrstctlReg) & regs::kUsbOtgGrstctlTxFflsh) != 0)
    {
        if (--spins == 0)
        {
            break;
        }
    }
}

void FlushRxFifo() noexcept
{
    WaitAhbIdle();
    regs::WriteReg(regs::kUsbOtgGrstctlReg, regs::kUsbOtgGrstctlRxFflsh);
    u32 spins = 100000;
    while ((regs::ReadReg(regs::kUsbOtgGrstctlReg) & regs::kUsbOtgGrstctlRxFflsh) != 0)
    {
        if (--spins == 0)
        {
            break;
        }
    }
}

namespace
{

void HandleGetStatus(const UsbSetupPacket& setup) noexcept
{
    g_ep0Status[0] = ((setup.bmRequestType & 0x1F) == 0) ? 0x01 : 0x00;
    g_ep0Status[1] = 0x00;
    if ((setup.bmRequestType & 0x1F) == 2)
    {
        const u8 ep = static_cast<u8>(setup.wIndex & 0xFF);
        if (ep == kFastbootBulkInEndpoint)
        {
            g_ep0Status[0] =
                (regs::ReadReg(regs::kUsbOtgDiepctl1Reg) & regs::kUsbOtgEpCtlStall) ? 0x01 : 0x00;
        }
        else if (ep == kFastbootBulkOutEndpoint)
        {
            g_ep0Status[0] =
                (regs::ReadReg(regs::kUsbOtgDoepctl1Reg) & regs::kUsbOtgEpCtlStall) ? 0x01 : 0x00;
        }
    }
    Ep0StartTx(g_ep0Status, sizeof(g_ep0Status), setup.wLength);
}

void HandleEndpointFeature(const UsbSetupPacket& setup, bool setFeature) noexcept
{
    if ((setup.bmRequestType & 0x1F) == 2 && setup.wValue == 0)
    {
        const u8 ep = static_cast<u8>(setup.wIndex & 0xFF);
        if (setFeature)
        {
            if (ep == kFastbootBulkInEndpoint)
            {
                regs::SetBits(regs::kUsbOtgDiepctl1Reg, regs::kUsbOtgEpCtlStall);
            }
            else if (ep == kFastbootBulkOutEndpoint)
            {
                regs::SetBits(regs::kUsbOtgDoepctl1Reg, regs::kUsbOtgEpCtlStall);
            }
        }
        else
        {
            if (ep == kFastbootBulkInEndpoint)
            {
                regs::ClearBits(regs::kUsbOtgDiepctl1Reg, regs::kUsbOtgEpCtlStall);
                regs::SetBits(regs::kUsbOtgDiepctl1Reg, regs::kUsbOtgEpCtlSetD0Pid);
            }
            else if (ep == kFastbootBulkOutEndpoint)
            {
                regs::ClearBits(regs::kUsbOtgDoepctl1Reg, regs::kUsbOtgEpCtlStall);
                regs::SetBits(regs::kUsbOtgDoepctl1Reg, regs::kUsbOtgEpCtlSetD0Pid);
                ArmBulkOut();
            }
        }
    }
    Ep0SendZlp();
}

bool HandleGetDescriptor(const UsbSetupPacket& setup) noexcept
{
    const u8 descType = static_cast<u8>(setup.wValue >> 8);
    const u8 descIdx = static_cast<u8>(setup.wValue & 0xFF);

    if (descType == 0x01)
    {
        Ep0StartTx(kDeviceDescriptor, sizeof(kDeviceDescriptor), setup.wLength);
        return true;
    }
    if (descType == 0x02)
    {
        Ep0StartTx(kConfigDescriptor, sizeof(kConfigDescriptor), setup.wLength);
        return true;
    }
    if (descType == 0x03)
    {
        if (descIdx == 0)
        {
            Ep0StartTx(kLangIdDescriptor, sizeof(kLangIdDescriptor), setup.wLength);
            return true;
        }
        if (descIdx == 1)
        {
            const u8 len = BuildStringDescriptor(board::kBoardVendorName.data(),
                                                 board::kBoardVendorName.size());
            Ep0StartTx(g_strDescBuf, len, setup.wLength);
            return true;
        }
        if (descIdx == 2)
        {
            const u8 len = BuildStringDescriptor(board::kBoardProductName.data(),
                                                 board::kBoardProductName.size());
            Ep0StartTx(g_strDescBuf, len, setup.wLength);
            return true;
        }
        if (descIdx == 3)
        {
            const u8 len =
                BuildStringDescriptor(reinterpret_cast<const char*>(g_serialStr), g_serialLen);
            Ep0StartTx(g_strDescBuf, len, setup.wLength);
            return true;
        }
    }
    // Stall Device Qualifier (0x06) and any unsupported descriptors cleanly.
    return false;
}

void HandleSetAddress(u16 wValue) noexcept
{
    const u32 addr = static_cast<u32>(wValue & 0x7Fu);
    u32 dcfg = regs::ReadReg(regs::kUsbOtgDcfgReg);
    dcfg &= ~regs::kUsbOtgDcfgDevAddrMask;
    dcfg |= (addr << regs::kUsbOtgDcfgDevAddrShift);
    regs::WriteReg(regs::kUsbOtgDcfgReg, dcfg);
    Ep0SendZlp();
}

void HandleSetConfiguration(u16 wValue) noexcept
{
    g_configuration = static_cast<u8>(wValue & 0xFF);
    if (g_configuration != 0)
    {
        ConfigureBulkEndpoints();
        g_configured = true;
        g_connected = true;
        g_txInFlight = false;
        g_outEpPaused = false;
    }
    else
    {
        g_configured = false;
    }
    Ep0SendZlp();
}

} // namespace

void HandleEp0Setup(const UsbSetupPacket& setup) noexcept
{
    if ((regs::ReadReg(regs::kUsbOtgDiepctl0Reg) & regs::kUsbOtgEpCtlEpena) == 0)
    {
        FlushTxFifo(0u);
    }

    const u8 reqType = setup.bmRequestType & 0x60;
    if (reqType != 0x00)
    {
        StallEp0();
        return;
    }

    switch (setup.bRequest)
    {
    case 0x00: // GET_STATUS
        HandleGetStatus(setup);
        break;
    case 0x01: // CLEAR_FEATURE
        HandleEndpointFeature(setup, false);
        break;
    case 0x03: // SET_FEATURE
        HandleEndpointFeature(setup, true);
        break;
    case 0x05: // SET_ADDRESS
        HandleSetAddress(setup.wValue);
        break;
    case 0x06: // GET_DESCRIPTOR
        if (!HandleGetDescriptor(setup))
        {
            StallEp0();
            return;
        }
        break;
    case 0x08: // GET_CONFIGURATION
        Ep0StartTx(&g_configuration, 1, setup.wLength);
        break;
    case 0x09: // SET_CONFIGURATION
        HandleSetConfiguration(setup.wValue);
        break;
    case 0x0A: // GET_INTERFACE
    {
        static constexpr u8 kAltZero = 0;
        Ep0StartTx(&kAltZero, 1, setup.wLength);
        break;
    }
    case 0x0B: // SET_INTERFACE
        Ep0SendZlp();
        break;
    default:
        StallEp0();
        return;
    }

    ArmEp0Out();
}
#endif

} // namespace gbx::bootloader::esp32s3::usb_internal
