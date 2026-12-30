/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   HostStorageBackends.hpp
 *
 * Persistent file-backed NOR flash (`flash.img`), real Linux monotonic/UTC
 * RTC adapter, in-memory boot metadata flash, and `/dev/urandom` TRNG backend
 * enabling full-parity host execution of `TDeckStorageClock` & `TDeckKernelRuntime`.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Realizations/Esp32S3FlashBlockDevice.hpp"
#include "gbx/Hardware/Realizations/Esp32S3RtcClock.hpp"

namespace gbx::simulator
{

/// @brief 2 MiB NOR flash emulation persisted to `<state-dir>/flash.img`.
class HostNorFlashPort final : public hardware::realizations::INorFlashPort
{
public:
    static constexpr std::uint32_t kSectorBytes =
        hardware::realizations::Esp32S3FlashBlockDevice::kDefaultSectorBytes;
    static constexpr std::uint32_t kPartitionBytes =
        hardware::realizations::Esp32S3FlashBlockDevice::kDefaultPartitionBytes;
    static constexpr std::uint32_t kPartitionOffset =
        hardware::realizations::Esp32S3FlashBlockDevice::kDefaultPartitionOffset;
    static constexpr std::size_t kMaxPathBytes = 256U;

    HostNorFlashPort() noexcept = default;
    ~HostNorFlashPort() override;
    HostNorFlashPort(const HostNorFlashPort&) = delete;
    HostNorFlashPort& operator=(const HostNorFlashPort&) = delete;

    [[nodiscard]] foundation::Status Open(std::string_view stateDirPath) noexcept;
    void Close() noexcept;
    [[nodiscard]] bool IsOpen() const noexcept { return m_fd >= 0; }
    [[nodiscard]] foundation::Status Flush() noexcept;

    [[nodiscard]] std::uint32_t PartitionOffsetBytes() const noexcept override
    {
        return kPartitionOffset;
    }
    [[nodiscard]] std::uint32_t PartitionSizeBytes() const noexcept override
    {
        return kPartitionBytes;
    }
    [[nodiscard]] std::uint32_t EraseSectorBytes() const noexcept override { return kSectorBytes; }
    [[nodiscard]] foundation::Status ReadBytes(std::uint32_t offsetBytes,
                                               std::span<std::uint8_t> dst) noexcept override;
    [[nodiscard]] foundation::Status
    ProgramBytes(std::uint32_t offsetBytes, std::span<const std::uint8_t> src) noexcept override;
    [[nodiscard]] foundation::Status EraseSector(std::uint32_t sectorIndex) noexcept override;

private:
    int m_fd{-1};
};

/// @brief Host RTC port backed by `CLOCK_MONOTONIC` and real wall-clock UTC/TZ.
class HostRtcHardwarePort final : public hardware::realizations::IRtcHardwarePort
{
public:
    HostRtcHardwarePort() noexcept = default;

    [[nodiscard]] std::uint64_t ReadRtcCounterUs() const noexcept override;
    [[nodiscard]] foundation::Status ArmRtcWakeAlarmUs(std::uint64_t deltaUs) noexcept override;
    [[nodiscard]] foundation::Status CancelRtcWakeAlarm() noexcept override;
    [[nodiscard]] bool
    ReadSlowRecord(hardware::realizations::RtcSlowEpochRecord& out) const noexcept override;
    [[nodiscard]] foundation::Status
    WriteSlowRecord(const hardware::realizations::RtcSlowEpochRecord& rec) noexcept override;

    [[nodiscard]] static std::int64_t ReadHostUtcSeconds() noexcept;
    [[nodiscard]] static std::int16_t ReadHostTzOffsetMinutes() noexcept;

private:
    std::uint64_t m_lastWakeDeltaUs{0ULL};
    bool m_wakeArmed{false};
    bool m_hasRecord{false};
    hardware::realizations::RtcSlowEpochRecord m_record{};
};

/// @brief Persistent 128 KiB NOR flash (`<state-dir>/boot_meta.bin`) backing `BootMetadataStore`.
class HostBootFlash final : public bootloader::IBootFlashStorage
{
public:
    HostBootFlash() noexcept { m_mem.fill(0xFFU); }
    ~HostBootFlash() override { Close(); }
    HostBootFlash(const HostBootFlash&) = delete;
    HostBootFlash& operator=(const HostBootFlash&) = delete;

    [[nodiscard]] foundation::Status Open(std::string_view stateDirPath) noexcept;
    void Close() noexcept;
    [[nodiscard]] foundation::Status Flush() noexcept;

    [[nodiscard]] bootloader::u32 TotalBytes() const noexcept override
    {
        return static_cast<bootloader::u32>(m_mem.size());
    }
    [[nodiscard]] bootloader::u32 SectorBytes() const noexcept override { return 4096U; }
    [[nodiscard]] foundation::Status Read(bootloader::u32 off, bootloader::u8* dst,
                                          bootloader::usize len) noexcept override;
    [[nodiscard]] foundation::Status EraseSector(bootloader::u32 off) noexcept override;
    [[nodiscard]] foundation::Status Write(bootloader::u32 off, const bootloader::u8* src,
                                           bootloader::usize len) noexcept override;

private:
    std::array<std::uint8_t, 0x20000U> m_mem{};
    int m_fd{-1};
};

/// @brief Creates `dirPath` if missing (including simple single-level creation).
[[nodiscard]] foundation::Status EnsureHostDirectory(std::string_view dirPath) noexcept;

/// @brief Registers a `/dev/urandom` TRNG backend for portable software crypto on host.
void RegisterHostCryptoBackend() noexcept;

} // namespace gbx::simulator
