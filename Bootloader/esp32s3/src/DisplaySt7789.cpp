/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   DisplaySt7789.cpp
 *
 * ST7789 SPI2 initialization, pulse-counted backlight, tile-hash dirty-row
 * scanning, and polled RGB565 blit routines. Shares SPI2 safely with SD/LoRa
 * by deselecting sibling CS lines on init. Zero heap allocation.
 */

#include "gbx/Bootloader/Esp32S3/DisplaySt7789.hpp"

#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/Registers.hpp"

namespace gbx::bootloader::esp32s3
{
namespace
{

void SetSpi2ClockEnabled(bool enabled) noexcept
{
    (enabled ? regs::SetBits : regs::ClearBits)(regs::kSystemPeripClkEn0Reg,
                                                regs::kSystemSpi2ClkEn);
}

} // namespace

void DisplaySt7789::Init() noexcept
{
    if (m_initialized)
    {
        return;
    }

    HardwareBringup& hw = HardwareBringup::Instance();
    hw.ConfigureGpioOutput(regs::kPinLoraCs, true);
    hw.ConfigureGpioOutput(regs::kPinMicroSdCs, true);
    hw.ConfigureGpioOutput(regs::kPinDisplayCs, true);
    hw.ConfigureGpioOutput(regs::kPinDisplayDc, false);
    hw.ConfigureGpioOutput(regs::kPinDisplayBacklight, false);

    // Route SPI2 signals through GPIO matrix using standard 20 mA drive (FUN_DRV=2).
    hw.ConfigureGpioOutput(regs::kPinSpiSck, false);
    hw.ConfigureGpioOutput(regs::kPinSpiMosi, false);
    hw.ConfigureGpioInputPullup(regs::kPinSpiMiso);
    regs::WriteReg(regs::GpioFuncOutSelReg(regs::kPinSpiSck), regs::kSigFspiClkOut);
    regs::WriteReg(regs::GpioFuncOutSelReg(regs::kPinSpiMosi), regs::kSigFspiDOut);
    regs::WriteReg(regs::GpioFuncInSelReg(regs::kSigFspiQIn),
                   regs::kGpioInSelMatrixEnable | regs::kPinSpiMiso);

    SetSpi2ClockEnabled(true);
    regs::SetBits(regs::kSystemPeripRstEn0Reg, regs::kSystemSpi2Rst);
    regs::ClearBits(regs::kSystemPeripRstEn0Reg, regs::kSystemSpi2Rst);

    // Configure SPI2 command clock (20 MHz from PLL_80M when active, else XTAL).
    ConfigureSpi2Clock(false);
    regs::WriteReg(regs::kSpi2CtrlReg, 0);
    regs::WriteReg(regs::kSpi2UserReg, regs::kSpiUserUsrMosi);
    regs::WriteReg(regs::kSpi2User1Reg, 0);
    regs::WriteReg(regs::kSpi2MiscReg, regs::kSpiMiscAllCsDis);
    regs::WriteReg(regs::kSpi2DmaConfReg, regs::kSpiDmaAfifoRst | regs::kSpiBufAfifoRst);
    regs::WriteReg(regs::kSpi2DmaConfReg, 0);
    regs::WriteReg(regs::kSpi2CmdReg, regs::kSpiCmdUpdate);
    WaitSpiFlagClear(regs::kSpiCmdUpdate);

    InitDma();
    SendPanelInitSequence(hw);
    m_sleeping = false;
    m_idle8Color = false;
    m_hasPrevFrame = false;
    m_lastBlitDirtyRows = 0;
    m_lastBlitDurationUs = 0;
    m_tileHashes.fill(0);
    m_initialized = true;
    SetBacklight(true);
}

void DisplaySt7789::SendPanelInitSequence(HardwareBringup& hw) noexcept
{
    SendCommand(0x01); // SWRESET
    hw.DelayUs(120000);
    SendCommand(0x11); // SLPOUT
    hw.DelayUs(120000);
    const u8 colmod = 0x55; // 16-bit RGB565
    SendCommand(0x3A);
    SendData(&colmod, 1);
    const u8 madctl = 0x60; // MV | MX -> landscape 320x240
    SendCommand(0x36);
    SendData(&madctl, 1);
    SendCommand(0x21); // INVON (IPS panel)
    SetWindow(0, 0, kRecoveryDisplayWidth - 1, kRecoveryDisplayHeight - 1);
    SendCommand(0x13); // NORON
    hw.DelayUs(10000);
    SendCommand(0x29); // DISPON
    hw.DelayUs(20000);
}

void DisplaySt7789::WaitSpiFlagClear(u32 mask) const noexcept
{
    for (u32 spins = 200000; spins > 0 && (regs::ReadReg(regs::kSpi2CmdReg) & mask) != 0; --spins)
    {
    }
}

void DisplaySt7789::SetWindow(u16 x0, u16 y0, u16 x1, u16 y1) noexcept
{
    const u8 caset[4] = {static_cast<u8>(x0 >> 8), static_cast<u8>(x0 & 0xFF),
                         static_cast<u8>(x1 >> 8), static_cast<u8>(x1 & 0xFF)};
    const u8 raset[4] = {static_cast<u8>(y0 >> 8), static_cast<u8>(y0 & 0xFF),
                         static_cast<u8>(y1 >> 8), static_cast<u8>(y1 & 0xFF)};
    SendCommand(0x2A);
    SendData(caset, sizeof(caset));
    SendCommand(0x2B);
    SendData(raset, sizeof(raset));
}

void DisplaySt7789::WriteSpiBytes(const u8* data, usize len) noexcept
{
    if (data == nullptr || len == 0)
    {
        return;
    }
    for (usize offset = 0; offset < len;)
    {
        const usize remaining = len - offset;
        const usize chunk = (remaining > 64) ? 64 : remaining;
        const usize words = (chunk + 3) / 4;
        for (usize w = 0; w < words; ++w)
        {
            u32 word = 0;
            for (usize b = 0; b < 4; ++b)
            {
                const usize idx = offset + (w * 4) + b;
                if (idx < len)
                {
                    word |= static_cast<u32>(data[idx]) << (b * 8);
                }
            }
            regs::WriteReg(regs::kSpi2W0Reg + static_cast<u32>(w * 4), word);
        }
        regs::WriteReg(regs::kSpi2MsDlenReg, static_cast<u32>((chunk * 8) - 1));
        regs::WriteReg(regs::kSpi2CmdReg, regs::kSpiCmdUpdate);
        WaitSpiFlagClear(regs::kSpiCmdUpdate);
        regs::WriteReg(regs::kSpi2CmdReg, regs::kSpiCmdUsr);
        WaitSpiFlagClear(regs::kSpiCmdUsr);
        offset += chunk;
    }
}

void DisplaySt7789::SendSpiFrame(bool isData, const u8* data, usize len) noexcept
{
    HardwareBringup& hw = HardwareBringup::Instance();
    hw.WriteGpio(regs::kPinDisplayCs, false);
    hw.WriteGpio(regs::kPinDisplayDc, isData);
    WriteSpiBytes(data, len);
    hw.WriteGpio(regs::kPinDisplayCs, true);
}

bool DisplaySt7789::ScanRowTiles(const u16* row, u16 y, u16& colMin, u16& colMax) noexcept
{
    bool rowDirty = false;
    colMin = kTileCols;
    colMax = 0;
    for (u16 col = 0; col < kTileCols; ++col)
    {
        const usize idx = (static_cast<usize>(y) * kTileCols) + col;
        const u32 hash = HashTileSegment(row + (static_cast<usize>(col) * kTileColWidth));
        if (hash != m_tileHashes[idx])
        {
            m_tileHashes[idx] = hash;
            rowDirty = true;
            colMin = (col < colMin) ? col : colMin;
            colMax = col;
        }
    }
    return rowDirty;
}

void DisplaySt7789::BlitRgb565(const u16* pixels) noexcept
{
    if (!m_initialized || m_sleeping || pixels == nullptr)
    {
        m_lastBlitDirtyRows = 0;
        m_lastBlitDurationUs = 0;
        return;
    }

    const u32 yieldsBefore = m_yieldCount;
    const u64 startUs = ReadSystimerUs();
    if (m_pendingResumeRect.valid)
    {
        const DirtyRect resume = m_pendingResumeRect;
        m_pendingResumeRect = {};
        BlitRect(pixels, resume.x0, resume.y0, resume.x1, resume.y1);
    }
    if (!m_hasPrevFrame)
    {
        for (u16 y = 0; y < kRecoveryDisplayHeight; ++y)
        {
            u16 minCol = 0, maxCol = 0;
            (void)ScanRowTiles(pixels + (static_cast<usize>(y) * kRecoveryDisplayWidth), y, minCol,
                               maxCol);
        }
        BlitRect(pixels, 0, 0, kRecoveryDisplayWidth - 1, kRecoveryDisplayHeight - 1);
        m_lastBlitDirtyRows = kRecoveryDisplayHeight;
        m_hasPrevFrame = true;
        const u64 endUs = ReadSystimerUs();
        m_lastBlitDurationUs = (endUs >= startUs) ? static_cast<u32>(endUs - startUs) : 0u;
        return;
    }
    bool inBand = false;
    u16 bandStart = 0, bandEnd = 0, bandColMin = kTileCols, bandColMax = 0, cleanGap = 0,
        dirtyRows = 0;
    for (u16 y = 0; y < kRecoveryDisplayHeight; ++y)
    {
        u16 rowColMin = kTileCols, rowColMax = 0;
        if (ScanRowTiles(pixels + (static_cast<usize>(y) * kRecoveryDisplayWidth), y, rowColMin,
                         rowColMax))
        {
            ++dirtyRows;
            bandStart = inBand ? bandStart : y;
            bandColMin = inBand ? ((rowColMin < bandColMin) ? rowColMin : bandColMin) : rowColMin;
            bandColMax = inBand ? ((rowColMax > bandColMax) ? rowColMax : bandColMax) : rowColMax;
            inBand = true;
            bandEnd = y;
            cleanGap = 0;
        }
        else if (inBand && (++cleanGap > 2u))
        {
            BlitRect(pixels, static_cast<u16>(bandColMin * kTileColWidth), bandStart,
                     static_cast<u16>(((bandColMax + 1u) * kTileColWidth) - 1u), bandEnd);
            inBand = false;
            cleanGap = 0;
            if (m_yieldCount != yieldsBefore)
            {
                break;
            }
        }
    }
    if (inBand && m_yieldCount == yieldsBefore)
    {
        BlitRect(pixels, static_cast<u16>(bandColMin * kTileColWidth), bandStart,
                 static_cast<u16>(((bandColMax + 1u) * kTileColWidth) - 1u), bandEnd);
    }
    m_lastBlitDirtyRows = dirtyRows;
    const u64 endUs = ReadSystimerUs();
    m_lastBlitDurationUs = (endUs >= startUs) ? static_cast<u32>(endUs - startUs) : 0u;
}

void DisplaySt7789::SetBacklightPercent(u8 percent) noexcept
{
    const u8 previous = BacklightLevel(m_backlightPercent);
    m_backlightPercent = percent > 100U ? 100U : percent;
    const u8 next = BacklightLevel(m_backlightPercent);
    if (previous == next)
        return;

    auto& hw = HardwareBringup::Instance();
    // A long low resets the counter. The first rising edge selects full brightness.
    if (next == 0U || previous == 0U)
    {
        hw.WriteGpio(regs::kPinDisplayBacklight, false);
        hw.DelayUs(3000U);
        if (next == 0U)
            return;
        hw.WriteGpio(regs::kPinDisplayBacklight, true);
        hw.DelayUs(30U);
    }
    for (u8 i = BacklightPulses(previous, next); i != 0U; --i)
    {
        hw.WriteGpio(regs::kPinDisplayBacklight, false);
        hw.DelayUs(2U);
        hw.WriteGpio(regs::kPinDisplayBacklight, true);
        hw.DelayUs(2U);
    }
}

void DisplaySt7789::SetPanelIdleMode(bool idle8Color) noexcept
{
    m_idle8Color = idle8Color;
    if (m_initialized && !m_sleeping)
    {
        SendCommand(idle8Color ? 0x39U : 0x38U);
    }
}

void DisplaySt7789::EnterSleep() noexcept
{
    SetBacklightPercent(0U);
    if (m_initialized && !m_sleeping)
    {
        SendCommand(0x28U); // DISPOFF
        SendCommand(0x10U); // SLPIN
    }
    // Leave SYSTEM_SPI2_CLK_EN untouched: microSD (CS=39) and LoRa SX1262 (CS=9) share GP-SPI2.
    m_sleeping = true;
}

void DisplaySt7789::ExitSleep(u8 restoreBacklightPercent) noexcept
{
    SetSpi2ClockEnabled(true);
    if (m_initialized)
    {
        SendCommand(0x11U); // SLPOUT
        HardwareBringup::Instance().DelayUs(5000);
        SendCommand(0x29U); // DISPON
    }
    m_hasPrevFrame = false;
    m_pendingResumeRect = {};
    m_sleeping = false;
    SetBacklightPercent(restoreBacklightPercent);
}

} // namespace gbx::bootloader::esp32s3
