/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0) | Module: GbxBootloader
 * File:   DisplaySt7789Dma.cpp — SPI2/GDMA strip blitter, tile hash & band fallback.
 */
#include "gbx/Bootloader/Esp32S3/DisplaySt7789.hpp"
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/Registers.hpp"
#include <array>
#include <cstdint>
namespace gbx::bootloader::esp32s3
{
namespace
{
// Toggle for 80 MHz SPI2 pixel bursts on PLL_80M (falls back to 40 MHz on XTAL/error).
constexpr bool kEnable80MhzPixelClock = true;
constexpr u32 kSpi2Clock20MhzFromPll80 = (3u << regs::kSpiClkCntNShift) |
                                         (1u << regs::kSpiClkCntHShift) |
                                         (3u << regs::kSpiClkCntLShift);
[[nodiscard]] bool IsPllClockActive() noexcept
{
#if defined(__XTENSA__)
    return (regs::ReadReg(regs::kSystemSysclkConfReg) & regs::kSystemSocClkSelMask) ==
           (1u << regs::kSystemSocClkSelShift);
#else
    return false;
#endif
}
[[nodiscard]] constexpr u32 PackRgb565PairBe(u16 p0, u16 p1) noexcept
{
    return static_cast<u32>(p0 >> 8u) | (static_cast<u32>(p0 & 0xFFu) << 8u) |
           (static_cast<u32>(p1 >> 8u) << 16u) | (static_cast<u32>(p1 & 0xFFu) << 24u);
}
#if defined(__XTENSA__)
constexpr u16 kMaxDescsPerStrip = 2u;
constexpr usize kDmaStripMaxWords =
    (static_cast<usize>(DisplaySt7789::kDmaStripRows) * kRecoveryDisplayWidth * 2u) / sizeof(u32);
constexpr u32 kMaxDmaDescBytes = 4092u, kGdmaDescLenMask = 0xFFFu, kGdmaDescLenShift = 12u;
constexpr u32 kGdmaDescSucEof = 1u << 30u, kGdmaDescOwner = 1u << 31u, kDmaWaitSpiSpins = 2000000u;
struct alignas(4) GdmaDescriptor
{
    u32 dw0, buf, next;
};
static_assert(sizeof(GdmaDescriptor) == 12u &&
              (kMaxDescsPerStrip * kMaxDmaDescBytes) >= (kDmaStripMaxWords * sizeof(u32)));
alignas(16) std::array<std::array<u32, kDmaStripMaxWords>, 2u> g_dmaStripBufs{};
alignas(4) std::array<std::array<GdmaDescriptor, kMaxDescsPerStrip>, 2u> g_dmaDescs{};
void SwapRectStrip(const u16* pixels, u16 x0, u16 y0, u16 rectWidth, u16 stripRows,
                   u32* dstWords) noexcept
{
    const usize wordsPerRow = static_cast<usize>(rectWidth) / 2u;
    for (u16 r = 0; r < stripRows; ++r)
    {
        const u16* srcRow =
            pixels + (static_cast<usize>(y0 + r) * kRecoveryDisplayWidth) + static_cast<usize>(x0);
        if ((reinterpret_cast<std::uintptr_t>(srcRow) & 3u) == 0u)
        {
            const auto* src32 = reinterpret_cast<const u32*>(srcRow);
            for (usize i = 0; i < wordsPerRow; ++i)
            {
                const u32 w = src32[i];
                *dstWords++ = ((w & 0x00FF00FFu) << 8u) | ((w & 0xFF00FF00u) >> 8u);
            }
        }
        else
        {
            for (usize i = 0; i < wordsPerRow; ++i)
            {
                *dstWords++ = PackRgb565PairBe(srcRow[i * 2u], srcRow[(i * 2u) + 1u]);
            }
        }
    }
}
void BuildDescriptors(GdmaDescriptor* descs, const u32* buffer, u32 totalBytes) noexcept
{
    const auto* bytePtr = reinterpret_cast<const u8*>(buffer);
    u32 offset = 0u;
    for (usize idx = 0u; offset < totalBytes && idx < kMaxDescsPerStrip; ++idx)
    {
        const u32 rem = totalBytes - offset,
                  chunk = (rem > kMaxDmaDescBytes) ? kMaxDmaDescBytes : rem;
        const bool isLast = (offset + chunk) >= totalBytes;
        descs[idx] = {
            (chunk & kGdmaDescLenMask) | ((chunk & kGdmaDescLenMask) << kGdmaDescLenShift) |
                (isLast ? kGdmaDescSucEof : 0u) | kGdmaDescOwner,
            static_cast<u32>(reinterpret_cast<std::uintptr_t>(bytePtr + offset)),
            isLast ? 0u : static_cast<u32>(reinterpret_cast<std::uintptr_t>(&descs[idx + 1u]))};
        offset += chunk;
    }
}
void WaitRegBit(u32 reg, u32 mask, bool wantSet, u32 spins) noexcept
{
    while (spins > 0u && (((regs::ReadReg(reg) & mask) != 0u) != wantSet))
    {
        --spins;
    }
}
void StartDmaStrip(const GdmaDescriptor* descHead, u32 stripBytes,
                   DmaBlitDiagnostics& diag) noexcept
{
    constexpr u32 kGdmaConf0 =
        regs::kGdmaOutEofMode | regs::kGdmaOutDscrBurstEn | regs::kGdmaOutDataBurstEn;
    regs::WriteReg(regs::kGdmaOutLinkCh0Reg, regs::kGdmaOutLinkStop);
    WaitRegBit(regs::kGdmaOutLinkCh0Reg, regs::kGdmaOutLinkPark, true, 2000u);
    regs::WriteReg(regs::kGdmaOutConf0Ch0Reg, kGdmaConf0 | regs::kGdmaOutRst);
    (void)regs::ReadReg(regs::kGdmaOutConf0Ch0Reg);
    regs::WriteReg(regs::kGdmaOutConf0Ch0Reg, kGdmaConf0);
    (void)regs::ReadReg(regs::kGdmaOutConf0Ch0Reg);
    regs::WriteReg(regs::kGdmaOutIntClrCh0Reg, 0xFFFFFFFFu);
    regs::WriteReg(regs::kSpi2DmaConfReg, regs::kSpiDmaAfifoRst);
    (void)regs::ReadReg(regs::kSpi2DmaConfReg);
    regs::WriteReg(regs::kSpi2DmaConfReg, regs::kSpiDmaTxEna);
    (void)regs::ReadReg(regs::kSpi2DmaConfReg);
    regs::WriteReg(regs::kSpi2DmaIntClrReg, 0xFFFFFFFFu);
    regs::WriteReg(regs::kSpi2MsDlenReg, (stripBytes * 8u) - 1u);
    __asm__ volatile("memw" ::: "memory"); // Flush descriptor/pixel writes before GDMA reads.
    const u32 linkAddr =
        static_cast<u32>(reinterpret_cast<std::uintptr_t>(descHead)) & regs::kGdmaOutLinkAddrMask;
    regs::WriteReg(regs::kGdmaOutLinkCh0Reg, linkAddr);
    regs::WriteReg(regs::kGdmaOutLinkCh0Reg, linkAddr | regs::kGdmaOutLinkStart);
    regs::WriteReg(regs::kSpi2CmdReg, regs::kSpiCmdUpdate);
    WaitRegBit(regs::kSpi2CmdReg, regs::kSpiCmdUpdate, false, 200000u);
    u32 pre = 0u;
    while (pre < 1000u &&
           (regs::ReadReg(regs::kGdmaOutFifoStatusCh0Reg) & regs::kGdmaOutFifoEmptyL3) != 0u)
    {
        ++pre;
    }
    diag.prefetchSpinsMax = (pre > diag.prefetchSpinsMax) ? pre : diag.prefetchSpinsMax;
    diag.lastFifoStatus = regs::ReadReg(regs::kGdmaOutFifoStatusCh0Reg);
    diag.lastDmaConf = regs::ReadReg(regs::kSpi2DmaConfReg);
    regs::WriteReg(regs::kSpi2CmdReg, regs::kSpiCmdUsr);
}
void ParkSpi2AfterDma(HardwareBringup& hw) noexcept
{
    hw.WriteGpio(regs::kPinDisplayCs, true);
    regs::WriteReg(regs::kSpi2DmaConfReg, regs::kSpiDmaAfifoRst | regs::kSpiBufAfifoRst);
    (void)regs::ReadReg(regs::kSpi2DmaConfReg);
    regs::WriteReg(regs::kSpi2DmaConfReg, 0u);
    (void)regs::ReadReg(regs::kSpi2DmaConfReg);
}
#endif
} // namespace
u64 DisplaySt7789::ReadSystimerUs() noexcept
{
#if defined(__XTENSA__)
    regs::WriteReg(regs::kSystimerUnit0OpReg, regs::kSystimerUnit0Update);
    WaitRegBit(regs::kSystimerUnit0OpReg, regs::kSystimerUnit0ValueValid, true, 1000u);
    return ((static_cast<u64>(regs::ReadReg(regs::kSystimerUnit0ValueHiReg)) << 32u) |
            regs::ReadReg(regs::kSystimerUnit0ValueLoReg)) /
           16u;
#else
    return 0ULL;
#endif
}
void DisplaySt7789::ConfigureSpi2Clock(bool highSpeedPixel) const noexcept
{
    if (IsPllClockActive())
    {
        regs::WriteReg(regs::kSpi2ClkGateReg, regs::kSpiClkGateEn | regs::kSpiClkGateMstActive |
                                                  regs::kSpiClkGateMstSelPll80M);
        const u32 targetMhz = m_clockFallback40Mhz ? kFallbackSpiMhz : kHighSpeedSpiMhz;
        const u32 clkDiv = (highSpeedPixel && kEnable80MhzPixelClock)
                               ? ComputePixelClockDivReg(kHighSpeedSpiMhz, targetMhz)
                               : kSpi2Clock20MhzFromPll80;
        regs::WriteReg(regs::kSpi2ClockReg, clkDiv);
    }
    else
    {
        regs::WriteReg(regs::kSpi2ClkGateReg, regs::kSpiClkGateEn | regs::kSpiClkGateMstActive);
        regs::WriteReg(regs::kSpi2ClockReg, regs::kSpiClockEquSysclk);
    }
    regs::WriteReg(regs::kSpi2CmdReg, regs::kSpiCmdUpdate);
    WaitSpiFlagClear(regs::kSpiCmdUpdate);
}
void DisplaySt7789::InitDma() noexcept
{
#if defined(__XTENSA__)
    regs::SetBits(regs::kSystemPeripClkEn1Reg, regs::kSystemDmaClkEn);
    regs::SetBits(regs::kSystemPeripRstEn1Reg, regs::kSystemDmaRst);
    regs::ClearBits(regs::kSystemPeripRstEn1Reg, regs::kSystemDmaRst);
    regs::SetBits(regs::kGdmaMiscConfReg, regs::kGdmaClkEn);
    regs::WriteReg(regs::kGdmaOutPeriSelCh0Reg, regs::kGdmaPeriSelSpi2);
    regs::WriteReg(regs::kGdmaOutLinkCh0Reg, regs::kGdmaOutLinkStop);
    regs::WriteReg(regs::kGdmaOutConf0Ch0Reg, regs::kGdmaOutRst);
    regs::WriteReg(regs::kGdmaOutConf0Ch0Reg,
                   regs::kGdmaOutEofMode | regs::kGdmaOutDscrBurstEn | regs::kGdmaOutDataBurstEn);
    regs::WriteReg(regs::kGdmaOutIntClrCh0Reg, 0xFFFFFFFFu);
    m_dmaReady = true;
#else
    m_dmaReady = false;
#endif
}
void DisplaySt7789::WaitDmaStripComplete() noexcept
{
#if defined(__XTENSA__)
    const auto start = ReadSystimerUs();
    u32 spins = kDmaWaitSpiSpins;
    while (spins > 0u && ((regs::ReadReg(regs::kSpi2DmaIntRawReg) & regs::kSpiTransDoneInt) == 0u ||
                          (regs::ReadReg(regs::kSpi2CmdReg) & regs::kSpiCmdUsr) != 0u))
    {
        --spins;
        if ((spins & 255U) == 0U && ReadSystimerUs() - start > 4000U)
        {
            spins = 0U;
        }
    }
    m_dmaDiag.timeoutCount += (spins == 0u) ? 1u : 0u;
    WaitRegBit(regs::kGdmaOutLinkCh0Reg, regs::kGdmaOutLinkPark, true, 2000u);
    m_dmaDiag.spiErrFlags |= regs::ReadReg(regs::kSpi2DmaIntRawReg) &
                             (regs::kSpiDmaOutfifoEmptyErrInt | regs::kSpiDmaInfifoFullErrInt);
    m_dmaDiag.gdmaErrFlags |=
        regs::ReadReg(regs::kGdmaOutIntRawCh0Reg) &
        (regs::kGdmaOutDscrErrInt | regs::kGdmaOutFifoOvfInt | regs::kGdmaOutFifoUdfInt);
    regs::WriteReg(regs::kSpi2DmaIntClrReg, regs::kSpiTransDoneInt);

#endif
}
bool DisplaySt7789::BlitRectDma(const u16* pixels, u16 x0, u16 y0, u16 x1, u16 y1) noexcept
{
    if (pixels == nullptr || !m_dmaReady || x0 > x1 || y0 > y1 || x1 >= kRecoveryDisplayWidth ||
        y1 >= kRecoveryDisplayHeight)
    {
        return false;
    }
#if defined(__XTENSA__)
    m_dmaDiag = DmaBlitDiagnostics{};
    x0 = static_cast<u16>(x0 & ~1u);
    x1 = static_cast<u16>(x1 | 1u);
    const u16 rectWidth = static_cast<u16>((x1 - x0) + 1u);
    SetWindow(x0, y0, x1, y1);
    SendCommand(0x2C); // RAMWR at 20 MHz command clock
    ConfigureSpi2Clock(true);
    HardwareBringup& hw = HardwareBringup::Instance();
    hw.WriteGpio(regs::kPinDisplayCs, false);
    hw.WriteGpio(regs::kPinDisplayDc, true);
    bool inFlight = false, yielded = false;
    u32 bufIdx = 0u;
    u16 rowsSinceYield = 0u;
    for (u16 stripY = y0; stripY <= y1;)
    {
        const u16 rem = static_cast<u16>((y1 - stripY) + 1u);
        const u16 rows = (rem > kDmaStripRows) ? kDmaStripRows : rem;
        const u32 bytes = static_cast<u32>(rows) * rectWidth * 2u;
        SwapRectStrip(pixels, x0, stripY, rectWidth, rows, g_dmaStripBufs[bufIdx].data());
        BuildDescriptors(g_dmaDescs[bufIdx].data(), g_dmaStripBufs[bufIdx].data(), bytes);
        if (inFlight)
        {
            WaitDmaStripComplete();
            if (m_dmaDiag.timeoutCount || m_dmaDiag.gdmaErrFlags || m_dmaDiag.spiErrFlags)
            {
                inFlight = false;
                break;
            }
        }
        StartDmaStrip(g_dmaDescs[bufIdx].data(), bytes, m_dmaDiag);
        inFlight = true;
        bufIdx ^= 1u;
        stripY = static_cast<u16>(stripY + rows);
        rowsSinceYield = static_cast<u16>(rowsSinceYield + rows);
        if (stripY <= y1 && rowsSinceYield >= kGdmaQuantumRows)
        {
            rowsSinceYield = 0u;
            if (ShouldActiveYield())
            {
                WaitDmaStripComplete();
                inFlight = false;
                ++m_yieldCount;
                m_pendingResumeRect = DirtyRect{x0, stripY, x1, y1, true};
                yielded = true;
                break;
            }
        }
    }
    if (inFlight)
    {
        WaitDmaStripComplete();
    }
    m_pendingResumeRect = yielded ? m_pendingResumeRect : DirtyRect{};
    ParkSpi2AfterDma(hw);
    if (m_dmaDiag.timeoutCount || m_dmaDiag.gdmaErrFlags || m_dmaDiag.spiErrFlags)
    {
        ReportTransferError();
    }
    ConfigureSpi2Clock(false);
    return true;
#else
    return false;
#endif
}
u32 DisplaySt7789::HashTileSegment(const u16* segment) noexcept
{
    u32 hash = 2166136261u;
    for (usize x = 0; x < kTileColWidth; x += 2u)
    {
        hash ^= static_cast<u32>(segment[x]) | (static_cast<u32>(segment[x + 1u]) << 16u);
        hash *= 16777619u;
    }
    return hash;
}
void DisplaySt7789::BlitBand(const u16* pixels, u16 x0, u16 yStart, u16 x1, u16 yEnd) noexcept
{
    HardwareBringup& hw = HardwareBringup::Instance();
    SetWindow(x0, yStart, x1, yEnd);
    SendCommand(0x2C); // RAMWR
    hw.WriteGpio(regs::kPinDisplayCs, false);
    hw.WriteGpio(regs::kPinDisplayDc, true);
    const usize rectWidth = static_cast<usize>(x1 - x0) + 1u;
    usize activeChunk = 0;
    u16 rowsSinceYield = 0u;
    for (u16 y = yStart; y <= yEnd; ++y)
    {
        const u16* row = pixels + (static_cast<usize>(y) * kRecoveryDisplayWidth) + x0;
        for (usize col = 0; col < rectWidth;)
        {
            const usize chunk = ((rectWidth - col) > 32u) ? 32u : (rectWidth - col);
            if (chunk != activeChunk)
            {
                regs::WriteReg(regs::kSpi2MsDlenReg, static_cast<u32>((chunk * 16u) - 1u));
                regs::WriteReg(regs::kSpi2CmdReg, regs::kSpiCmdUpdate);
                WaitSpiFlagClear(regs::kSpiCmdUpdate);
                activeChunk = chunk;
            }
            for (usize w = 0; w < (chunk / 2u); ++w)
            {
                regs::WriteReg(regs::kSpi2W0Reg + static_cast<u32>(w * 4u),
                               PackRgb565PairBe(row[col + (w * 2u)], row[col + (w * 2u) + 1u]));
            }
            regs::WriteReg(regs::kSpi2CmdReg, regs::kSpiCmdUsr);
            WaitSpiFlagClear(regs::kSpiCmdUsr);
            col += chunk;
        }
        if (y < yEnd && ++rowsSinceYield >= kGdmaQuantumRows)
        {
            rowsSinceYield = 0u;
            if (ShouldActiveYield())
            {
                hw.WriteGpio(regs::kPinDisplayCs, true);
                ConfigureSpi2Clock(false);
                ++m_yieldCount;
                m_pendingResumeRect = DirtyRect{x0, static_cast<u16>(y + 1u), x1, yEnd, true};
                return;
            }
        }
    }
    m_pendingResumeRect = {};
    hw.WriteGpio(regs::kPinDisplayCs, true);
}
} // namespace gbx::bootloader::esp32s3
