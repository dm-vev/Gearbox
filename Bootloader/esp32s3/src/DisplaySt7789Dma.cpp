#include "gbx/Bootloader/Esp32S3/DisplaySt7789.hpp"

#include <array>
#include <cstdint>

#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/Registers.hpp"

namespace gbx::bootloader::esp32s3
{
namespace
{

// Single toggle for 80 MHz SPI2 pixel bursts on PLL_80M (falls back to 40 MHz when false or XTAL).
constexpr bool kEnable80MhzPixelClock = true;

constexpr u32 kSpi2Clock40MhzFromPll80 = (1u << regs::kSpiClkCntNShift) |
                                         (0u << regs::kSpiClkCntHShift) |
                                         (1u << regs::kSpiClkCntLShift);

[[nodiscard]] bool IsPllClockActive() noexcept
{
#if defined(__XTENSA__)
    const u32 sysclk = regs::ReadReg(regs::kSystemSysclkConfReg);
    return (sysclk & regs::kSystemSocClkSelMask) == (1u << regs::kSystemSocClkSelShift);
#else
    return false;
#endif
}

#if defined(__XTENSA__)
constexpr u16 kDmaStripRows = 4u;
constexpr usize kDmaStripMaxBytes =
    static_cast<usize>(kDmaStripRows) * static_cast<usize>(kRecoveryDisplayWidth) * 2u;
constexpr usize kDmaStripMaxWords = kDmaStripMaxBytes / sizeof(u32);
constexpr usize kMaxDescsPerStrip = 1u;
constexpr u32 kMaxDmaDescBytes = 4092u;
constexpr u32 kGdmaDescLenMask = 0xFFFu;
constexpr u32 kGdmaDescLenShift = 12u;
constexpr u32 kGdmaDescSucEof = 1u << 30u;
constexpr u32 kGdmaDescOwner = 1u << 31u;
constexpr u32 kDmaWaitSpiSpins = 2000000u;
constexpr u32 kDmaWaitEofSpins = 2000u;

struct alignas(4) GdmaDescriptor
{
    u32 dw0;
    u32 buf;
    u32 next;
};

static_assert(sizeof(GdmaDescriptor) == 12u, "ESP32-S3 GDMA descriptor must be 12 bytes");
static_assert((kMaxDescsPerStrip * kMaxDmaDescBytes) >= kDmaStripMaxBytes,
              "Descriptor chain must cover a full 4-row RGB565 strip");

// Static internal DRAM ping-pong strip buffers (2 * 4 * 320 * 2 = 5,120 bytes).
alignas(16) std::array<std::array<u32, kDmaStripMaxWords>, 2u> g_dmaStripBufs{};
alignas(4) std::array<std::array<GdmaDescriptor, kMaxDescsPerStrip>, 2u> g_dmaDescs{};

void SwapRectStrip(const u16* pixels, u16 x0, u16 y0, u16 rectWidth, u16 stripRows,
                   u32* dstWords) noexcept
{
    const usize wordsPerRow = static_cast<usize>(rectWidth) / 2u;
    usize outIdx = 0;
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
                dstWords[outIdx++] = ((w & 0x00FF00FFu) << 8u) | ((w & 0xFF00FF00u) >> 8u);
            }
        }
        else
        {
            for (usize i = 0; i < wordsPerRow; ++i)
            {
                const u16 p0 = srcRow[i * 2u];
                const u16 p1 = srcRow[(i * 2u) + 1u];
                dstWords[outIdx++] =
                    static_cast<u32>(p0 >> 8u) | (static_cast<u32>(p0 & 0xFFu) << 8u) |
                    (static_cast<u32>(p1 >> 8u) << 16u) | (static_cast<u32>(p1 & 0xFFu) << 24u);
            }
        }
    }
}

