/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Verification — Host ASan/UBSan Test Harness
 * Module: TestWave3IntegrationSoak
 * File:   Wave3SoakMocks.hpp
 *
 * Deterministic in-memory mock flash, RTC epoch/alarm port, and microSD block
 * device shared by the Wave 3 integration and 72-hour soak test suite.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Hardware/Abstract/BlockStorageDevice.hpp"
#include "gbx/Hardware/Realizations/Esp32S3RtcClock.hpp"

namespace gbx::test_wave3
{

namespace bl = gbx::bootloader;
namespace hr = gbx::hardware::realizations;

inline constexpr std::size_t kTestSdBytes = 256U * 512U;

/// @brief In-memory NOR flash mock modeling erase (`0xFF`) and bitwise-AND programming.
class MockBootFlash final : public bl::IBootFlashStorage
{
public:
    MockBootFlash() noexcept { m_mem.fill(0xFFU); }
    [[nodiscard]] bl::u32 TotalBytes() const noexcept override
    {
        return static_cast<bl::u32>(m_mem.size());
    }
    [[nodiscard]] bl::u32 SectorBytes() const noexcept override { return 4096U; }
    [[nodiscard]] foundation::Status Read(bl::u32 off, bl::u8* dst, bl::usize len) noexcept override
    {
        if (off + len > m_mem.size())
        {
            return foundation::StatusCode::OutOfRange;
        }
        std::memcpy(dst, m_mem.data() + off, len);
        return foundation::Status::ok();
    }
    [[nodiscard]] foundation::Status EraseSector(bl::u32 off) noexcept override
    {
        if (off + 4096U > m_mem.size())
        {
            return foundation::StatusCode::OutOfRange;
        }
        std::memset(m_mem.data() + off, 0xFF, 4096U);
        return foundation::Status::ok();
    }
    [[nodiscard]] foundation::Status Write(bl::u32 off, const bl::u8* src,
                                           bl::usize len) noexcept override
    {
        if (off + len > m_mem.size())
        {
            return foundation::StatusCode::OutOfRange;
        }
        for (bl::usize i = 0U; i < len; ++i)
        {
            m_mem[off + i] &= src[i];
        }
        return foundation::Status::ok();
    }

private:
    std::array<std::uint8_t, 0x20000U> m_mem{};
};

/// @brief In-memory RTC counter, wake alarm, and slow-memory anchor port.
class MockRtcPort final : public hr::IRtcHardwarePort
{
public:
    std::uint64_t m_nowUs{1000000ULL};
    std::uint64_t m_lastWakeDeltaUs{0ULL};
    bool m_wakeArmed{false};
    bool m_hasRecord{false};
    hr::RtcSlowEpochRecord m_record{};

    mutable unsigned m_counterReads{};
    [[nodiscard]] std::uint64_t ReadRtcCounterUs() const noexcept override
    {
        ++m_counterReads;
        return m_nowUs;
    }
    [[nodiscard]] foundation::Status ArmRtcWakeAlarmUs(std::uint64_t deltaUs) noexcept override
    {
        m_lastWakeDeltaUs = deltaUs;
        m_wakeArmed = true;
        return foundation::Status::ok();
    }
    [[nodiscard]] foundation::Status CancelRtcWakeAlarm() noexcept override
    {
        m_wakeArmed = false;
        return foundation::Status::ok();
    }
    [[nodiscard]] bool ReadSlowRecord(hr::RtcSlowEpochRecord& out) const noexcept override
    {
        if (!m_hasRecord)
        {
            return false;
        }
        out = m_record;
        return true;
    }
    [[nodiscard]] foundation::Status
    WriteSlowRecord(const hr::RtcSlowEpochRecord& rec) noexcept override
    {
        m_record = rec;
        m_hasRecord = true;
        return foundation::Status::ok();
    }
};

/// @brief In-memory 512-byte sector block device backing FAT32 `/sd` soak tests.
class MockSdDevice final : public hardware::abstract::IBlockStorageDevice
{
public:
    // Inject one I/O failure on a specific synthetic payload sector, independent of FAT layout.
    std::span<const std::uint8_t> failReadData{}, failWriteData{};

