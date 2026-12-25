#pragma once

#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader::esp32s3::regs
{

// Verified bare-metal peripheral base addresses for ESP32-S3 (QFN56, rev v0.2).
// Zero FreeRTOS / ESP-IDF OS runtime dependencies.

inline constexpr u32 kUart0Base = 0x60000000;
inline constexpr u32 kGpioBase = 0x60004000;
inline constexpr u32 kEfuseBase = 0x60007000;
inline constexpr u32 kRtcCntlBase = 0x60008000;
inline constexpr u32 kIoMuxBase = 0x60009000;
inline constexpr u32 kI2c0Base = 0x60013000;
inline constexpr u32 kTimg0Base = 0x6001F000;
inline constexpr u32 kTimg1Base = 0x60020000;
inline constexpr u32 kSystimerBase = 0x60023000;
inline constexpr u32 kSpi2Base = 0x60024000;
inline constexpr u32 kUsbSerialJtagBase = 0x60038000;
inline constexpr u32 kUsbWrapBase = 0x60039000;
inline constexpr u32 kUsbOtgBase = 0x60080000;
inline constexpr u32 kSystemBase = 0x600C0000;
inline constexpr u32 kExtmemBase = 0x600C4000;

} // namespace gbx::bootloader::esp32s3::regs
