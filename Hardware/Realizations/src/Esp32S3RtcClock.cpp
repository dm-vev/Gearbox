/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3RtcClock.cpp
 *
 * Bare-metal ESP32-S3 RTC counter, sleep wake timer, and RTC slow-SRAM anchor.
 */

#include "gbx/Hardware/Realizations/Esp32S3RtcClock.hpp"

#include <array>

#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Crc32.hpp"

namespace gbx::hardware::realizations
{
namespace
{

using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;

#if defined(GEARBOX_TARGET_ESP32S3)
constexpr std::uint32_t kRtcCntlBase = 0x60008000U;
constexpr std::uint32_t kRtcSlpTimer0Reg = kRtcCntlBase + 0x04U;
constexpr std::uint32_t kRtcSlpTimer1Reg = kRtcCntlBase + 0x08U;
constexpr std::uint32_t kRtcTimeUpdateReg = kRtcCntlBase + 0x0CU;
constexpr std::uint32_t kRtcTimeLow0Reg = kRtcCntlBase + 0x10U;
constexpr std::uint32_t kRtcTimeHigh0Reg = kRtcCntlBase + 0x14U;
constexpr std::uint32_t kRtcIntRawReg = kRtcCntlBase + 0x44U;
constexpr std::uint32_t kRtcIntClrReg = kRtcCntlBase + 0x4CU;
constexpr std::uint32_t kRtcTimeUpdateBit = 1U << 31U;
constexpr std::uint32_t kRtcTimeValidIntBit = 1U << 4U;
constexpr std::uint32_t kRtcMainTimerAlarmEn = 1U << 16U;

// Dedicated 32-byte retention slot near top of ESP32-S3 8 KiB RTC Slow SRAM
// (0x50000000..0x50001FFF).
constexpr std::uint32_t kRtcSlowMemEpochAddr = 0x50001F80U;

[[nodiscard]] inline std::uint32_t MmioRead(std::uint32_t addr) noexcept
{
    return *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(addr));
}

inline void MmioWrite(std::uint32_t addr, std::uint32_t val) noexcept
{
    *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(addr)) = val;
}

void WriteSlowMemoryRecord(const RtcSlowEpochRecord& rec) noexcept
{
    std::array<std::uint8_t, 32U> raw{};
    foundation::write_little_endian_u32(raw.data() + 0U, rec.magic);
    foundation::write_little_endian_u16(raw.data() + 4U, rec.version);
    foundation::write_little_endian_u16(raw.data() + 6U, rec.syncSourceRaw);
    foundation::write_little_endian_u64(raw.data() + 8U,
                                        static_cast<std::uint64_t>(rec.anchorUnixSeconds));
    foundation::write_little_endian_u64(raw.data() + 16U, rec.anchorRtcUs);
    foundation::write_little_endian_u32(raw.data() + 24U,
                                        static_cast<std::uint32_t>(rec.tzOffsetSeconds));
    foundation::write_little_endian_u32(raw.data() + 28U, rec.crc32);
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        MmioWrite(kRtcSlowMemEpochAddr + static_cast<std::uint32_t>(i * 4U),
                  foundation::read_little_endian_u32(raw.data() + (i * 4U)));
    }
}

void ReadSlowMemoryRecord(RtcSlowEpochRecord& outRec) noexcept
{
    std::array<std::uint8_t, 32U> raw{};
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        foundation::write_little_endian_u32(
            raw.data() + (i * 4U),
            MmioRead(kRtcSlowMemEpochAddr + static_cast<std::uint32_t>(i * 4U)));
    }
    outRec.magic = foundation::read_little_endian_u32(raw.data() + 0U);
    outRec.version = foundation::read_little_endian_u16(raw.data() + 4U);
    outRec.syncSourceRaw = foundation::read_little_endian_u16(raw.data() + 6U);
    outRec.anchorUnixSeconds =
        static_cast<std::int64_t>(foundation::read_little_endian_u64(raw.data() + 8U));
    outRec.anchorRtcUs = foundation::read_little_endian_u64(raw.data() + 16U);
    outRec.tzOffsetSeconds =
        static_cast<std::int32_t>(foundation::read_little_endian_u32(raw.data() + 24U));
    outRec.crc32 = foundation::read_little_endian_u32(raw.data() + 28U);
}

[[nodiscard]] std::uint64_t ReadHardwareRtcTicks() noexcept
{
    MmioWrite(kRtcIntClrReg, kRtcTimeValidIntBit);
    MmioWrite(kRtcTimeUpdateReg, kRtcTimeUpdateBit);
    for (std::uint32_t spin = 0U; spin < 512U; ++spin)
    {
        if ((MmioRead(kRtcIntRawReg) & kRtcTimeValidIntBit) != 0U)
        {
            break;
        }
    }
    const std::uint64_t lo = MmioRead(kRtcTimeLow0Reg);
    const std::uint64_t hi = MmioRead(kRtcTimeHigh0Reg) & 0xFFFFU;
    return (hi << 32U) | lo;
}
#endif

} // namespace

