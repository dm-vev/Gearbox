/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0, ESP32-S3)
 * Module: GbxBootloaderEsp32S3Drivers
 * File:   UsbMscBotDevice.cpp
 *
 * Implementation of Recovery USB Mass Storage BOT device directly atop the
 * ESP32-S3 ROM DWC2 `usb_dc_*` controller APIs declared in `RomApi.hpp`.
 */

#include "gbx/Bootloader/Esp32S3/UsbMscBotDevice.hpp"

#include <array>
#include <cstring>

#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/RomApi.hpp"

namespace gbx::bootloader::esp32s3
{
namespace
{

UsbMscBotEngine* g_activeEngine = nullptr;
bool g_mscConfigured = false;
std::array<u8, 64U> g_epOutBuf{};
std::array<u8, 64U> g_epInBuf{};

#if defined(__XTENSA__)
void HandleStatusCallback(RomUsbDcStatusCode code, u8* param) noexcept
{
    (void)param;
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
            (void)g_activeEngine->HandleCbw({g_epOutBuf.data(), readLen});
        }
        else if (g_activeEngine->Phase() == MscBotPhase::DataOut)
        {
            (void)g_activeEngine->WriteDataOut({g_epOutBuf.data(), readLen});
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
    if (phase != MscBotPhase::DataIn && phase != MscBotPhase::SendCsw)
    {
        return;
    }
    if (usb_dc_ep_write_would_block(UsbMscBotDevice::kEpInAddr) != 0)
    {
        return;
    }
    const usize len = g_activeEngine->ReadDataIn(g_epInBuf);
    if (len > 0U)
    {
        u32 written = 0U;
        (void)usb_dc_ep_write(UsbMscBotDevice::kEpInAddr, g_epInBuf.data(), static_cast<u32>(len),
                              &written);
    }
}

void HandleBulkInCallback(u8 ep, RomUsbDcEpCbStatusCode status) noexcept
{
    (void)ep;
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
    // Class-specific BOT requests: GET_MAX_LUN (0xFE) and BULK_ONLY_RESET (0xFF).
    if ((setup[0] & 0x60U) == 0x20U)
    {
        if (setup[1] == 0xFEU)
        {
            const u8 maxLun = 0U;
            u32 sent = 0U;
            (void)usb_dc_ep_write(0x80U, &maxLun, 1U, &sent);
        }
        else if (setup[1] == 0xFFU && g_activeEngine != nullptr)
        {
            g_activeEngine->Reset();
            u32 sent = 0U;
            (void)usb_dc_ep_write(0x80U, nullptr, 0U, &sent);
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
    {
        return true;
    }
    g_activeEngine = &m_engine;
    m_engine.Reset();
    g_mscConfigured = false;
#if defined(__XTENSA__)
    HardwareBringup::Instance().SetUsbSerialEnabled(false);
    if (chip_usb_dw_init() != 0 || usb_dc_attach() != 0)
    {
        g_activeEngine = nullptr;
        return false;
    }
    (void)usb_dc_set_status_callback(&HandleStatusCallback);
    const RomUsbDcEpCfgData ep0Out{0x00U, kBulkMps, RomUsbDcEpType::Control};
    const RomUsbDcEpCfgData ep0In{0x80U, kBulkMps, RomUsbDcEpType::Control};
    const RomUsbDcEpCfgData epOut{kEpOutAddr, kBulkMps, RomUsbDcEpType::Bulk};
    const RomUsbDcEpCfgData epIn{kEpInAddr, kBulkMps, RomUsbDcEpType::Bulk};
    (void)usb_dc_ep_configure(&ep0Out);
    (void)usb_dc_ep_configure(&ep0In);
    (void)usb_dc_ep_configure(&epOut);
    (void)usb_dc_ep_configure(&epIn);
    (void)usb_dc_ep_set_callback(0x00U, &HandleEp0Callback);
    (void)usb_dc_ep_set_callback(kEpOutAddr, &HandleBulkOutCallback);
    (void)usb_dc_ep_set_callback(kEpInAddr, &HandleBulkInCallback);
    (void)usb_dc_ep_enable(0x00U);
    (void)usb_dc_ep_enable(0x80U);
    (void)usb_dc_ep_enable(kEpOutAddr);
    (void)usb_dc_ep_enable(kEpInAddr);
#endif
    m_active = true;
    return true;
}

void UsbMscBotDevice::Poll() noexcept
{
    if (!m_active)
    {
        return;
    }
#if defined(__XTENSA__)
    usb_dc_check_poll_for_interrupts();
    PumpBulkIn();
#endif
}

void UsbMscBotDevice::Stop() noexcept
{
    if (!m_active)
    {
        return;
    }
#if defined(__XTENSA__)
    (void)usb_dc_detach();
    usb_dev_deinit();
#endif
    g_mscConfigured = false;
    g_activeEngine = nullptr;
    m_active = false;
}

} // namespace gbx::bootloader::esp32s3
