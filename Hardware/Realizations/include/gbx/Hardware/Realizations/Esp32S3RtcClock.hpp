/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3RtcClock.hpp
 *
 * Hardware RTC counter, deep-sleep wake timer, and slow-memory epoch anchor.
 */

#pragma once

#include <cstdint>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::hardware::realizations
{

// 32-byte CRC32-sealed RTC slow-memory wall-clock anchor surviving warm reboot and deep sleep.
struct RtcSlowEpochRecord
{
    static constexpr std::uint32_t kMagic = 0x52544336U;
    static constexpr std::uint16_t kVersion = 1U;

    std::uint32_t magic{kMagic};
    std::uint16_t version{kVersion};
    std::uint16_t syncSourceRaw{0U};
    std::int64_t anchorUnixSeconds{0LL};
    std::uint64_t anchorRtcUs{0ULL};
    std::int32_t tzOffsetSeconds{0};
    std::uint32_t crc32{0U};

    [[nodiscard]] std::uint32_t ComputeCrc32() const noexcept;
    void Seal() noexcept;
    [[nodiscard]] bool VerifyIntegrity() const noexcept;
};

static_assert(sizeof(RtcSlowEpochRecord) == 32U);

// Low-level RTC timer, wake alarm, and RTC slow-memory transport boundary.
class IRtcHardwarePort
{
public:
    virtual ~IRtcHardwarePort() = default;

    [[nodiscard]] virtual std::uint64_t ReadRtcCounterUs() const noexcept = 0;
    [[nodiscard]] virtual foundation::Status ArmRtcWakeAlarmUs(std::uint64_t deltaUs) noexcept = 0;
    [[nodiscard]] virtual foundation::Status CancelRtcWakeAlarm() noexcept = 0;
    [[nodiscard]] virtual bool ReadSlowRecord(RtcSlowEpochRecord& outRecord) const noexcept = 0;
    [[nodiscard]] virtual foundation::Status
    WriteSlowRecord(const RtcSlowEpochRecord& record) noexcept = 0;
};

// Bare-metal ESP32-S3 RTC hardware timer + RTC_SLOW_MEM epoch persistence realization.
class Esp32S3RtcClock
{
public:
    static constexpr std::uint32_t kDefaultSlowClkHz = 150000U;

    explicit Esp32S3RtcClock(IRtcHardwarePort* port = nullptr) noexcept;

    [[nodiscard]] std::uint64_t ReadMonotonicRtcUs() const noexcept;

    [[nodiscard]] foundation::Status SaveEpochAnchor(std::int64_t unixSeconds,
                                                     std::int32_t tzOffsetSeconds,
                                                     std::uint16_t syncSourceRaw) noexcept;

    [[nodiscard]] foundation::Expected<RtcSlowEpochRecord> LoadEpochAnchor() const noexcept;

    [[nodiscard]] foundation::Expected<std::int64_t> ComputeCurrentUtcSeconds() const noexcept;

    [[nodiscard]] foundation::Status ArmWakeupAfterUs(std::uint64_t deltaUs) noexcept;
    [[nodiscard]] foundation::Status CancelWakeup() noexcept;

    [[nodiscard]] static constexpr std::uint64_t
    TicksToMicros(std::uint64_t rtcTicks, std::uint32_t slowClkHz = kDefaultSlowClkHz) noexcept
    {
        return (slowClkHz == 0U) ? 0ULL : ((rtcTicks * 1000000ULL) / slowClkHz);
    }

    [[nodiscard]] static constexpr std::uint64_t
    MicrosToTicks(std::uint64_t deltaUs, std::uint32_t slowClkHz = kDefaultSlowClkHz) noexcept
    {
        return (deltaUs * static_cast<std::uint64_t>(slowClkHz)) / 1000000ULL;
    }

private:
    IRtcHardwarePort* m_port{nullptr};
};

} // namespace gbx::hardware::realizations
