/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3UsbDwc2.hpp
 *
 * ESP32-S3 DWC2 USB-OTG (0x60080000) register definitions, 256-word DFIFO
 * allocation, descriptors, and low-level slave-FIFO MMIO transfer primitives.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero FreeRTOS, zero heap.
 *   - Total DFIFO fits ESP32-S3 256-word (1 KiB) budget:
 *     RX=112, EP0=32, EP1(MSC)=48, EP2(CDC data)=48, EP3(CDC notify)=16.
 *   - On non-Xtensa hosts all MMIO accessors compile away cleanly.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Hardware/Abstract/UsbDeviceController.hpp"

namespace gbx::hardware::realizations::usb_dwc2
{

inline constexpr std::uint32_t kBase = 0x60080000U;
inline constexpr std::uint32_t kGahbcfg = kBase + 0x008U;
inline constexpr std::uint32_t kGusbcfg = kBase + 0x00CU;
inline constexpr std::uint32_t kGrstctl = kBase + 0x010U;
inline constexpr std::uint32_t kGintsts = kBase + 0x014U;
inline constexpr std::uint32_t kGintmsk = kBase + 0x018U;
inline constexpr std::uint32_t kGrxstsp = kBase + 0x020U;
inline constexpr std::uint32_t kGrxfsiz = kBase + 0x024U;
inline constexpr std::uint32_t kGnptxfsiz = kBase + 0x028U;
inline constexpr std::uint32_t kDieptxf1 = kBase + 0x104U;
inline constexpr std::uint32_t kDieptxf2 = kBase + 0x108U;
inline constexpr std::uint32_t kDieptxf3 = kBase + 0x10CU;
inline constexpr std::uint32_t kDcfg = kBase + 0x800U;
inline constexpr std::uint32_t kDctl = kBase + 0x804U;
inline constexpr std::uint32_t kDiepmsk = kBase + 0x810U;
inline constexpr std::uint32_t kDoepmsk = kBase + 0x814U;
inline constexpr std::uint32_t kDaint = kBase + 0x818U;
inline constexpr std::uint32_t kDaintmsk = kBase + 0x81CU;
inline constexpr std::uint32_t kPcgcctl = kBase + 0xE00U;

inline constexpr std::uint32_t kMps = 64U;
inline constexpr std::uint32_t kDctlSftDiscon = 1U << 1U;
inline constexpr std::uint32_t kAddrMask = 0x7FU << 4U;
inline constexpr std::uint32_t kIntRxflvl = 1U << 4U;
inline constexpr std::uint32_t kIntUsbrst = 1U << 12U;
inline constexpr std::uint32_t kIntEnumDone = 1U << 13U;
inline constexpr std::uint32_t kIntIep = 1U << 18U;
inline constexpr std::uint32_t kIntOep = 1U << 19U;
inline constexpr std::uint32_t kIntMask =
    kIntRxflvl | kIntUsbrst | kIntEnumDone | kIntIep | kIntOep;
inline constexpr std::uint32_t kEpXferCompl = 1U << 0U;
inline constexpr std::uint32_t kEpSetup = 1U << 3U;
inline constexpr std::uint32_t kCtlAct = 1U << 15U;
inline constexpr std::uint32_t kCtlStall = 1U << 21U;
inline constexpr std::uint32_t kCtlCnak = 1U << 26U;
inline constexpr std::uint32_t kCtlSnak = 1U << 27U;
inline constexpr std::uint32_t kCtlD0 = 1U << 28U;
inline constexpr std::uint32_t kCtlEn = 1U << 31U;

[[nodiscard]] constexpr std::uint32_t DiepCtl(std::uint8_t ep) noexcept
{
    return kBase + 0x900U + (static_cast<std::uint32_t>(ep) * 0x20U);
}
[[nodiscard]] constexpr std::uint32_t DiepInt(std::uint8_t ep) noexcept
{
    return kBase + 0x908U + (static_cast<std::uint32_t>(ep) * 0x20U);
}
[[nodiscard]] constexpr std::uint32_t DiepTsiz(std::uint8_t ep) noexcept
{
    return kBase + 0x910U + (static_cast<std::uint32_t>(ep) * 0x20U);
}
[[nodiscard]] constexpr std::uint32_t DoepCtl(std::uint8_t ep) noexcept
{
    return kBase + 0xB00U + (static_cast<std::uint32_t>(ep) * 0x20U);
}
[[nodiscard]] constexpr std::uint32_t DoepInt(std::uint8_t ep) noexcept
{
    return kBase + 0xB08U + (static_cast<std::uint32_t>(ep) * 0x20U);
}
[[nodiscard]] constexpr std::uint32_t DoepTsiz(std::uint8_t ep) noexcept
{
    return kBase + 0xB10U + (static_cast<std::uint32_t>(ep) * 0x20U);
}
[[nodiscard]] constexpr std::uint32_t FifoReg(std::uint8_t ep) noexcept
{
    return kBase + 0x1000U + (static_cast<std::uint32_t>(ep) * 0x1000U);
}

inline constexpr std::uint8_t kMscCfgDesc[32]{
    9U,  0x02U, 32U, 0U,    1U,    1U,    0U,    0x80U, 50U,   9U,    0x04U,
    0U,  0U,    2U,  0x08U, 0x06U, 0x50U, 0U,    7U,    0x05U, 0x01U, 0x02U,
    64U, 0U,    0U,  7U,    0x05U, 0x81U, 0x02U, 64U,   0U,    0U,
};

inline constexpr std::uint8_t kCdcFuncDesc[35]{
    9U,    0x04U, 0U, 0U,    1U,    0x02U, 0x02U, 0x01U, 0U,    5U,    0x24U, 0x00U,
    0x10U, 0x01U, 5U, 0x24U, 0x01U, 0x00U, 1U,    4U,    0x24U, 0x02U, 0x02U, 5U,
    0x24U, 0x06U, 0U, 1U,    7U,    0x05U, 0x83U, 0x03U, 16U,   0U,    16U,
};

inline constexpr std::uint8_t kCdcDataDesc[23]{
    9U, 0x04U, 1U, 0U, 2U, 0x0AU, 0U,    0U, 0U,  7U, 0x05U, 0x02U,
    2U, 64U,   0U, 0U, 7U, 0x05U, 0x82U, 2U, 64U, 0U, 0U,
};

inline constexpr std::uint8_t kLangIdDesc[4]{4U, 0x03U, 0x09U, 0x04U};

[[nodiscard]] inline std::uint8_t BuildStringDescriptor(std::uint8_t idx,
                                                        std::span<std::uint8_t, 64U> out) noexcept
{
    const char* s = (idx == 1U) ? "Gearbox6" : ((idx == 2U) ? "T-Deck USB" : "GBX-OS0");
    std::size_t n = 0U;
    for (; s[n] != '\0' && (2U + n * 2U + 1U) < out.size(); ++n)
    {
        out[2U + n * 2U] = static_cast<std::uint8_t>(s[n]);
        out[3U + n * 2U] = 0U;
    }
    out[0] = static_cast<std::uint8_t>(2U + n * 2U);
    out[1] = 0x03U;
    return out[0];
}

inline void WriteDeviceDescriptor(abstract::UsbDeviceMode mode, std::uint16_t vid,
                                  std::uint16_t pidCdc, std::uint16_t pidMsc, std::uint16_t pidComp,
                                  std::span<std::uint8_t, 18U> out) noexcept
{
    std::memset(out.data(), 0, out.size());
    out[0] = 18U;
    out[1] = 1U;
    out[3] = 2U;
    out[7] = 64U;
    foundation::write_little_endian_u16(out.data() + 8U, vid);
    const std::uint16_t pid =
        (mode == abstract::UsbDeviceMode::MassStorageBlockBridge)
            ? pidMsc
            : ((mode == abstract::UsbDeviceMode::CompositeConsoleMassStorage) ? pidComp : pidCdc);
    if (mode == abstract::UsbDeviceMode::CompositeConsoleMassStorage)
    {
        out[4] = 0xEFU;
        out[5] = 0x02U;
        out[6] = 0x01U;
    }
    else if (mode == abstract::UsbDeviceMode::CdcAcmSerial)
    {
        out[4] = 0x02U;
    }
    foundation::write_little_endian_u16(out.data() + 10U, pid);
    out[13] = 1U;
    out[14] = 1U;
    out[15] = 2U;
    out[16] = 3U;
    out[17] = 1U;
}

[[nodiscard]] inline std::size_t WriteConfigurationDescriptor(abstract::UsbDeviceMode mode,
                                                              std::span<std::uint8_t> out) noexcept
{
    if (mode == abstract::UsbDeviceMode::MassStorageBlockBridge && out.size() >= 32U)
    {
        std::memcpy(out.data(), kMscCfgDesc, 32U);
        return 32U;
    }
    if (mode == abstract::UsbDeviceMode::CdcAcmSerial && out.size() >= 67U)
    {
        const std::uint8_t hdr[9]{9, 2, 67, 0, 2, 1, 0, 0x80, 50};
        std::memcpy(out.data(), hdr, 9U);
        std::memcpy(out.data() + 9U, kCdcFuncDesc, 35U);
        std::memcpy(out.data() + 44U, kCdcDataDesc, 23U);
        return 67U;
    }
    if (mode == abstract::UsbDeviceMode::CompositeConsoleMassStorage && out.size() >= 98U)
    {
        const std::uint8_t hdr[9]{9, 2, 98, 0, 3, 1, 0, 0x80, 50};
        const std::uint8_t iad[8]{8, 11, 1, 2, 2, 2, 1, 0};
        std::memcpy(out.data(), hdr, 9U);
        std::memcpy(out.data() + 9U, kMscCfgDesc + 9U, 23U);
        std::memcpy(out.data() + 32U, iad, 8U);
        std::memcpy(out.data() + 40U, kCdcFuncDesc, 35U);
        out[42] = 1U;
        out[58] = 2U;
        out[66] = 1U;
        out[67] = 2U;
        std::memcpy(out.data() + 75U, kCdcDataDesc, 23U);
        out[77] = 2U;
        return 98U;
    }
    return 0U;
}

#if defined(__XTENSA__)
[[nodiscard]] inline std::uint32_t Rd(std::uint32_t a) noexcept
{
    return *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(a));
}
inline void Wr(std::uint32_t a, std::uint32_t v) noexcept
{
    *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(a)) = v;
}
inline void Set(std::uint32_t a, std::uint32_t m) noexcept
{
    Wr(a, Rd(a) | m);
}
inline void Clr(std::uint32_t a, std::uint32_t m) noexcept
{
    Wr(a, Rd(a) & ~m);
}
inline void WaitBit(std::uint32_t r, std::uint32_t m, bool wantSet, std::uint32_t max) noexcept
{
    for (std::uint32_t i = 0U; i < max && ((Rd(r) & m) != 0U) != wantSet; ++i)
    {
    }
}
inline void FlushFifos() noexcept
{
    WaitBit(kGrstctl, 1U << 31U, true, 100000U);
    Wr(kGrstctl, (0x10U << 6U) | (1U << 5U));
    WaitBit(kGrstctl, 1U << 5U, false, 20000U);
    Wr(kGrstctl, 1U << 4U);
    WaitBit(kGrstctl, 1U << 4U, false, 20000U);
}
inline void WrFifo(std::uint8_t ep, const std::uint8_t* p, std::size_t n) noexcept
{
    const std::uint32_t r = FifoReg(ep);
    for (std::size_t o = 0U; o < n; o += 4U)
    {
        std::uint32_t w = 0U;
        for (std::size_t b = 0U; b < 4U && (o + b) < n; ++b)
        {
            w |= static_cast<std::uint32_t>(p[o + b]) << (b * 8U);
        }
        Wr(r, w);
    }
}
inline void RdFifo(std::uint8_t* dst, std::size_t n) noexcept
{
    const std::uint32_t r = FifoReg(0U);
    for (std::size_t o = 0U; o < n; o += 4U)
    {
        const std::uint32_t w = Rd(r);
        for (std::size_t b = 0U; dst != nullptr && b < 4U && (o + b) < n; ++b)
        {
            dst[o + b] = static_cast<std::uint8_t>((w >> (b * 8U)) & 0xFFU);
        }
    }
}
inline void ArmOut(std::uint8_t ep) noexcept
{
    Wr(DoepTsiz(ep), ((ep == 0U) ? (3U << 29U) : 0U) | (1U << 19U) | kMps);
    Wr(DoepCtl(ep), (ep == 0U) ? (kCtlEn | kCtlCnak) : (Rd(DoepCtl(ep)) | kCtlEn | kCtlCnak));
}
inline void SendIn(std::uint8_t ep, const std::uint8_t* p, std::size_t n) noexcept
{
    Wr(DiepTsiz(ep), (1U << 19U) | static_cast<std::uint32_t>(n & 0x7FU));
    Wr(DiepCtl(ep), (ep == 0U) ? (kCtlEn | kCtlSnak) : (Rd(DiepCtl(ep)) | kCtlEn | kCtlSnak));
    if (n > 0U && p != nullptr)
    {
        WrFifo(ep, p, n);
    }
    Wr(DiepCtl(ep), (ep == 0U) ? (kCtlEn | kCtlCnak) : (Rd(DiepCtl(ep)) | kCtlCnak));
}
inline void InitCore() noexcept
{
    Wr(kPcgcctl, 0U);
    Set(kDctl, kDctlSftDiscon);
    WaitBit(kGrstctl, 1U << 31U, true, 100000U);
    Wr(kGrstctl, 1U);
    WaitBit(kGrstctl, 1U, false, 200000U);
    WaitBit(kGrstctl, 1U << 31U, true, 100000U);
    Wr(kGusbcfg,
       (Rd(kGusbcfg) & ~((1U << 29U) | (0xFU << 10U))) | (1U << 30U) | (1U << 6U) | (9U << 10U));
    Wr(kGahbcfg, 1U);
    Wr(kDcfg, 3U);
    Wr(kGrxfsiz, 112U);
    Wr(kGnptxfsiz, (32U << 16U) | 112U);
    Wr(kDieptxf1, (48U << 16U) | 144U);
    Wr(kDieptxf2, (48U << 16U) | 192U);
    Wr(kDieptxf3, (16U << 16U) | 240U);
    FlushFifos();
    Wr(kGintsts, 0xFFFFFFFFU);
    Wr(kDiepmsk, kEpXferCompl);
    Wr(kDoepmsk, kEpXferCompl | kEpSetup);
    Wr(kDaintmsk, (1U << 0U) | (1U << 16U));
    Wr(kGintmsk, kIntMask);
    ArmOut(0U);
    Clr(kDctl, kDctlSftDiscon);
}
inline void ConfigureBulkEp(std::uint8_t ep) noexcept
{
    Wr(DiepCtl(ep),
       kMps | kCtlAct | (2U << 18U) | (static_cast<std::uint32_t>(ep) << 22U) | kCtlD0 | kCtlSnak);
    Wr(DoepCtl(ep), kMps | kCtlAct | (2U << 18U) | kCtlD0);
    ArmOut(ep);
}
inline void ResetBulkEps() noexcept
{
    Wr(kDcfg, Rd(kDcfg) & ~kAddrMask);
    FlushFifos();
    for (std::uint8_t ep : {std::uint8_t{1U}, std::uint8_t{2U}})
    {
        Clr(DiepCtl(ep), kCtlStall | kCtlAct);
        Clr(DoepCtl(ep), kCtlStall | kCtlAct);
    }
    Wr(kDaintmsk, (1U << 0U) | (1U << 16U));
    ArmOut(0U);
}
#endif

} // namespace gbx::hardware::realizations::usb_dwc2