void BuildDescriptors(GdmaDescriptor* descs, const u32* buffer, u32 totalBytes) noexcept
{
    const auto* bytePtr = reinterpret_cast<const u8*>(buffer);
    u32 offset = 0u;
    usize idx = 0u;
    while (offset < totalBytes && idx < kMaxDescsPerStrip)
    {
        const u32 remaining = totalBytes - offset;
        const u32 chunk = (remaining > kMaxDmaDescBytes) ? kMaxDmaDescBytes : remaining;
        const bool isLast = (offset + chunk) >= totalBytes;
        const u32 eofBit = isLast ? kGdmaDescSucEof : 0u;

        descs[idx].dw0 = (chunk & kGdmaDescLenMask) |
                         ((chunk & kGdmaDescLenMask) << kGdmaDescLenShift) | eofBit |
                         kGdmaDescOwner;
        descs[idx].buf = static_cast<u32>(reinterpret_cast<std::uintptr_t>(bytePtr + offset));
        descs[idx].next =
            isLast ? 0u : static_cast<u32>(reinterpret_cast<std::uintptr_t>(&descs[idx + 1u]));

        offset += chunk;
        ++idx;
    }
}

void StartDmaStrip(const GdmaDescriptor* descHead, u32 stripBytes) noexcept
{
    regs::WriteReg(regs::kGdmaOutIntClrCh0Reg, 0xFFFFFFFFu);
    regs::WriteReg(regs::kSpi2MsDlenReg, (stripBytes * 8u) - 1u);

    __asm__ volatile("memw" ::: "memory");
    const u32 linkAddr =
        static_cast<u32>(reinterpret_cast<std::uintptr_t>(descHead)) & regs::kGdmaOutLinkAddrMask;
    regs::WriteReg(regs::kGdmaOutLinkCh0Reg, linkAddr | regs::kGdmaOutLinkStart);

    regs::WriteReg(regs::kSpi2CmdReg, regs::kSpiCmdUpdate);
    for (u32 spins = 200000u;
         spins > 0u && (regs::ReadReg(regs::kSpi2CmdReg) & regs::kSpiCmdUpdate) != 0u; --spins)
    {
    }
    regs::WriteReg(regs::kSpi2CmdReg, regs::kSpiCmdUsr);
}
#endif

} // namespace

