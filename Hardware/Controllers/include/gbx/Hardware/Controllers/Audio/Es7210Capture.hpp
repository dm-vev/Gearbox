// Layer: Hardware Controllers — ES7210 stereo ADC in I2S slave mode.
#pragma once
#include "gbx/Hardware/Controllers/Audio/Es7210MicAdcController.hpp"
namespace gbx::hardware::controllers
{
struct Es7210Capture
{
    using Byte = std::uint8_t;
    using Reg = Es7210Registers;
    void* context{};
    bool (*read)(void*, Byte, Byte&) noexcept {};
    bool (*write)(void*, Byte, Byte) noexcept {};

    [[nodiscard]] foundation::Status Probe() const noexcept
    {
        Byte hi{}, lo{};
        if (!read || !write || !read(context, Reg::kChipIdHigh, hi) ||
            !read(context, Reg::kChipIdLow, lo) || hi != 0x72 || lo != 0x10)
            return foundation::StatusCode::DeviceOffline;
        return foundation::Status::ok();
    }

    [[nodiscard]] foundation::Status Start() const noexcept
    {
        if (auto st = Probe(); !st.is_ok())
            return st;
        // 4.096 MHz MCLK, 16 kHz LRCK, 16-bit Philips slots, MIC1/2 at +24 dB.
        constexpr Byte setup[][2] = {{Reg::kResetControl, 0xff},
                                     {Reg::kResetControl, 0x41},
                                     {Reg::kClockOffControl, 0x3f},
                                     {Reg::kAdc12MuteRange, 0x03},
                                     {Reg::kTimeControl0, 0x30},
                                     {Reg::kTimeControl1, 0x30},
                                     {Reg::kModeConfiguration, 0},
                                     {Reg::kMainClockControl, 0xc1},
                                     {Reg::kOversamplingRatio, 0x20},
                                     {Reg::kLrckDividerHigh, 1},
                                     {Reg::kLrckDividerLow, 0},
                                     {Reg::kSdpInterface1, 0x60},
                                     {Reg::kSdpInterface2, 0},
                                     {Reg::kAnalogSystemPower, 0x43},
                                     {Reg::kMicBias12, 0x70},
                                     {Reg::kMic1Gain, 0x18},
                                     {Reg::kMic2Gain, 0x18},
                                     {0x47, 0x08},
                                     {0x48, 0x08},
                                     {Reg::kMicPowerEnable, 0},
                                     {0x4c, 0xff},
                                     {Reg::kPowerDownControl, 0},
                                     {Reg::kClockOffControl, 0x34},
                                     {Reg::kResetControl, 0x71},
                                     {Reg::kResetControl, 0x41},
                                     {Reg::kAdc12MuteRange, 0}};
        for (const auto& pair : setup)
            if (!write(context, pair[0], pair[1]))
                return foundation::StatusCode::InputOutputError;
        Byte format{};
        if (!read(context, Reg::kSdpInterface1, format) || format != 0x60)
            return foundation::StatusCode::HardwareFault;
        return foundation::Status::ok();
    }

    [[nodiscard]] foundation::Status Stop() const noexcept
    {
        if (!write)
            return foundation::StatusCode::DeviceOffline;
        const bool muted = write(context, Reg::kAdc12MuteRange, 3);
        const bool off = write(context, Reg::kMicPowerEnable, 0xff);
        return write(context, Reg::kClockOffControl, 0x7f) && off && muted
                   ? foundation::StatusCode::Ok
                   : foundation::StatusCode::InputOutputError;
    }
};
} // namespace gbx::hardware::controllers
