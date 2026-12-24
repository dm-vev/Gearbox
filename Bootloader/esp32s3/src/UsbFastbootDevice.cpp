#include "gbx/Bootloader/Esp32S3/UsbFastbootDevice.hpp"

#include <cstring>

#include "gbx/Bootloader/Esp32S3/BoardConfig.hpp"
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/Registers.hpp"
#include "gbx/Bootloader/Esp32S3/RomApi.hpp"
#include "gbx/Bootloader/FastbootProtocol.hpp"

namespace gbx::bootloader::esp32s3
{
namespace
{

constexpr u16 kEp0Mps = 64;
constexpr usize kRxRingCapacity = 4096;

struct UsbSetupPacket
{
    u8 bmRequestType;
    u8 bRequest;
    u16 wValue;
    u16 wIndex;
    u16 wLength;
} __attribute__((packed));

static_assert(sizeof(UsbSetupPacket) == 8);

constexpr u8 kDeviceDescriptor[18] = {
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

constexpr u8 kConfigDescriptor[32] = {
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

constexpr u8 kLangIdDescriptor[4] = {4, 0x03, 0x09, 0x04};

u8 g_strDescBuf[64];
u8 g_ep0Status[2] = {0x00, 0x00}; // Single-context polled EP0 GET_STATUS buffer.
u8 g_serialStr[24];
usize g_serialLen = 0;

u8 g_rxRing[kRxRingCapacity];
volatile usize g_rxHead = 0;
volatile usize g_rxTail = 0;
volatile bool g_outEpPaused = false;

constexpr usize kTxQueueCapacity = 40;

struct TxPacket
{
    u8 data[kFastbootBulkMaxPacket];
    u8 len;
};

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
#endif

usize RxCount() noexcept
{
    return (g_rxHead + kRxRingCapacity - g_rxTail) % kRxRingCapacity;
}

usize RxFree() noexcept
{
    return (kRxRingCapacity - 1) - RxCount();
}

usize TxQueued() noexcept
{
    return (g_txHead + kTxQueueCapacity - g_txTail) % kTxQueueCapacity;
}

usize TxFreeSlots() noexcept
{
    return (kTxQueueCapacity - 1) - TxQueued();
}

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
constexpr u32 kHandledGintMask = regs::kUsbOtgGintRxflvl | regs::kUsbOtgGintUsbrst |
                                 regs::kUsbOtgGintEnumDone | regs::kUsbOtgGintIepInt |
                                 regs::kUsbOtgGintOepInt;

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
    {
        g_ep0Status[0] = ((setup.bmRequestType & 0x1F) == 0) ? 0x01 : 0x00;
        g_ep0Status[1] = 0x00;
        if ((setup.bmRequestType & 0x1F) == 2)
        {
            const u8 ep = static_cast<u8>(setup.wIndex & 0xFF);
            if (ep == kFastbootBulkInEndpoint)
            {
                g_ep0Status[0] = (regs::ReadReg(regs::kUsbOtgDiepctl1Reg) & regs::kUsbOtgEpCtlStall)
                                     ? 0x01
                                     : 0x00;
            }
            else if (ep == kFastbootBulkOutEndpoint)
            {
                g_ep0Status[0] = (regs::ReadReg(regs::kUsbOtgDoepctl1Reg) & regs::kUsbOtgEpCtlStall)
                                     ? 0x01
                                     : 0x00;
            }
        }
        Ep0StartTx(g_ep0Status, sizeof(g_ep0Status), setup.wLength);
        break;
    }
    case 0x01: // CLEAR_FEATURE
    {
        if ((setup.bmRequestType & 0x1F) == 2 && setup.wValue == 0)
        {
            const u8 ep = static_cast<u8>(setup.wIndex & 0xFF);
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
        Ep0SendZlp();
        break;
    }
    case 0x03: // SET_FEATURE
    {
        if ((setup.bmRequestType & 0x1F) == 2 && setup.wValue == 0)
        {
            const u8 ep = static_cast<u8>(setup.wIndex & 0xFF);
            if (ep == kFastbootBulkInEndpoint)
            {
                regs::SetBits(regs::kUsbOtgDiepctl1Reg, regs::kUsbOtgEpCtlStall);
            }
            else if (ep == kFastbootBulkOutEndpoint)
            {
                regs::SetBits(regs::kUsbOtgDoepctl1Reg, regs::kUsbOtgEpCtlStall);
            }
        }
        Ep0SendZlp();
        break;
    }
    case 0x05: // SET_ADDRESS
    {
        const u32 addr = static_cast<u32>(setup.wValue & 0x7Fu);
        u32 dcfg = regs::ReadReg(regs::kUsbOtgDcfgReg);
        dcfg &= ~regs::kUsbOtgDcfgDevAddrMask;
        dcfg |= (addr << regs::kUsbOtgDcfgDevAddrShift);
        regs::WriteReg(regs::kUsbOtgDcfgReg, dcfg);
        Ep0SendZlp();
        break;
    }
    case 0x06: // GET_DESCRIPTOR
    {
        const u8 descType = static_cast<u8>(setup.wValue >> 8);
        const u8 descIdx = static_cast<u8>(setup.wValue & 0xFF);

        if (descType == 0x01)
        {
            Ep0StartTx(kDeviceDescriptor, sizeof(kDeviceDescriptor), setup.wLength);
        }
        else if (descType == 0x02)
        {
            Ep0StartTx(kConfigDescriptor, sizeof(kConfigDescriptor), setup.wLength);
        }
        else if (descType == 0x03)
        {
            if (descIdx == 0)
            {
                Ep0StartTx(kLangIdDescriptor, sizeof(kLangIdDescriptor), setup.wLength);
            }
            else if (descIdx == 1)
            {
                const u8 len = BuildStringDescriptor(board::kBoardVendorName.data(),
                                                     board::kBoardVendorName.size());
                Ep0StartTx(g_strDescBuf, len, setup.wLength);
            }
            else if (descIdx == 2)
            {
                const u8 len = BuildStringDescriptor(board::kBoardProductName.data(),
                                                     board::kBoardProductName.size());
                Ep0StartTx(g_strDescBuf, len, setup.wLength);
            }
            else if (descIdx == 3)
            {
                const u8 len =
                    BuildStringDescriptor(reinterpret_cast<const char*>(g_serialStr), g_serialLen);
                Ep0StartTx(g_strDescBuf, len, setup.wLength);
            }
            else
            {
                StallEp0();
                return;
            }
        }
        else
        {
            // Stall Device Qualifier (0x06) and any unsupported descriptors cleanly.
            StallEp0();
            return;
        }
        break;
    }
    case 0x08: // GET_CONFIGURATION
    {
        Ep0StartTx(&g_configuration, 1, setup.wLength);
        break;
    }
    case 0x09: // SET_CONFIGURATION
    {
        g_configuration = static_cast<u8>(setup.wValue & 0xFF);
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
        break;
    }
    case 0x0A: // GET_INTERFACE
    {
        static constexpr u8 kAltZero = 0;
        Ep0StartTx(&kAltZero, 1, setup.wLength);
        break;
    }
    case 0x0B: // SET_INTERFACE
    {
        Ep0SendZlp();
        break;
    }
    default:
    {
        StallEp0();
        return;
    }
    }

    ArmEp0Out();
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

void InitDwc2Core() noexcept
{
    HardwareBringup& hw = HardwareBringup::Instance();

    regs::WriteReg(regs::kUsbOtgPcgcctlReg, 0);
    regs::SetBits(regs::kUsbOtgDctlReg, regs::kUsbOtgDctlSftDiscon);

    WaitAhbIdle();
    regs::WriteReg(regs::kUsbOtgGrstctlReg, regs::kUsbOtgGrstctlCsftRst);
    u32 spins = 200000;
    while ((regs::ReadReg(regs::kUsbOtgGrstctlReg) & regs::kUsbOtgGrstctlCsftRst) != 0)
    {
        if (--spins == 0)
        {
            break;
        }
    }
    WaitAhbIdle();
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

    FlushTxFifo(0x10u);
    FlushRxFifo();

    regs::WriteReg(regs::kUsbOtgGintstsReg, 0xFFFFFFFFu);
    regs::WriteReg(regs::kUsbOtgDiepint0Reg, 0xFFFFFFFFu);
    regs::WriteReg(regs::kUsbOtgDiepint1Reg, 0xFFFFFFFFu);
    regs::WriteReg(regs::kUsbOtgDoepint0Reg, 0xFFFFFFFFu);
    regs::WriteReg(regs::kUsbOtgDoepint1Reg, 0xFFFFFFFFu);

    regs::WriteReg(regs::kUsbOtgDiepmskReg, regs::kUsbOtgEpIntXferCompl);
    regs::WriteReg(regs::kUsbOtgDoepmskReg, regs::kUsbOtgEpIntXferCompl | regs::kUsbOtgEpIntSetup);
    regs::WriteReg(regs::kUsbOtgDaintmskReg, (1u << 0) | (1u << 16));
    regs::WriteReg(regs::kUsbOtgGintmskReg, kHandledGintMask);

    ArmEp0Out();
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

    g_serialLen = (serialNumber.size() > (sizeof(g_serialStr) - 1)) ? (sizeof(g_serialStr) - 1)
                                                                    : serialNumber.size();
    if (g_serialLen > 0)
    {
        std::memcpy(g_serialStr, serialNumber.data(), g_serialLen);
    }
    g_serialStr[g_serialLen] = '\0';

    g_rxHead = 0;
    g_rxTail = 0;
    g_txHead = 0;
    g_txTail = 0;
    g_outEpPaused = false;
    g_txInFlight = false;
    g_configuration = 0;
    g_connected = false;
    g_configured = false;

    SwitchPhyToOtg();

#if defined(__XTENSA__)
    g_setupPending = false;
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
        const u32 gintsts = regs::ReadReg(regs::kUsbOtgGintstsReg) & kHandledGintMask;
        if (gintsts == 0)
        {
            break;
        }

        if ((gintsts & regs::kUsbOtgGintRxflvl) != 0)
        {
            HandleRxFifo();
        }

        if ((gintsts & regs::kUsbOtgGintUsbrst) != 0)
        {
            regs::WriteReg(regs::kUsbOtgGintstsReg, regs::kUsbOtgGintUsbrst);
            HandleUsbReset();
        }

        if ((gintsts & regs::kUsbOtgGintEnumDone) != 0)
        {
            regs::WriteReg(regs::kUsbOtgGintstsReg, regs::kUsbOtgGintEnumDone);
            ArmEp0Out();
        }

        if ((gintsts & regs::kUsbOtgGintOepInt) != 0)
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

        if ((gintsts & regs::kUsbOtgGintIepInt) != 0)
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
    }

    if (g_outEpPaused && RxFree() >= kFastbootBulkMaxPacket)
    {
        g_outEpPaused = false;
        ArmBulkOut();
    }
    KickBulkIn();
#endif
}

usize UsbFastbootDevice::AvailableBytes() noexcept
{
    Poll();
    return RxCount();
}

usize UsbFastbootDevice::Read(u8* dst, usize maxLen) noexcept
{
    Poll();
    if (dst == nullptr || maxLen == 0)
    {
        return 0;
    }

    usize count = 0;
    while (count < maxLen && g_rxTail != g_rxHead)
    {
        dst[count++] = g_rxRing[g_rxTail];
        g_rxTail = (g_rxTail + 1) % kRxRingCapacity;
    }

#if defined(__XTENSA__)
    if (g_outEpPaused && RxFree() >= kFastbootBulkMaxPacket)
    {
        g_outEpPaused = false;
        ArmBulkOut();
    }
#endif

    return count;
}

usize UsbFastbootDevice::Write(const u8* src, usize len) noexcept
{
    Poll();
    if (src == nullptr || len == 0 || !g_configured)
    {
        return 0;
    }

    HardwareBringup& hw = HardwareBringup::Instance();
    const u32 startMs = hw.MonotonicMs();
    usize written = 0;

    while (written < len)
    {
        while (TxFreeSlots() == 0)
        {
            if (!g_configured || (hw.MonotonicMs() - startMs) >= 500u)
            {
                return written;
            }
            hw.FeedWatchdog();
            Poll();
        }

        const usize remaining = len - written;
        const usize chunk =
            (remaining > kFastbootBulkMaxPacket) ? kFastbootBulkMaxPacket : remaining;
        TxPacket& slot = g_txQueue[g_txHead];
        std::memcpy(slot.data, src + written, chunk);
        slot.len = static_cast<u8>(chunk);
        g_txHead = (g_txHead + 1) % kTxQueueCapacity;
        written += chunk;

#if defined(__XTENSA__)
        KickBulkIn();
#endif
    }

    return written;
}

bool UsbFastbootDevice::IsConnected() noexcept
{
    Poll();
    return g_configured || g_connected;
}

} // namespace gbx::bootloader::esp32s3
