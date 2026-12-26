/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloaderEsp32S3Drivers
 * File:   DisplaySt7789Control.cpp
 *
 * Runtime SPI2 pixel-clock fallback (80 MHz -> 40 MHz), clipped dirty-rectangle
 * dispatch, and 16-scanline SPI2 arbiter yield coordination for ST7789 GDMA blits.
 *
 * Invariants:
 *   - Complements the hardware-verified `DisplaySt7789Dma.cpp` without modifying
 *     its per-strip reset/park/prefetch/APB barrier sequence.
 */

#include "gbx/Bootloader/Esp32S3/DisplaySt7789.hpp"

#include "gbx/Bootloader/Esp32S3/Registers.hpp"

namespace gbx::bootloader::esp32s3
{

u32 DisplaySt7789::ComputePixelClockDivReg(u32 sourceMhz, u32 targetMhz) noexcept
{
    if (targetMhz == 0U || targetMhz >= sourceMhz)
    {
        return regs::kSpiClockEquSysclk;
    }
    u32 divN = (sourceMhz + targetMhz - 1U) / targetMhz;
    if (divN < 2U)
    {
        divN = 2U;
    }
    if (divN > 64U)
    {
        divN = 64U;
    }
    const u32 cntN = divN - 1U;
    const u32 cntH = (divN / 2U) - 1U;
    return (cntN << regs::kSpiClkCntNShift) | (cntH << regs::kSpiClkCntHShift) |
           (cntN << regs::kSpiClkCntLShift);
}

void DisplaySt7789::SetClockFallback40Mhz(bool fallback) noexcept
{
    if (m_clockFallback40Mhz == fallback)
    {
        return;
    }
    m_clockFallback40Mhz = fallback;
    if (m_initialized && !m_sleeping)
    {
        ConfigureSpi2Clock(false);
    }
}

void DisplaySt7789::ReportTransferError() noexcept
{
    ++m_transferErrors;
    if (!m_clockFallback40Mhz)
    {
        SetClockFallback40Mhz(true);
    }
}

void DisplaySt7789::SetBusYieldCallback(BusYieldCallback cb, void* ctx) noexcept
{
    m_yieldCb = cb;
    m_yieldCtx = ctx;
}

bool DisplaySt7789::ShouldActiveYield() const noexcept
{
    return (m_yieldCb != nullptr) && m_yieldCb(m_yieldCtx);
}

bool DisplaySt7789::BlitRectClipped(const u16* pixels, DirtyRect rect) noexcept
{
    if (!m_initialized || m_sleeping || pixels == nullptr || !rect.valid)
    {
        m_lastBlitDirtyRows = 0U;
        m_lastBlitRect = {};
        return false;
    }

    const DirtyRect clipped = DirtyRect::Clip(
        static_cast<i32>(rect.x0), static_cast<i32>(rect.y0), static_cast<i32>(rect.Width()),
        static_cast<i32>(rect.Height()), kRecoveryDisplayWidth, kRecoveryDisplayHeight);
    if (!clipped.valid)
    {
        m_lastBlitDirtyRows = 0U;
        m_lastBlitRect = {};
        return false;
    }

    // Stream in 16-scanline quanta so higher-priority SPI2 clients can preempt cleanly
    // on band boundaries with explicit CASET/RASET and zero tearing.
    for (u16 y = clipped.y0; y <= clipped.y1;)
    {
        const u16 remRows = static_cast<u16>((clipped.y1 - y) + 1U);
        const u16 bandRows = (remRows > kGdmaQuantumRows) ? kGdmaQuantumRows : remRows;
        const u16 bandEnd = static_cast<u16>((y + bandRows) - 1U);
        BlitRect(pixels, clipped.x0, y, clipped.x1, bandEnd);
        y = static_cast<u16>(y + bandRows);
        if (y <= clipped.y1 && ShouldActiveYield())
        {
            ++m_yieldCount;
            ConfigureSpi2Clock(false);
        }
    }

    for (u16 y = clipped.y0; y <= clipped.y1; ++y)
    {
        u16 minCol = 0U;
        u16 maxCol = 0U;
        (void)ScanRowTiles(pixels + (static_cast<usize>(y) * kRecoveryDisplayWidth), y, minCol,
                           maxCol);
    }
    m_lastBlitRect = clipped;
    m_lastBlitDirtyRows = clipped.Height();
    return true;
}

} // namespace gbx::bootloader::esp32s3
