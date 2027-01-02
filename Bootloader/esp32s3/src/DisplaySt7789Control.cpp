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

    const u64 startUs = ReadSystimerUs();
    const DirtyRect clipped = DirtyRect::Clip(
        static_cast<i32>(rect.x0), static_cast<i32>(rect.y0), static_cast<i32>(rect.Width()),
        static_cast<i32>(rect.Height()), kRecoveryDisplayWidth, kRecoveryDisplayHeight);
    if (!clipped.valid)
    {
        m_lastBlitDirtyRows = 0U;
        m_lastBlitDurationUs = 0U;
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

    // Only refresh tile hashes for columns FULLY covered by [clipped.x0, clipped.x1].
    // Partial tiles outside that interval remain dirty so subsequent BlitRgb565() never drops them.
    const u16 colStart = static_cast<u16>((clipped.x0 + kTileColWidth - 1U) / kTileColWidth);
    const u16 colEndExcl = static_cast<u16>((clipped.x1 + 1U) / kTileColWidth);
    for (u16 y = clipped.y0; y <= clipped.y1; ++y)
    {
        const u16* row = pixels + (static_cast<usize>(y) * kRecoveryDisplayWidth);
        for (u16 col = colStart; col < colEndExcl && col < kTileCols; ++col)
        {
            const usize idx = (static_cast<usize>(y) * kTileCols) + col;
            m_tileHashes[idx] = HashTileSegment(row + (static_cast<usize>(col) * kTileColWidth));
        }
    }
    if (clipped.x0 == 0U && clipped.y0 == 0U && clipped.x1 == (kRecoveryDisplayWidth - 1U) &&
        clipped.y1 == (kRecoveryDisplayHeight - 1U))
    {
        m_hasPrevFrame = true;
    }
    m_lastBlitRect = clipped;
    m_lastBlitDirtyRows = clipped.Height();
    const u64 endUs = ReadSystimerUs();
    m_lastBlitDurationUs = (endUs >= startUs) ? static_cast<u32>(endUs - startUs) : 0U;
    return true;
}

} // namespace gbx::bootloader::esp32s3
