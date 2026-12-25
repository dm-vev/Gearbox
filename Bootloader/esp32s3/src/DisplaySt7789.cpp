#include "gbx/Bootloader/Esp32S3/DisplaySt7789.hpp"

#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/Registers.hpp"

namespace gbx::bootloader::esp32s3
{

void DisplaySt7789::Init() noexcept
{
    if (m_initialized)
    {
        return;
    }

    HardwareBringup& hw = HardwareBringup::Instance();

    // Ensure competing SPI2 chip-selects are deasserted before touching the bus.
    hw.ConfigureGpioOutput(regs::kPinLoraCs, true);
    hw.ConfigureGpioOutput(regs::kPinMicroSdCs, true);
    hw.ConfigureGpioOutput(regs::kPinDisplayCs, true);
    hw.ConfigureGpioOutput(regs::kPinDisplayDc, false);
    hw.ConfigureGpioOutput(regs::kPinDisplayBacklight, false);

    // Route SPI2 signals through the GPIO matrix with 40 mA drive on SCK/MOSI for 40 MHz integrity.
    hw.ConfigureGpioOutput(regs::kPinSpiSck, false);
    hw.ConfigureGpioOutput(regs::kPinSpiMosi, false);
    hw.ConfigureGpioInputPullup(regs::kPinSpiMiso);
    regs::ClearBits(regs::IoMuxRegForGpio(regs::kPinSpiSck), regs::kIoMuxFunDrvMask);
    regs::SetBits(regs::IoMuxRegForGpio(regs::kPinSpiSck), 3u << regs::kIoMuxFunDrvShift);
    regs::ClearBits(regs::IoMuxRegForGpio(regs::kPinSpiMosi), regs::kIoMuxFunDrvMask);
    regs::SetBits(regs::IoMuxRegForGpio(regs::kPinSpiMosi), 3u << regs::kIoMuxFunDrvShift);
    regs::WriteReg(regs::GpioFuncOutSelReg(regs::kPinSpiSck), regs::kSigFspiClkOut);
    regs::WriteReg(regs::GpioFuncOutSelReg(regs::kPinSpiMosi), regs::kSigFspiDOut);
    regs::WriteReg(regs::GpioFuncInSelReg(regs::kSigFspiQIn),
                   regs::kGpioInSelMatrixEnable | regs::kPinSpiMiso);

    // Enable SPI2 clock and pulse peripheral reset.
    regs::SetBits(regs::kSystemPeripClkEn0Reg, regs::kSystemSpi2ClkEn);
    regs::SetBits(regs::kSystemPeripRstEn0Reg, regs::kSystemSpi2Rst);
    regs::ClearBits(regs::kSystemPeripRstEn0Reg, regs::kSystemSpi2Rst);

    // Clock SPI2 directly from 40 MHz XTAL (40 MHz SCLK).
    regs::WriteReg(regs::kSpi2ClkGateReg, regs::kSpiClkGateEn | regs::kSpiClkGateMstActive);
    regs::WriteReg(regs::kSpi2ClockReg, regs::kSpiClockEquSysclk);
    regs::WriteReg(regs::kSpi2CtrlReg, 0);
    regs::WriteReg(regs::kSpi2UserReg, regs::kSpiUserUsrMosi);
    regs::WriteReg(regs::kSpi2User1Reg, 0);
    regs::WriteReg(regs::kSpi2MiscReg, regs::kSpiMiscAllCsDis);
    regs::WriteReg(regs::kSpi2DmaConfReg, regs::kSpiDmaAfifoRst | regs::kSpiBufAfifoRst);
    regs::WriteReg(regs::kSpi2DmaConfReg, 0);
    regs::WriteReg(regs::kSpi2CmdReg, regs::kSpiCmdUpdate);

    u32 updateSpins = 200000;
    while ((regs::ReadReg(regs::kSpi2CmdReg) & regs::kSpiCmdUpdate) != 0)
    {
        if (--updateSpins == 0)
        {
            break;
        }
    }

    SendPanelInitSequence(hw);
    SetBacklight(true);
    m_hasPrevFrame = false;
    m_rowHashes.fill(0);
    m_initialized = true;
}

void DisplaySt7789::SendPanelInitSequence(HardwareBringup& hw) noexcept
{
    // ST7789V IPS landscape initialization sequence (320x240, MADCTL=0x60, RGB565).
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

void DisplaySt7789::WaitSpiIdle() const noexcept
{
    u32 spins = 200000;
    while ((regs::ReadReg(regs::kSpi2CmdReg) & regs::kSpiCmdUsr) != 0)
    {
        if (--spins == 0)
        {
            return;
        }
    }
}

void DisplaySt7789::SetWindow(u16 x0, u16 y0, u16 x1, u16 y1) noexcept
{
    const u8 caset[4] = {
        static_cast<u8>(x0 >> 8),
        static_cast<u8>(x0 & 0xFF),
        static_cast<u8>(x1 >> 8),
        static_cast<u8>(x1 & 0xFF),
    };
    const u8 raset[4] = {
        static_cast<u8>(y0 >> 8),
        static_cast<u8>(y0 & 0xFF),
        static_cast<u8>(y1 >> 8),
        static_cast<u8>(y1 & 0xFF),
    };

    SendCommand(0x2A); // CASET
    SendData(caset, sizeof(caset));
    SendCommand(0x2B); // RASET
    SendData(raset, sizeof(raset));
}

void DisplaySt7789::WriteSpiBytes(const u8* data, usize len) noexcept
{
    if (data == nullptr || len == 0)
    {
        return;
    }

    usize offset = 0;
    while (offset < len)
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
        u32 updateSpins = 200000;
        while ((regs::ReadReg(regs::kSpi2CmdReg) & regs::kSpiCmdUpdate) != 0)
        {
            if (--updateSpins == 0)
            {
                break;
            }
        }
        regs::WriteReg(regs::kSpi2CmdReg, regs::kSpiCmdUsr);
        WaitSpiIdle();
        offset += chunk;
    }
}

void DisplaySt7789::SendCommand(u8 cmd) noexcept
{
    HardwareBringup& hw = HardwareBringup::Instance();
    hw.WriteGpio(regs::kPinDisplayCs, false);
    hw.WriteGpio(regs::kPinDisplayDc, false);
    WriteSpiBytes(&cmd, 1);
    hw.WriteGpio(regs::kPinDisplayCs, true);
}

void DisplaySt7789::SendData(const u8* data, usize len) noexcept
{
    HardwareBringup& hw = HardwareBringup::Instance();
    hw.WriteGpio(regs::kPinDisplayCs, false);
    hw.WriteGpio(regs::kPinDisplayDc, true);
    WriteSpiBytes(data, len);
    hw.WriteGpio(regs::kPinDisplayCs, true);
}

u32 DisplaySt7789::HashScanline(const u16* row) noexcept
{
    u32 hash = 2166136261u;
    for (usize x = 0; x < kRecoveryDisplayWidth; x += 2)
    {
        const u32 pair = static_cast<u32>(row[x]) | (static_cast<u32>(row[x + 1]) << 16);
        hash ^= pair;
        hash *= 16777619u;
    }
    return hash;
}

void DisplaySt7789::BlitBand(const u16* pixels, u16 yStart, u16 yEnd) noexcept
{
    HardwareBringup& hw = HardwareBringup::Instance();
    SetWindow(0, yStart, kRecoveryDisplayWidth - 1, yEnd);
    SendCommand(0x2C); // RAMWR

    hw.WriteGpio(regs::kPinDisplayCs, false);
    hw.WriteGpio(regs::kPinDisplayDc, true);

    // Width 320 is an exact multiple of 32 pixels (10 bursts/row), so SPI_UPDATE runs ONCE per
    // band.
    constexpr usize kBurstPixels = 32;
    regs::WriteReg(regs::kSpi2MsDlenReg, static_cast<u32>((kBurstPixels * 16) - 1));
    regs::WriteReg(regs::kSpi2CmdReg, regs::kSpiCmdUpdate);
    u32 updateSpins = 200000;
    while ((regs::ReadReg(regs::kSpi2CmdReg) & regs::kSpiCmdUpdate) != 0)
    {
        if (--updateSpins == 0)
        {
            break;
        }
    }

    const usize startPixel = static_cast<usize>(yStart) * static_cast<usize>(kRecoveryDisplayWidth);
    const usize endPixel = static_cast<usize>(yEnd + 1) * static_cast<usize>(kRecoveryDisplayWidth);

    for (usize idx = startPixel; idx < endPixel; idx += kBurstPixels)
    {
        for (usize w = 0; w < 16; ++w)
        {
            const u16 p0 = pixels[idx + (w * 2)];
            const u16 p1 = pixels[idx + (w * 2) + 1];
            const u32 word = static_cast<u32>(p0 >> 8) | (static_cast<u32>(p0 & 0xFF) << 8) |
                             (static_cast<u32>(p1 >> 8) << 16) |
                             (static_cast<u32>(p1 & 0xFF) << 24);
            regs::WriteReg(regs::kSpi2W0Reg + static_cast<u32>(w * 4), word);
        }

        regs::WriteReg(regs::kSpi2CmdReg, regs::kSpiCmdUsr);
        WaitSpiIdle();
    }

    hw.WriteGpio(regs::kPinDisplayCs, true);
}

void DisplaySt7789::BlitRgb565(const u16* pixels) noexcept
{
    if (!m_initialized || pixels == nullptr)
    {
        return;
    }

    if (!m_hasPrevFrame)
    {
        for (u16 y = 0; y < kRecoveryDisplayHeight; ++y)
        {
            m_rowHashes[y] = HashScanline(pixels + (static_cast<usize>(y) * kRecoveryDisplayWidth));
        }
        BlitBand(pixels, 0, kRecoveryDisplayHeight - 1);
        m_hasPrevFrame = true;
        return;
    }

    // Diff scanline hashes and coalesce adjacent dirty rows (bridging 1-2 clean rows per band).
    bool inBand = false;
    u16 bandStart = 0;
    u16 bandEnd = 0;
    u16 cleanGap = 0;

    for (u16 y = 0; y < kRecoveryDisplayHeight; ++y)
    {
        const u32 hash = HashScanline(pixels + (static_cast<usize>(y) * kRecoveryDisplayWidth));
        const bool dirty = (hash != m_rowHashes[y]);
        m_rowHashes[y] = hash;

        if (dirty)
        {
            if (!inBand)
            {
                inBand = true;
                bandStart = y;
            }
            bandEnd = y;
            cleanGap = 0;
        }
        else if (inBand)
        {
            ++cleanGap;
            if (cleanGap > 2)
            {
                BlitBand(pixels, bandStart, bandEnd);
                inBand = false;
                cleanGap = 0;
            }
        }
    }

    if (inBand)
    {
        BlitBand(pixels, bandStart, bandEnd);
    }
}

void DisplaySt7789::SetBacklight(bool enabled) noexcept
{
    HardwareBringup::Instance().WriteGpio(regs::kPinDisplayBacklight, enabled);
}

} // namespace gbx::bootloader::esp32s3