std::uint32_t RtcSlowEpochRecord::ComputeCrc32() const noexcept
{
    std::array<std::uint8_t, 28U> raw{};
    foundation::write_little_endian_u32(raw.data() + 0U, magic);
    foundation::write_little_endian_u16(raw.data() + 4U, version);
    foundation::write_little_endian_u16(raw.data() + 6U, syncSourceRaw);
    foundation::write_little_endian_u64(raw.data() + 8U,
                                        static_cast<std::uint64_t>(anchorUnixSeconds));
    foundation::write_little_endian_u64(raw.data() + 16U, anchorRtcUs);
    foundation::write_little_endian_u32(raw.data() + 24U,
                                        static_cast<std::uint32_t>(tzOffsetSeconds));
    return foundation::Crc32::Compute(raw);
}

void RtcSlowEpochRecord::Seal() noexcept
{
    magic = kMagic;
    version = kVersion;
    crc32 = ComputeCrc32();
}

bool RtcSlowEpochRecord::VerifyIntegrity() const noexcept
{
    return magic == kMagic && version == kVersion && crc32 == ComputeCrc32();
}

Esp32S3RtcClock::Esp32S3RtcClock(IRtcHardwarePort* port) noexcept
    : m_port(port)
{
}

std::uint64_t Esp32S3RtcClock::ReadMonotonicRtcUs() const noexcept
{
    if (m_port != nullptr)
    {
        return m_port->ReadRtcCounterUs();
    }
#if defined(GEARBOX_TARGET_ESP32S3)
    return TicksToMicros(ReadHardwareRtcTicks(), kDefaultSlowClkHz);
#else
    return 0ULL;
#endif
}

Status Esp32S3RtcClock::SaveEpochAnchor(std::int64_t unixSeconds, std::int32_t tzOffsetSeconds,
                                        std::uint16_t syncSourceRaw) noexcept
{
    if (unixSeconds < 0LL)
    {
        return StatusCode::InvalidArgument;
    }
    RtcSlowEpochRecord rec{};
    rec.syncSourceRaw = syncSourceRaw;
    rec.anchorUnixSeconds = unixSeconds;
    rec.anchorRtcUs = ReadMonotonicRtcUs();
    rec.tzOffsetSeconds = tzOffsetSeconds;
    rec.Seal();

    if (m_port != nullptr)
    {
        return m_port->WriteSlowRecord(rec);
    }
#if defined(GEARBOX_TARGET_ESP32S3)
    WriteSlowMemoryRecord(rec);
    return Status::ok();
#else
    return StatusCode::NotSupported;
#endif
}

Expected<RtcSlowEpochRecord> Esp32S3RtcClock::LoadEpochAnchor() const noexcept
{
    RtcSlowEpochRecord rec{};
    if (m_port != nullptr)
    {
        if (!m_port->ReadSlowRecord(rec))
        {
            return foundation::unexpected(Status{StatusCode::NotFound});
        }
    }
    else
    {
#if defined(GEARBOX_TARGET_ESP32S3)
        ReadSlowMemoryRecord(rec);
#else
        return foundation::unexpected(Status{StatusCode::NotSupported});
#endif
    }
    if (!rec.VerifyIntegrity())
    {
        return foundation::unexpected(Status{StatusCode::ChecksumMismatch});
    }
    return rec;
}

Expected<std::int64_t> Esp32S3RtcClock::ComputeCurrentUtcSeconds() const noexcept
{
    const auto recRes = LoadEpochAnchor();
    if (!recRes.has_value())
    {
        return foundation::unexpected(recRes.error());
    }
    const RtcSlowEpochRecord& rec = recRes.value();
    const std::uint64_t nowUs = ReadMonotonicRtcUs();
    const std::uint64_t elapsedSec =
        (nowUs >= rec.anchorRtcUs) ? ((nowUs - rec.anchorRtcUs) / 1000000ULL) : 0ULL;
    return rec.anchorUnixSeconds + static_cast<std::int64_t>(elapsedSec);
}

Status Esp32S3RtcClock::ArmWakeupAfterUs(std::uint64_t deltaUs) noexcept
{
    if (deltaUs == 0ULL)
    {
        return StatusCode::InvalidArgument;
    }
    if (m_port != nullptr)
    {
        return m_port->ArmRtcWakeAlarmUs(deltaUs);
    }
#if defined(GEARBOX_TARGET_ESP32S3)
    const std::uint64_t targetTicks =
        ReadHardwareRtcTicks() + MicrosToTicks(deltaUs, kDefaultSlowClkHz);
    MmioWrite(kRtcSlpTimer0Reg, static_cast<std::uint32_t>(targetTicks & 0xFFFFFFFFULL));
    MmioWrite(kRtcSlpTimer1Reg,
              static_cast<std::uint32_t>((targetTicks >> 32U) & 0xFFFFU) | kRtcMainTimerAlarmEn);
    return Status::ok();
#else
    return StatusCode::NotSupported;
#endif
}

Status Esp32S3RtcClock::CancelWakeup() noexcept
{
    if (m_port != nullptr)
    {
        return m_port->CancelRtcWakeAlarm();
    }
#if defined(GEARBOX_TARGET_ESP32S3)
    MmioWrite(kRtcSlpTimer1Reg, MmioRead(kRtcSlpTimer1Reg) & ~kRtcMainTimerAlarmEn);
    return Status::ok();
#else
    return StatusCode::NotSupported;
#endif
}

} // namespace gbx::hardware::realizations
