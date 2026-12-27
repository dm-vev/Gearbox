/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3UsbPhy.cpp
 *
 * ESP32-S3 USB-OTG internal FSLS PHY mux switching between Charge-Only isolation
 * and active USB-OTG device mode (verified TRM addresses matching UsbFastbootDevice).
 */

#include "gbx/Hardware/Realizations/Esp32S3UsbModeController.hpp"

namespace gbx::hardware::realizations
{
namespace
{

#if defined(GEARBOX_TARGET_ESP32S3)
constexpr std::uint32_t kSystemPeripClkEn0Reg = 0x600C0018U;
constexpr std::uint32_t kSystemPeripClkEn1Reg = 0x600C001CU;
constexpr std::uint32_t kSystemPeripRstEn0Reg = 0x600C0020U;
constexpr std::uint32_t kSystemUsbClkRstBit = 1U << 23U;
constexpr std::uint32_t kSystemUsbDeviceClkBit = 1U << 10U;

constexpr std::uint32_t kGpioFuncInSelBase = 0x60004154U;
constexpr std::uint32_t kGpioInSelMatrixEn = 1U << 7U;
constexpr std::uint32_t kGpioMatrixConstOne = 0x38U;
constexpr std::uint32_t kGpioMatrixConstZero = 0x3CU;
constexpr std::uint32_t kSigUsbOtgIddigIn = 58U;
constexpr std::uint32_t kSigUsbOtgAvalidIn = 59U;
constexpr std::uint32_t kSigUsbSrpBvalidIn = 60U;
constexpr std::uint32_t kSigUsbOtgVbusvalidIn = 61U;
constexpr std::uint32_t kSigUsbSrpSessendIn = 62U;

constexpr std::uint32_t kIoMuxBase = 0x60009000U;
constexpr std::uint32_t kIoMuxFunPd = 1U << 7U;
constexpr std::uint32_t kIoMuxFunPu = 1U << 8U;
constexpr std::uint32_t kIoMuxFunDrvMask = 0x3U << 10U;
constexpr std::uint32_t kIoMuxFunDrvMax = 0x3U << 10U;

constexpr std::uint32_t kRtcCntlUsbConfReg = 0x60008120U;
constexpr std::uint32_t kRtcCntlSwUsbPhySel = 1U << 19U;
constexpr std::uint32_t kRtcCntlSwHwUsbPhySel = 1U << 20U;

constexpr std::uint32_t kUsbSerialJtagConf0Reg = 0x60038018U;
constexpr std::uint32_t kUsbSerialJtagPhySel = 1U << 0U;
constexpr std::uint32_t kUsbSerialJtagPadPullOverride = 1U << 8U;
constexpr std::uint32_t kUsbSerialJtagDpPullup = 1U << 9U;
constexpr std::uint32_t kUsbSerialJtagUsbPadEnable = 1U << 14U;
constexpr std::uint32_t kUsbSerialJtagBridgeEn = 1U << 16U;

constexpr std::uint32_t kUsbWrapOtgConfReg = 0x60039000U;
constexpr std::uint32_t kUsbWrapSrpSessendOverride = 1U << 0U;
constexpr std::uint32_t kUsbWrapSrpSessendValue = 1U << 1U;
constexpr std::uint32_t kUsbWrapPhySel = 1U << 2U;
constexpr std::uint32_t kUsbWrapDfifoForcePd = 1U << 3U;
constexpr std::uint32_t kUsbWrapPadPullOverride = 1U << 12U;
constexpr std::uint32_t kUsbWrapDpPullup = 1U << 13U;
constexpr std::uint32_t kUsbWrapDpPulldown = 1U << 14U;
constexpr std::uint32_t kUsbWrapDmPullup = 1U << 15U;
constexpr std::uint32_t kUsbWrapDmPulldown = 1U << 16U;
constexpr std::uint32_t kUsbWrapUsbPadEnable = 1U << 18U;
constexpr std::uint32_t kUsbWrapAhbClkForceOn = 1U << 19U;
constexpr std::uint32_t kUsbWrapPhyClkForceOn = 1U << 20U;
constexpr std::uint32_t kUsbWrapDfifoForcePu = 1U << 22U;
constexpr std::uint32_t kUsbWrapClkEn = 1U << 31U;

constexpr std::uint32_t kUsbOtgDctlReg = 0x60080804U;
constexpr std::uint32_t kUsbOtgDctlSftDiscon = 1U << 1U;

inline void MmioWrite(std::uint32_t addr, std::uint32_t val) noexcept
{
    *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(addr)) = val;
}
[[nodiscard]] inline std::uint32_t MmioRead(std::uint32_t addr) noexcept
{
    return *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(addr));
}
inline void MmioSet(std::uint32_t addr, std::uint32_t mask) noexcept
{
    MmioWrite(addr, MmioRead(addr) | mask);
}
inline void MmioClear(std::uint32_t addr, std::uint32_t mask) noexcept
{
    MmioWrite(addr, MmioRead(addr) & ~mask);
}
#endif

} // namespace

