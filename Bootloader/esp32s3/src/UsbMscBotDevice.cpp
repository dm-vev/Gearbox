/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0, ESP32-S3)
 * Module: GbxBootloaderEsp32S3Drivers
 * File:   UsbMscBotDevice.cpp
 *
 * Implementation of Recovery USB Mass Storage BOT device directly atop the
 * ESP32-S3 ROM DWC2 `usb_dc_*` controller APIs with internal FSLS PHY mux
 * handoff from USB-Serial/JTAG and complete Standard USB EP0 enumeration.
 */

#include "gbx/Bootloader/Esp32S3/UsbMscBotDevice.hpp"

#include <array>
#include <cstring>

#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/Registers.hpp"
#include "gbx/Bootloader/Esp32S3/RomApi.hpp"

namespace gbx::bootloader::esp32s3
{
namespace
{

constexpr u8 kMscDevDesc[18]{
    18U,   0x01U, 0x00U, 0x02U, 0x00U, 0x00U, 0x00U, 64U, 0x3AU,
    0x30U, 0x02U, 0x40U, 0x00U, 0x01U, 1U,    2U,    3U,  1U,
};
constexpr u8 kMscCfgDesc[32]{
    9U,  0x02U, 32U, 0U,    1U,    1U,    0U,    0x80U, 50U,   9U,    0x04U,
    0U,  0U,    2U,  0x08U, 0x06U, 0x50U, 0U,    7U,    0x05U, 0x01U, 0x02U,
    64U, 0U,    0U,  7U,    0x05U, 0x81U, 0x02U, 64U,   0U,    0U,
};
constexpr u8 kLangIdDesc[4]{4U, 0x03U, 0x09U, 0x04U};

UsbMscBotEngine* g_activeEngine = nullptr;
bool g_mscConfigured = false;
std::array<u8, 64U> g_epOutBuf{};
std::array<u8, 64U> g_epInBuf{};

#if defined(__XTENSA__)
void SwitchPhyToUsbOtg() noexcept
{
    HardwareBringup& hw = HardwareBringup::Instance();
    hw.SetUsbSerialEnabled(false);
    regs::SetBits(regs::kSystemPeripClkEn1Reg, regs::kSystemUsbDeviceClkEn);
    regs::ClearBits(regs::kUsbSerialJtagConf0Reg,
                    regs::kUsbSerialJtagPadPullOverride | regs::kUsbSerialJtagDpPullup |
                        regs::kUsbSerialJtagUsbPadEnable | regs::kUsbSerialJtagBridgeEn);
    regs::SetBits(regs::kUsbSerialJtagConf0Reg, regs::kUsbSerialJtagPhySel);
    hw.DelayUs(20000U);
    regs::SetBits(regs::kSystemPeripClkEn0Reg, regs::kSystemUsbClkEn);
    regs::SetBits(regs::kSystemPeripRstEn0Reg, regs::kSystemUsbRst);
    regs::ClearBits(regs::kSystemPeripRstEn0Reg, regs::kSystemUsbRst);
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
    const u32 dmMux = regs::IoMuxRegForGpio(regs::kPinUsbDm);
    const u32 dpMux = regs::IoMuxRegForGpio(regs::kPinUsbDp);
    regs::ClearBits(dmMux, regs::kIoMuxFunPu | regs::kIoMuxFunPd | regs::kIoMuxFunDrvMask);
    regs::SetBits(dmMux, 3U << regs::kIoMuxFunDrvShift);
    regs::ClearBits(dpMux, regs::kIoMuxFunPu | regs::kIoMuxFunPd | regs::kIoMuxFunDrvMask);
    regs::SetBits(dpMux, 3U << regs::kIoMuxFunDrvShift);
    gpio_pad_unhold(regs::kPinUsbDm);
    gpio_pad_unhold(regs::kPinUsbDp);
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
    hw.DelayUs(2000U);
}

void Ep0WriteClipped(const u8* data, u32 avail, u16 reqLen) noexcept
{
    const u32 n = (reqLen < avail) ? static_cast<u32>(reqLen) : avail;
    u32 sent = 0U;
    if (usb_dc_ep_write(0x80U, data, n, &sent) != 0 || sent != n)
        g_activeEngine = nullptr;
}

void HandleGetDescriptor(u8 descType, u8 descIdx, u16 wLength) noexcept
{
    if (descType == 0x01U)
    {
        Ep0WriteClipped(kMscDevDesc, sizeof(kMscDevDesc), wLength);
        return;
    }
    if (descType == 0x02U)
    {
        Ep0WriteClipped(kMscCfgDesc, sizeof(kMscCfgDesc), wLength);
        return;
    }
    if (descType == 0x03U)
    {
        if (descIdx == 0U)
        {
            Ep0WriteClipped(kLangIdDesc, sizeof(kLangIdDesc), wLength);
            return;
        }
        const char* str =
            (descIdx == 1U) ? "Gearbox6" : ((descIdx == 2U) ? "T-Deck Recovery MSC" : "GBX-REC0");
        const u32 slen = static_cast<u32>(std::strlen(str));
        u8 buf[64]{static_cast<u8>(2U + slen * 2U), 0x03U};
        for (u32 i = 0U; i < slen && (2U + i * 2U + 1U) < sizeof(buf); ++i)
        {
            buf[2U + i * 2U] = static_cast<u8>(str[i]);
            buf[3U + i * 2U] = 0U;
        }
        Ep0WriteClipped(buf, 2U + slen * 2U, wLength);
        return;
    }
    (void)usb_dc_ep_set_stall(0x80U);
}

void HandleStatusCallback(RomUsbDcStatusCode code, u8*) noexcept
{
    if (code == RomUsbDcStatusCode::Reset)
    {
        g_mscConfigured = false;
        if (g_activeEngine != nullptr)
        {
            g_activeEngine->Reset();
        }
    }
    else if (code == RomUsbDcStatusCode::Configured)
    {
        g_mscConfigured = true;
    }
    else if (code == RomUsbDcStatusCode::Disconnected)
    {
        g_mscConfigured = false;
    }
}

void HandleBulkOutCallback(u8 ep, RomUsbDcEpCbStatusCode status) noexcept
{
    if (status != RomUsbDcEpCbStatusCode::DataOut || g_activeEngine == nullptr)
    {
        return;
    }
    u32 readLen = 0U;
    if (usb_dc_ep_read_wait(ep, g_epOutBuf.data(), static_cast<u32>(g_epOutBuf.size()), &readLen) ==
            0 &&
        readLen > 0U)
    {
        if (g_activeEngine->Phase() == MscBotPhase::AwaitCbw && readLen == kMscCbwBytes)
        {
            if (!g_activeEngine->HandleCbw({g_epOutBuf.data(), readLen}))
                g_activeEngine = nullptr;
        }
        else if (g_activeEngine->Phase() == MscBotPhase::DataOut)
        {
            if (g_activeEngine->WriteDataOut({g_epOutBuf.data(), readLen}) != readLen &&
                g_activeEngine->Phase() != MscBotPhase::SendCsw)
                g_activeEngine = nullptr;
        }
    }
    (void)usb_dc_ep_read_continue(ep);
}

void PumpBulkIn() noexcept
{
    if (!g_mscConfigured || g_activeEngine == nullptr)
    {
        return;
    }
    const MscBotPhase phase = g_activeEngine->Phase();
    if ((phase != MscBotPhase::DataIn && phase != MscBotPhase::SendCsw) ||
        usb_dc_ep_write_would_block(UsbMscBotDevice::kEpInAddr) != 0)
    {
        return;
    }
    const usize len = g_activeEngine->ReadDataIn(g_epInBuf);
    if (len > 0U)
    {
        u32 written = 0U;
        if (usb_dc_ep_write(UsbMscBotDevice::kEpInAddr, g_epInBuf.data(), static_cast<u32>(len),
                            &written) != 0 ||
            written != len)
            g_activeEngine = nullptr;
    }
}

void HandleBulkInCallback(u8, RomUsbDcEpCbStatusCode status) noexcept
{
    if (status == RomUsbDcEpCbStatusCode::DataIn)
    {
        PumpBulkIn();
    }
}

void HandleEp0Callback(u8 ep, RomUsbDcEpCbStatusCode status) noexcept
{
    if (status != RomUsbDcEpCbStatusCode::Setup)
    {
        return;
    }
    u8 setup[8]{};
    u32 got = 0U;
    if (usb_dc_ep_read_wait(ep, setup, sizeof(setup), &got) != 0 || got != 8U)
    {
        return;
    }
    const u8 bmReq = setup[0];
    const u8 bReq = setup[1];
    const u16 wVal = static_cast<u16>(setup[2] | (setup[3] << 8U));
    const u16 wLen = static_cast<u16>(setup[6] | (setup[7] << 8U));
    if ((bmReq & 0x60U) == 0x00U)
    {
        if (bReq == 0x06U)
        {
            HandleGetDescriptor(static_cast<u8>(wVal >> 8U), static_cast<u8>(wVal & 0xFFU), wLen);
        }
        else if (bReq == 0x05U)
        {
            (void)usb_dc_set_address(static_cast<u8>(wVal & 0x7FU));
            Ep0WriteClipped(nullptr, 0U, 0U);
        }
        else if (bReq == 0x09U)
        {
            g_mscConfigured = ((wVal & 0xFFU) != 0U);
            if (g_mscConfigured)
            {
                if (usb_dc_ep_enable(UsbMscBotDevice::kEpOutAddr) != 0 ||
                    usb_dc_ep_enable(UsbMscBotDevice::kEpInAddr) != 0)
                {
                    g_activeEngine = nullptr;
                    return;
                }
            }
            Ep0WriteClipped(nullptr, 0U, 0U);
        }
        else if (bReq == 0x00U)
        {
            const u8 zero2[2]{0U, 0U};
            Ep0WriteClipped(zero2, 2U, wLen);
        }
        else if (bReq == 0x01U && (bmReq & 0x1FU) == 0x02U)
        {
            (void)usb_dc_ep_clear_stall(setup[4]);
            Ep0WriteClipped(nullptr, 0U, 0U);
        }
    }
    else if ((bmReq & 0x60U) == 0x20U)
    {
        if (bReq == 0xFEU)
        {
            const u8 maxLun = 0U;
            Ep0WriteClipped(&maxLun, 1U, wLen);
        }
        else if (bReq == 0xFFU && g_activeEngine != nullptr)
        {
            g_activeEngine->Reset();
            Ep0WriteClipped(nullptr, 0U, 0U);
        }
    }
    (void)usb_dc_ep_read_continue(ep);
}
#endif

} // namespace

UsbMscBotDevice::UsbMscBotDevice(IMassStorageBlockDevice& blockDev,
                                 std::span<u8, kMscSectorBytes> sectorBuffer) noexcept
    : m_engine(blockDev, sectorBuffer)
{
}

bool UsbMscBotDevice::Start() noexcept
{
    if (m_active)
        return true;
    g_activeEngine = &m_engine;
    m_engine.Reset();
    g_mscConfigured = false;
#if defined(__XTENSA__)
    SwitchPhyToUsbOtg();
    if (chip_usb_dw_init() != 0)
    {
        g_activeEngine = nullptr;
        return false;
    }
    const RomUsbDcEpCfgData ep0Out{0x00U, kBulkMps, RomUsbDcEpType::Control};
    const RomUsbDcEpCfgData ep0In{0x80U, kBulkMps, RomUsbDcEpType::Control};
    const RomUsbDcEpCfgData epOut{kEpOutAddr, kBulkMps, RomUsbDcEpType::Bulk};
    const RomUsbDcEpCfgData epIn{kEpInAddr, kBulkMps, RomUsbDcEpType::Bulk};
    if (usb_dc_attach() != 0 || usb_dc_set_status_callback(&HandleStatusCallback) != 0 ||
        usb_dc_ep_configure(&ep0Out) != 0 || usb_dc_ep_configure(&ep0In) != 0 ||
        usb_dc_ep_configure(&epOut) != 0 || usb_dc_ep_configure(&epIn) != 0 ||
        usb_dc_ep_set_callback(0x00U, &HandleEp0Callback) != 0 ||
        usb_dc_ep_set_callback(kEpOutAddr, &HandleBulkOutCallback) != 0 ||
        usb_dc_ep_set_callback(kEpInAddr, &HandleBulkInCallback) != 0 ||
        usb_dc_ep_enable(0x00U) != 0 || usb_dc_ep_enable(0x80U) != 0)
    {
        m_active = true;
        Stop();
        return false;
    }
#endif
    m_active = true;
    return true;
}

void UsbMscBotDevice::Poll() noexcept
{
    if (!m_active)
        return;
#if defined(__XTENSA__)
    usb_dc_check_poll_for_interrupts();
    PumpBulkIn();
    if (!g_activeEngine)
        Stop();
#endif
}

void UsbMscBotDevice::Stop() noexcept
{
    if (!m_active)
        return;
#if defined(__XTENSA__)
    (void)usb_dc_detach();
    usb_dev_deinit();
#endif
    g_mscConfigured = false;
    g_activeEngine = nullptr;
    m_active = false;
}

} // namespace gbx::bootloader::esp32s3
