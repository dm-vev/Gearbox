#pragma once

#include <array>

#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader::esp32s3
{

class HardwareBringup;

class DisplaySt7789 final : public IBootDisplay
{
public:
    DisplaySt7789() noexcept = default;

    void Init() noexcept;

    [[nodiscard]] u16 Width() const noexcept override { return kRecoveryDisplayWidth; }
    [[nodiscard]] u16 Height() const noexcept override { return kRecoveryDisplayHeight; }
    void BlitRgb565(const u16* pixels) noexcept override;
    void SetBacklight(bool enabled) noexcept override;

private:
    void SendPanelInitSequence(HardwareBringup& hw) noexcept;
    void SetWindow(u16 x0, u16 y0, u16 x1, u16 y1) noexcept;
    void BlitBand(const u16* pixels, u16 yStart, u16 yEnd) noexcept;
    [[nodiscard]] static u32 HashScanline(const u16* row) noexcept;
    void SendCommand(u8 cmd) noexcept;
    void SendData(const u8* data, usize len) noexcept;
    void WriteSpiBytes(const u8* data, usize len) noexcept;
    void WaitSpiIdle() const noexcept;

    bool m_initialized{false};
    bool m_hasPrevFrame{false};
    std::array<u32, kRecoveryDisplayHeight> m_rowHashes{};
};

} // namespace gbx::bootloader::esp32s3