void Esp32S3UsbModeController::ApplyHardwarePhyMode(abstract::UsbDeviceMode mode) noexcept
{
#if defined(GEARBOX_TARGET_ESP32S3)
    const bool isolate = (mode == abstract::UsbDeviceMode::Disabled ||
                          mode == abstract::UsbDeviceMode::ChargingOnly);
    if (isolate)
    {
        if ((MmioRead(kSystemPeripClkEn0Reg) & kSystemUsbClkRstBit) != 0U)
        {
            MmioSet(kUsbOtgDctlReg, kUsbOtgDctlSftDiscon);
        }
        MmioClear(kUsbWrapOtgConfReg, kUsbWrapDpPullup | kUsbWrapDmPullup);
        MmioSet(kUsbWrapOtgConfReg, kUsbWrapPadPullOverride);
        // Keep USB-Serial/JTAG active during default ChargingOnly for logs and reflashing.
        if (mode == abstract::UsbDeviceMode::Disabled)
        {
            MmioClear(kUsbSerialJtagConf0Reg, kUsbSerialJtagDpPullup | kUsbSerialJtagUsbPadEnable);
        }
        return;
    }

    MmioSet(kSystemPeripClkEn1Reg, kSystemUsbDeviceClkBit);
    MmioClear(kUsbSerialJtagConf0Reg, kUsbSerialJtagPadPullOverride | kUsbSerialJtagDpPullup |
                                          kUsbSerialJtagUsbPadEnable | kUsbSerialJtagBridgeEn);
    MmioSet(kUsbSerialJtagConf0Reg, kUsbSerialJtagPhySel);

    MmioSet(kSystemPeripClkEn0Reg, kSystemUsbClkRstBit);
    MmioSet(kSystemPeripRstEn0Reg, kSystemUsbClkRstBit);
    MmioClear(kSystemPeripRstEn0Reg, kSystemUsbClkRstBit);

    MmioWrite(kGpioFuncInSelBase + (kSigUsbOtgIddigIn * 4U),
              kGpioInSelMatrixEn | kGpioMatrixConstOne);
    MmioWrite(kGpioFuncInSelBase + (kSigUsbOtgAvalidIn * 4U),
              kGpioInSelMatrixEn | kGpioMatrixConstZero);
    MmioWrite(kGpioFuncInSelBase + (kSigUsbSrpBvalidIn * 4U),
              kGpioInSelMatrixEn | kGpioMatrixConstOne);
    MmioWrite(kGpioFuncInSelBase + (kSigUsbOtgVbusvalidIn * 4U),
              kGpioInSelMatrixEn | kGpioMatrixConstOne);
    MmioWrite(kGpioFuncInSelBase + (kSigUsbSrpSessendIn * 4U),
              kGpioInSelMatrixEn | kGpioMatrixConstZero);

    const std::uint32_t dmMux = kIoMuxBase + 0x50U;
    const std::uint32_t dpMux = kIoMuxBase + 0x54U;
    MmioWrite(dmMux, (MmioRead(dmMux) & ~(kIoMuxFunPu | kIoMuxFunPd | kIoMuxFunDrvMask)) |
                         kIoMuxFunDrvMax);
    MmioWrite(dpMux, (MmioRead(dpMux) & ~(kIoMuxFunPu | kIoMuxFunPd | kIoMuxFunDrvMask)) |
                         kIoMuxFunDrvMax);

    MmioClear(kUsbWrapOtgConfReg, kUsbWrapPhySel | kUsbWrapSrpSessendValue | kUsbWrapDfifoForcePd |
                                      kUsbWrapPadPullOverride | kUsbWrapDpPullup |
                                      kUsbWrapDpPulldown | kUsbWrapDmPullup | kUsbWrapDmPulldown);
    MmioSet(kUsbWrapOtgConfReg, kUsbWrapSrpSessendOverride | kUsbWrapUsbPadEnable |
                                    kUsbWrapAhbClkForceOn | kUsbWrapPhyClkForceOn |
                                    kUsbWrapDfifoForcePu | kUsbWrapClkEn);
    MmioSet(kRtcCntlUsbConfReg, kRtcCntlSwHwUsbPhySel | kRtcCntlSwUsbPhySel);
    MmioClear(kUsbOtgDctlReg, kUsbOtgDctlSftDiscon);
#else
    (void)mode;
#endif
}

} // namespace gbx::hardware::realizations
