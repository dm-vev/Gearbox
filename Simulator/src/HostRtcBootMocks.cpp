/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   HostRtcBootMocks.cpp
 *
 * Linux monotonic/UTC RTC port, in-memory boot metadata flash, and host
 * `FlashStorage` stub definitions backing `HostOsRuntime`.
 */

#include "gbx/Simulator/HostStorageBackends.hpp"

#include <array>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <unistd.h>

#include "gbx/Bootloader/BootPartitionTable.hpp"
#include "gbx/Bootloader/Esp32S3/FlashStorage.hpp"

#if !defined(__XTENSA__)
namespace gbx::bootloader::esp32s3
{
foundation::Status FlashStorage::Init() noexcept
{
    m_initialized = true;
    return foundation::Status::ok();
}
u32 FlashStorage::TotalBytes() const noexcept
{
    return kInternalFlashTotalBytes;
}
u32 FlashStorage::SectorBytes() const noexcept
{
    return kDefaultFlashSectorBytes;
}
foundation::Status FlashStorage::Read(u32, u8*, usize) noexcept
{
    return foundation::StatusCode::NotSupported;
}
foundation::Status FlashStorage::EraseSector(u32) noexcept
{
    return foundation::StatusCode::NotSupported;
}
foundation::Status FlashStorage::Write(u32, const u8*, usize) noexcept
{
    return foundation::StatusCode::NotSupported;
}
} // namespace gbx::bootloader::esp32s3
#endif

namespace gbx::simulator
{

std::uint64_t HostRtcHardwarePort::ReadRtcCounterUs() const noexcept
{
    struct timespec ts
    {
    };
    (void)::clock_gettime(CLOCK_MONOTONIC, &ts);
    return (static_cast<std::uint64_t>(ts.tv_sec) * 1000000ULL) +
           (static_cast<std::uint64_t>(ts.tv_nsec) / 1000ULL);
}

foundation::Status HostRtcHardwarePort::ArmRtcWakeAlarmUs(std::uint64_t deltaUs) noexcept
{
    m_lastWakeDeltaUs = deltaUs;
    m_wakeArmed = true;
    return foundation::Status::ok();
}

foundation::Status HostRtcHardwarePort::CancelRtcWakeAlarm() noexcept
{
    m_wakeArmed = false;
    return foundation::Status::ok();
}

bool HostRtcHardwarePort::ReadSlowRecord(
    hardware::realizations::RtcSlowEpochRecord& out) const noexcept
{
    if (!m_hasRecord)
    {
        return false;
    }
    out = m_record;
    return true;
}

foundation::Status
HostRtcHardwarePort::WriteSlowRecord(const hardware::realizations::RtcSlowEpochRecord& rec) noexcept
{
    m_record = rec;
    m_hasRecord = true;
    return foundation::Status::ok();
}

std::int64_t HostRtcHardwarePort::ReadHostUtcSeconds() noexcept
{
    return static_cast<std::int64_t>(::time(nullptr));
}

std::int16_t HostRtcHardwarePort::ReadHostTzOffsetMinutes() noexcept
{
    const std::time_t now = ::time(nullptr);
    struct tm localTm
    {
    };
    if (::localtime_r(&now, &localTm) == nullptr)
    {
        return 0;
    }
    return static_cast<std::int16_t>(localTm.tm_gmtoff / 60L);
}

foundation::Status HostBootFlash::Open(std::string_view stateDirPath) noexcept
{
    Close();
    std::array<char, 320U> path{};
    const int n = std::snprintf(path.data(), path.size(), "%.*s/boot_meta.bin",
                                static_cast<int>(stateDirPath.size()), stateDirPath.data());
    if (n <= 0 || static_cast<std::size_t>(n) >= path.size())
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_mem.fill(0xFFU);
    const int fd = ::open(path.data(), O_RDWR | O_CREAT, 0644);
    if (fd < 0)
    {
        return foundation::StatusCode::InputOutputError;
    }
    m_fd = fd;
    const ssize_t got = ::pread(m_fd, m_mem.data(), m_mem.size(), 0);
    if (got != static_cast<ssize_t>(m_mem.size()))
    {
        return Flush();
    }
    return foundation::Status::ok();
}

void HostBootFlash::Close() noexcept
{
    if (m_fd >= 0)
    {
        (void)Flush();
        (void)::close(m_fd);
        m_fd = -1;
    }
}

foundation::Status HostBootFlash::Flush() noexcept
{
    if (m_fd < 0)
    {
        return foundation::Status::ok();
    }
    const ssize_t w = ::pwrite(m_fd, m_mem.data(), m_mem.size(), 0);
    return (w == static_cast<ssize_t>(m_mem.size()))
               ? foundation::Status::ok()
               : foundation::Status{foundation::StatusCode::InputOutputError};
}

foundation::Status HostBootFlash::Read(bootloader::u32 off, bootloader::u8* dst,
                                       bootloader::usize len) noexcept
{
    if (dst == nullptr || off > m_mem.size() || len > (m_mem.size() - off))
    {
        return foundation::StatusCode::OutOfRange;
    }
    std::memcpy(dst, m_mem.data() + off, len);
    return foundation::Status::ok();
}

foundation::Status HostBootFlash::EraseSector(bootloader::u32 off) noexcept
{
    if (off > m_mem.size() || 4096U > (m_mem.size() - off))
    {
        return foundation::StatusCode::OutOfRange;
    }
    std::memset(m_mem.data() + off, 0xFF, 4096U);
    if (m_fd >= 0)
    {
        const ssize_t w = ::pwrite(m_fd, m_mem.data() + off, 4096U, static_cast<off_t>(off));
        if (w != 4096)
        {
            return foundation::StatusCode::InputOutputError;
        }
    }
    return foundation::Status::ok();
}

foundation::Status HostBootFlash::Write(bootloader::u32 off, const bootloader::u8* src,
                                        bootloader::usize len) noexcept
{
    if (src == nullptr || off > m_mem.size() || len > (m_mem.size() - off))
    {
        return foundation::StatusCode::OutOfRange;
    }
    for (bootloader::usize i = 0U; i < len; ++i)
    {
        m_mem[off + i] &= src[i];
    }
    if (m_fd >= 0)
    {
        const ssize_t w = ::pwrite(m_fd, m_mem.data() + off, len, static_cast<off_t>(off));
        if (w != static_cast<ssize_t>(len))
        {
            return foundation::StatusCode::InputOutputError;
        }
    }
    return foundation::Status::ok();
}

} // namespace gbx::simulator
