#pragma once

#include <array>
#include <string_view>

#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader::esp32s3
{

class EfuseSecurity final : public ISecurityHardware
{
public:
    EfuseSecurity() noexcept = default;

    void Init() noexcept;
    void SetOwnerKeyPresent(bool present) noexcept { m_ownerKeyPresent = present; }

    [[nodiscard]] HardwareSecuritySnapshot ReadSnapshot() const noexcept override;
    [[nodiscard]] std::string_view DeviceSerial() const noexcept;
    [[nodiscard]] std::array<u8, 6> FactoryMac() const noexcept { return m_mac; }

private:
    void FormatSerial() noexcept;

    std::array<u8, 6> m_mac{};
    TextBuffer<17> m_serial{"GBX-000000000000"};
    bool m_ownerKeyPresent{false};
};

} // namespace gbx::bootloader::esp32s3