u64 DisplaySt7789::ReadSystimerUs() noexcept
{
#if defined(__XTENSA__)
    regs::WriteReg(regs::kSystimerUnit0OpReg, regs::kSystimerUnit0Update);
    for (u32 spins = 1000u; spins > 0u && (regs::ReadReg(regs::kSystimerUnit0OpReg) &
                                           regs::kSystimerUnit0ValueValid) == 0u;
         --spins)
    {
    }
    const u32 hi = regs::ReadReg(regs::kSystimerUnit0ValueHiReg);
    const u32 lo = regs::ReadReg(regs::kSystimerUnit0ValueLoReg);
    const u64 ticks = (static_cast<u64>(hi) << 32u) | lo;
    return ticks / 16u;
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
        const u32 clkDiv = (highSpeedPixel && kEnable80MhzPixelClock) ? regs::kSpiClockEquSysclk
                                                                      : kSpi2Clock40MhzFromPll80;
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

void DisplaySt7789::WaitDmaStripComplete() const noexcept
{
#if defined(__XTENSA__)
    for (u32 spins = kDmaWaitSpiSpins;
         spins > 0u && (regs::ReadReg(regs::kSpi2CmdReg) & regs::kSpiCmdUsr) != 0u; --spins)
    {
    }
    constexpr u32 kEofMask = regs::kGdmaOutEofInt | regs::kGdmaOutTotalEofInt;
    for (u32 spins = kDmaWaitEofSpins;
         spins > 0u && (regs::ReadReg(regs::kGdmaOutIntRawCh0Reg) & kEofMask) == 0u; --spins)
    {
    }
    regs::WriteReg(regs::kGdmaOutIntClrCh0Reg, kEofMask | regs::kGdmaOutDoneInt);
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
    // Align X bounds to even pixel width so byte count is always a multiple of 4.
    x0 = static_cast<u16>(x0 & ~1u);
    x1 = static_cast<u16>(x1 | 1u);
    const u16 rectWidth = static_cast<u16>((x1 - x0) + 1u);

    SetWindow(x0, y0, x1, y1);
    SendCommand(0x2C); // RAMWR at 40 MHz command clock

    ConfigureSpi2Clock(true);
    regs::WriteReg(regs::kGdmaOutLinkCh0Reg, regs::kGdmaOutLinkStop);
    regs::WriteReg(regs::kGdmaOutConf0Ch0Reg, regs::kGdmaOutRst);
    regs::WriteReg(regs::kGdmaOutConf0Ch0Reg,
                   regs::kGdmaOutEofMode | regs::kGdmaOutDscrBurstEn | regs::kGdmaOutDataBurstEn);
    regs::WriteReg(regs::kSpi2DmaConfReg, regs::kSpiDmaAfifoRst | regs::kSpiBufAfifoRst);
    regs::WriteReg(regs::kSpi2DmaConfReg, regs::kSpiDmaTxEna);
    HardwareBringup& hw = HardwareBringup::Instance();
    hw.WriteGpio(regs::kPinDisplayCs, false);
    hw.WriteGpio(regs::kPinDisplayDc, true);

    bool inFlight = false;
    u32 bufIdx = 0u;
    for (u16 stripY = y0; stripY <= y1; stripY = static_cast<u16>(stripY + kDmaStripRows))
    {
        const u16 remainingRows = static_cast<u16>((y1 - stripY) + 1u);
        const u16 stripRows = (remainingRows > kDmaStripRows) ? kDmaStripRows : remainingRows;
        const u32 stripBytes = static_cast<u32>(stripRows) * rectWidth * 2u;

        SwapRectStrip(pixels, x0, stripY, rectWidth, stripRows, g_dmaStripBufs[bufIdx].data());
        BuildDescriptors(g_dmaDescs[bufIdx].data(), g_dmaStripBufs[bufIdx].data(), stripBytes);

        if (inFlight)
        {
            WaitDmaStripComplete();
        }
        StartDmaStrip(g_dmaDescs[bufIdx].data(), stripBytes);
        inFlight = true;
        bufIdx ^= 1u;
    }

    if (inFlight)
    {
        WaitDmaStripComplete();
    }

    hw.WriteGpio(regs::kPinDisplayCs, true);
    regs::WriteReg(regs::kSpi2DmaConfReg, regs::kSpiDmaAfifoRst | regs::kSpiBufAfifoRst);
    regs::WriteReg(regs::kSpi2DmaConfReg, 0u);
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

void DisplaySt7789::BlitRect(const u16* pixels, u16 x0, u16 y0, u16 x1, u16 y1) noexcept
{
    if (m_dmaReady && BlitRectDma(pixels, x0, y0, x1, y1))
    {
        return;
    }
    BlitBand(pixels, x0, y0, x1, y1);
}

void DisplaySt7789::BlitBand(const u16* pixels, u16 x0, u16 yStart, u16 x1, u16 yEnd) noexcept
{
    HardwareBringup& hw = HardwareBringup::Instance();
    SetWindow(x0, yStart, x1, yEnd);
    SendCommand(0x2C); // RAMWR

    hw.WriteGpio(regs::kPinDisplayCs, false);
    hw.WriteGpio(regs::kPinDisplayDc, true);
    const usize rectWidth = static_cast<usize>((x1 - x0) + 1u);
    usize activeChunk = 0;
    for (u16 y = yStart; y <= yEnd; ++y)
    {
        const u16* row = pixels + (static_cast<usize>(y) * kRecoveryDisplayWidth) + x0;
        for (usize col = 0; col < rectWidth;)
        {
            const usize rem = rectWidth - col;
            const usize chunk = (rem > 32u) ? 32u : rem;
            if (chunk != activeChunk)
            {
                regs::WriteReg(regs::kSpi2MsDlenReg, static_cast<u32>((chunk * 16u) - 1u));
                regs::WriteReg(regs::kSpi2CmdReg, regs::kSpiCmdUpdate);
                WaitSpiFlagClear(regs::kSpiCmdUpdate);
                activeChunk = chunk;
            }
            const usize words = chunk / 2u;
            for (usize w = 0; w < words; ++w)
            {
                const u16 p0 = row[col + (w * 2u)];
                const u16 p1 = row[col + (w * 2u) + 1u];
                const u32 word = static_cast<u32>(p0 >> 8u) | (static_cast<u32>(p0 & 0xFFu) << 8u) |
                                 (static_cast<u32>(p1 >> 8u) << 16u) |
                                 (static_cast<u32>(p1 & 0xFFu) << 24u);
                regs::WriteReg(regs::kSpi2W0Reg + static_cast<u32>(w * 4u), word);
            }
            regs::WriteReg(regs::kSpi2CmdReg, regs::kSpiCmdUsr);
            WaitSpiFlagClear(regs::kSpiCmdUsr);
            col += chunk;
        }
    }
    hw.WriteGpio(regs::kPinDisplayCs, true);
}

} // namespace gbx::bootloader::esp32s3
