/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   DisplaySt7789.hpp
 *
 * Bare-metal SPI2/GDMA driver for the ST7789 320x240 RGB565 panel implementing
 * IBootDisplay with tile-hash partial updates, clipped dirty-rect DMA blits,
 * LEDC backlight control, and sleep/idle power modes. Static state only; no
 * heap allocation; single-threaded caller with optional bus-yield callback.
 */

#pragma once

#include <array>

#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader::esp32s3
{

class HardwareBringup;

/// Diagnostic counters captured during GDMA/SPI2 strip blits.
struct DmaBlitDiagnostics
{
    u32 spiErrFlags{0};
    u32 gdmaErrFlags{0};
    u32 lastFifoStatus{0};
    u32 lastDmaConf{0};
    u32 prefetchSpinsMax{0};
    u32 timeoutCount{0};
};

/// @brief Inclusive clipped display rectangle used for partial ST7789 window updates.
struct DirtyRect
{
    u16 x0{0U};
    u16 y0{0U};
    u16 x1{0U};
    u16 y1{0U};
    bool valid{false};

    [[nodiscard]] constexpr u16 Width() const noexcept
    {
        return valid ? static_cast<u16>((x1 - x0) + 1U) : 0U;
    }

    [[nodiscard]] constexpr u16 Height() const noexcept
    {
        return valid ? static_cast<u16>((y1 - y0) + 1U) : 0U;
    }

    [[nodiscard]] constexpr u32 AreaPixels() const noexcept
    {
        return valid ? (static_cast<u32>(Width()) * static_cast<u32>(Height())) : 0U;
    }

    [[nodiscard]] static constexpr DirtyRect Clip(i32 x, i32 y, i32 w, i32 h, u16 maxW,
                                                  u16 maxH) noexcept
    {
        if (w <= 0 || h <= 0 || maxW == 0U || maxH == 0U)
        {
            return {};
        }
        const i32 rightExcl = x + w;
        const i32 bottomExcl = y + h;
        const i32 cx0 = (x < 0) ? 0 : x;
        const i32 cy0 = (y < 0) ? 0 : y;
        const i32 cx1Excl =
            (rightExcl > static_cast<i32>(maxW)) ? static_cast<i32>(maxW) : rightExcl;
        const i32 cy1Excl =
            (bottomExcl > static_cast<i32>(maxH)) ? static_cast<i32>(maxH) : bottomExcl;
        if (cx0 >= cx1Excl || cy0 >= cy1Excl)
        {
            return {};
        }
        return DirtyRect{static_cast<u16>(cx0), static_cast<u16>(cy0),
                         static_cast<u16>(cx1Excl - 1), static_cast<u16>(cy1Excl - 1), true};
    }

    [[nodiscard]] static constexpr DirtyRect Union(DirtyRect a, DirtyRect b) noexcept
    {
        if (!a.valid)
        {
            return b;
        }
        if (!b.valid)
        {
            return a;
        }
        const u16 ux0 = (a.x0 < b.x0) ? a.x0 : b.x0;
        const u16 uy0 = (a.y0 < b.y0) ? a.y0 : b.y0;
        const u16 ux1 = (a.x1 > b.x1) ? a.x1 : b.x1;
        const u16 uy1 = (a.y1 > b.y1) ? a.y1 : b.y1;
        return DirtyRect{ux0, uy0, ux1, uy1, true};
    }
};

class DisplaySt7789 final : public IBootDisplay
{
public:
    using BusYieldCallback = bool (*)(void* ctx) noexcept;

    static constexpr u16 kTileCols = 4U;
    static constexpr u16 kTileColWidth = kRecoveryDisplayWidth / kTileCols;
    static constexpr u16 kDmaStripRows = 12U;
    static constexpr u16 kDamageBandRows = 2U * kDmaStripRows;
    static constexpr u16 kGdmaQuantumRows = 16U;
    static constexpr u32 kHighSpeedSpiMhz = 80U;
    static constexpr u32 kFallbackSpiMhz = 40U;

    DisplaySt7789() noexcept = default;

    void Init() noexcept;
    void InitDma() noexcept;

    [[nodiscard]] u16 Width() const noexcept override { return kRecoveryDisplayWidth; }
    [[nodiscard]] u16 Height() const noexcept override { return kRecoveryDisplayHeight; }
    void BlitRgb565(const u16* pixels) noexcept override;
    [[nodiscard]] bool BlitRectDma(const u16* pixels, u16 x0, u16 y0, u16 x1, u16 y1) noexcept;
    [[nodiscard]] bool BlitDamageBand(const u16* pixels, DirtyRect band) noexcept;
    [[nodiscard]] bool BlitRectClipped(const u16* pixels, DirtyRect rect) noexcept;
    void SetClockFallback40Mhz(bool fallback) noexcept;
    void ReportTransferError() noexcept;
    void SetBusYieldCallback(BusYieldCallback cb, void* ctx) noexcept;
    [[nodiscard]] bool ShouldActiveYield() const noexcept;
    [[nodiscard]] static u32 ComputePixelClockDivReg(u32 sourceMhz, u32 targetMhz) noexcept;
    void SetBacklight(bool enabled) noexcept override { SetBacklightPercent(enabled ? 100U : 0U); }
    // T-Deck Plus uses a cyclic 16-step driver. Zero is the separate shutdown state.
    [[nodiscard]] static constexpr u8 BacklightLevel(u8 percent) noexcept
    {
        return percent >= 100U ? 16U : static_cast<u8>((percent * 16U + 99U) / 100U);
    }
    [[nodiscard]] static constexpr u8 BacklightPulses(u8 previous, u8 next) noexcept
    {
        return next == 0U ? 0U : static_cast<u8>((16U + previous - next) % 16U);
    }
    void SetBacklightPercent(u8 percent) noexcept;
    void SetPanelIdleMode(bool idle8Color) noexcept;
    void EnterSleep() noexcept;
    void ExitSleep(u8 restoreBacklightPercent) noexcept;

    [[nodiscard]] u16 LastBlitDirtyRows() const noexcept { return m_lastBlitDirtyRows; }
    [[nodiscard]] u32 LastBlitDurationUs() const noexcept { return m_lastBlitDurationUs; }
    [[nodiscard]] u32 LastBlitMs() const noexcept { return m_lastBlitDurationUs / 1000U; }
    [[nodiscard]] const DmaBlitDiagnostics& LastDmaDiagnostics() const noexcept
    {
        return m_dmaDiag;
    }
    [[nodiscard]] static u64 ReadSystimerUs() noexcept;
    [[nodiscard]] bool IsDmaReady() const noexcept { return m_dmaReady; }
    [[nodiscard]] bool IsDmaActive() const noexcept { return m_dmaReady; }
    [[nodiscard]] bool IsClockFallbackActive() const noexcept { return m_clockFallback40Mhz; }
    [[nodiscard]] u32 ActiveSpiClockMhz() const noexcept
    {
        return m_clockFallback40Mhz ? kFallbackSpiMhz : kHighSpeedSpiMhz;
    }
    [[nodiscard]] u32 TransferErrorCount() const noexcept { return m_transferErrors; }
    [[nodiscard]] u32 YieldCount() const noexcept { return m_yieldCount; }
    [[nodiscard]] DirtyRect LastBlitRect() const noexcept { return m_lastBlitRect; }
    [[nodiscard]] DirtyRect PendingResumeRect() const noexcept { return m_pendingResumeRect; }
    [[nodiscard]] bool HasPrevFrame() const noexcept { return m_hasPrevFrame; }
    [[nodiscard]] bool IsSleeping() const noexcept { return m_sleeping; }
    [[nodiscard]] u8 BacklightPercent() const noexcept { return m_backlightPercent; }
    [[nodiscard]] bool IsIdle8Color() const noexcept { return m_idle8Color; }

private:
    void SendPanelInitSequence(HardwareBringup& hw) noexcept;
    void ConfigureSpi2Clock(bool highSpeedPixel) const noexcept;
    void SetWindow(u16 x0, u16 y0, u16 x1, u16 y1) noexcept;
    void BlitRect(const u16* pixels, u16 x0, u16 y0, u16 x1, u16 y1) noexcept;
    void BlitBand(const u16* pixels, u16 x0, u16 yStart, u16 x1, u16 yEnd) noexcept;
    [[nodiscard]] bool ScanRowTiles(const u16* row, u16 y, u16& colMin, u16& colMax) noexcept;
    void WaitDmaStripComplete() noexcept;
    [[nodiscard]] static u32 HashTileSegment(const u16* segment) noexcept;
    void SendSpiFrame(bool isData, const u8* data, usize len) noexcept;
    void SendCommand(u8 cmd) noexcept { SendSpiFrame(false, &cmd, 1); }
    void SendData(const u8* data, usize len) noexcept { SendSpiFrame(true, data, len); }
    void WriteSpiBytes(const u8* data, usize len) noexcept;
    void WaitSpiFlagClear(u32 mask) const noexcept;

    bool m_initialized{false};
    bool m_dmaReady{false};
    bool m_hasPrevFrame{false};
    bool m_sleeping{false};
    bool m_idle8Color{false};
    bool m_clockFallback40Mhz{true};
    u8 m_backlightPercent{0};
    u16 m_lastBlitDirtyRows{0};
    u32 m_lastBlitDurationUs{0};
    u32 m_transferErrors{0};
    u32 m_yieldCount{0};
    BusYieldCallback m_yieldCb{nullptr};
    void* m_yieldCtx{nullptr};
    DirtyRect m_lastBlitRect{};
    DirtyRect m_pendingResumeRect{};
    DmaBlitDiagnostics m_dmaDiag{};
    std::array<u32, static_cast<usize>(kRecoveryDisplayHeight) * kTileCols> m_tileHashes{};
};

} // namespace gbx::bootloader::esp32s3
