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
    void SetBacklight(bool enabled) noexcept override { SetBacklightPercent(enabled ? 100U : 0U); }
    void SetBacklightPercent(u8 percent) noexcept;
    void SetPanelIdleMode(bool idle8Color) noexcept;
    void EnterSleep() noexcept;
    void ExitSleep(u8 restoreBacklightPercent) noexcept;

    [[nodiscard]] u16 LastBlitDirtyRows() const noexcept { return m_lastBlitDirtyRows; }
    [[nodiscard]] bool IsSleeping() const noexcept { return m_sleeping; }
    [[nodiscard]] u8 BacklightPercent() const noexcept { return m_backlightPercent; }
    [[nodiscard]] bool IsIdle8Color() const noexcept { return m_idle8Color; }

private:
    void SendPanelInitSequence(HardwareBringup& hw) noexcept;
    void SetWindow(u16 x0, u16 y0, u16 x1, u16 y1) noexcept;
    void BlitBand(const u16* pixels, u16 yStart, u16 yEnd) noexcept;
    [[nodiscard]] static u32 HashScanline(const u16* row) noexcept;
    void SendSpiFrame(bool isData, const u8* data, usize len) noexcept;
    void SendCommand(u8 cmd) noexcept { SendSpiFrame(false, &cmd, 1); }
    void SendData(const u8* data, usize len) noexcept { SendSpiFrame(true, data, len); }
    void WriteSpiBytes(const u8* data, usize len) noexcept;
    void WaitSpiFlagClear(u32 mask) const noexcept;

    bool m_initialized{false};
    bool m_hasPrevFrame{false};
    bool m_sleeping{false};
    bool m_idle8Color{false};
    u8 m_backlightPercent{0};
    u16 m_lastBlitDirtyRows{0};
    std::array<u32, kRecoveryDisplayHeight> m_rowHashes{};
};

} // namespace gbx::bootloader::esp32s3
