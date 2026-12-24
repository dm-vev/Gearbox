#pragma once

#include <string_view>

#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader::esp32s3
{

class UsbFastbootDevice final : public IBootTransport
{
public:
    UsbFastbootDevice() noexcept = default;

    void Init(std::string_view serialNumber) noexcept;
    void Poll() noexcept;

    [[nodiscard]] usize AvailableBytes() noexcept override;
    [[nodiscard]] usize Read(u8* dst, usize maxLen) noexcept override;
    [[nodiscard]] usize Write(const u8* src, usize len) noexcept override;
    [[nodiscard]] bool IsConnected() noexcept override;
    [[nodiscard]] u32 LinkSpeedMbps() const noexcept override { return 12; }

private:
    void SwitchPhyToOtg() noexcept;

    bool m_initialized{false};
};

} // namespace gbx::bootloader::esp32s3
