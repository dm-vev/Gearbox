#pragma once

#include <string_view>

#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader::esp32s3
{

class HardwareBringup
{
public:
    constexpr HardwareBringup() noexcept = default;

    static HardwareBringup& Instance() noexcept;

    void EarlyInit() noexcept;
    void DisableWatchdogs() noexcept;
    void ConfigureWatchdog(u32 timeoutMs) noexcept;
    void FeedWatchdog() noexcept;
    void DisableActiveWatchdog() noexcept;
    void EnableSystimer() noexcept;
    void LatchBoardPower() noexcept;

    void ConfigureGpioOutput(u8 gpio, bool initialHigh) noexcept;
    void ConfigureGpioInputPullup(u8 gpio) noexcept;
    void WriteGpio(u8 gpio, bool high) noexcept;
    [[nodiscard]] bool ReadGpio(u8 gpio) const noexcept;

    void SetUsbSerialEnabled(bool enabled) noexcept;
    void LogChar(char ch) noexcept;
    void Log(std::string_view text) noexcept;
    void LogLine(std::string_view text) noexcept;
    void LogHex(u32 value) noexcept;

    void DelayUs(u32 us) const noexcept;
    [[nodiscard]] u32 MonotonicMs() const noexcept;
    [[nodiscard]] u32 ResetReasonCpu0() const noexcept;
    [[nodiscard]] u32 CpuFrequencyMhz() const noexcept;

    void Reboot() noexcept;
    void PowerOff() noexcept;

private:
    void FlushUsbSerial() noexcept;
    void WriteUsbSerialChar(char ch) noexcept;
    void WriteUart0Char(char ch) const noexcept;

    bool m_usbSerialEnabled{true};
    u32 m_usbSerialPending{0};
};

} // namespace gbx::bootloader::esp32s3