    explicit MockSdDevice(bool present, std::span<std::uint8_t> image = {}) noexcept
        : m_buf(image.empty() ? std::span<std::uint8_t>{m_default} : image)
        , m_present(present)
    {
        std::memset(m_buf.data(), 0, m_buf.size());
    }
    [[nodiscard]] std::string_view component_name() const noexcept override { return "mock.sd"; }
    [[nodiscard]] foundation::Status initialize() noexcept override
    {
        return m_present ? foundation::Status::ok()
                         : foundation::Status{foundation::StatusCode::DeviceOffline};
    }
    [[nodiscard]] foundation::Status
    set_power_state(hardware::abstract::HardwarePowerState) noexcept override
    {
        return foundation::Status::ok();
    }
    [[nodiscard]] hardware::abstract::HardwarePowerState power_state() const noexcept override
    {
        return hardware::abstract::HardwarePowerState::Active;
    }
    [[nodiscard]] bool is_media_present() const noexcept override { return m_present; }
    [[nodiscard]] bool is_write_protected() const noexcept override { return false; }
    [[nodiscard]] std::uint32_t media_generation() const noexcept override { return 1U; }
    [[nodiscard]] foundation::Expected<std::uint32_t> probe_media() noexcept override
    {
        return m_present ? foundation::Expected<std::uint32_t>{1U}
                         : foundation::unexpected(
                               foundation::Status{foundation::StatusCode::DeviceOffline});
    }
    [[nodiscard]] hardware::abstract::BlockStorageGeometry geometry() const noexcept override
    {
        return {512U, m_buf.size() / 512U, true, false, 1U, 1U};
    }
    [[nodiscard]] foundation::Status
    read_card_identification(hardware::abstract::BlockCardIdentification&) const noexcept override
    {
        return foundation::Status::ok();
    }
    [[nodiscard]] foundation::Status read_blocks(std::uint64_t first, std::size_t count,
                                                 std::span<std::uint8_t> dst) noexcept override
    {
        const std::size_t off = static_cast<std::size_t>(first) * 512U;
        const std::size_t bytes = count * 512U;
        if (off + bytes > m_buf.size() || dst.size() < bytes)
        {
            return foundation::StatusCode::OutOfRange;
        }
        if (!failReadData.empty() && failReadData.size() == bytes &&
            std::memcmp(m_buf.data() + off, failReadData.data(), bytes) == 0)
        {
            failReadData = {};
            return foundation::StatusCode::InputOutputError;
        }
        std::memcpy(dst.data(), m_buf.data() + off, bytes);
        return foundation::Status::ok();
    }
    [[nodiscard]] foundation::Status
    write_blocks(std::uint64_t first, std::size_t count,
                 std::span<const std::uint8_t> src) noexcept override
    {
        const std::size_t off = static_cast<std::size_t>(first) * 512U;
        const std::size_t bytes = count * 512U;
        if (off + bytes > m_buf.size() || src.size() < bytes)
        {
            return foundation::StatusCode::OutOfRange;
        }
        if (!failWriteData.empty() && failWriteData.size() == bytes &&
            std::memcmp(src.data(), failWriteData.data(), bytes) == 0)
        {
            failWriteData = {};
            return foundation::StatusCode::InputOutputError;
        }
        std::memcpy(m_buf.data() + off, src.data(), bytes);
        return foundation::Status::ok();
    }
    [[nodiscard]] foundation::Status erase_blocks(std::uint64_t, std::size_t) noexcept override
    {
        return foundation::Status::ok();
    }
    [[nodiscard]] foundation::Status flush() noexcept override { return foundation::Status::ok(); }
    [[nodiscard]] hardware::abstract::BlockStorageStatistics statistics() const noexcept override
    {
        return {};
    }

private:
    std::array<std::uint8_t, kTestSdBytes> m_default{};
    std::span<std::uint8_t> m_buf;
    bool m_present{true};
};

} // namespace gbx::test_wave3
