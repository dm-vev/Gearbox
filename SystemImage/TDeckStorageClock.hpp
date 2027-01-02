/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckStorageClock.hpp
 *
 * Storage, VFS, persistent settings, and wall-clock subsystem:
 *   - `Esp32S3Spi2BusArbiter` (Display, microSD, SX1262 LoRa slots)
 *   - `Esp32S3FlashBlockDevice` (`0x520000`, 2 MiB) with Core 1 park hooks
 *   - `LittleFsVolume` mounted at `/flash` (auto-format if virgin)
 *   - `Esp32S3SdSpiDevice` + `Fat32FileSystem` mounted at `/sd` (non-fatal absent)
 *   - `MountTable` + `VfsRouter` + `StoragePersistenceCoordinator`
 *   - `PersistentSettingsRepository` (`/flash` + `/sd/pim/contacts.gbx`)
 *   - `Esp32S3RtcClock` + `WallClockManager`
 *
 * Invariants:
 *   - `LittleFsVolume` (including its 4 KiB sector scratch) and `BootMetadataStore`
 *     buffers MUST reside in internal DRAM — NEVER in PSRAM (`0x3C800000+`), because
 *     SPI1 flash ops suspend DCache via `CacheSuspendGuard`.
 *   - Absent or damaged microSD is strictly non-fatal; `/flash` remains fully usable.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Bootloader/Esp32S3/FlashStorage.hpp"
#include "gbx/Environment/SettingsBrokerService/PersistentSettingsRepository.hpp"
#include "gbx/Environment/SettingsBrokerService/WallClockManager.hpp"
#include "gbx/Environment/StorageMountService/StoragePersistenceCoordinator.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Realizations/Esp32S3FlashBlockDevice.hpp"
#include "gbx/Hardware/Realizations/Esp32S3RtcClock.hpp"
#include "gbx/Hardware/Realizations/Esp32S3SdSpiDevice.hpp"
#include "gbx/Hardware/Realizations/Esp32S3Spi2BusArbiter.hpp"
#include "gbx/Kernel/Core/MinidumpWriter.hpp"
#include "gbx/Kernel/VirtualFileSystem/Fat32FileSystem.hpp"
#include "gbx/Kernel/VirtualFileSystem/LittleFsVolume.hpp"
#include "gbx/Kernel/VirtualFileSystem/MountTable.hpp"
#include "gbx/Kernel/VirtualFileSystem/VfsRouter.hpp"

namespace gbx::system_image
{

/// @brief Bridges `Esp32S3FlashBlockDevice` to ROM `FlashStorage` (`0x520000`, 2 MiB).
class RomNorFlashPort final : public hardware::realizations::INorFlashPort
{
public:
    explicit RomNorFlashPort(bootloader::esp32s3::FlashStorage& flash) noexcept;

    [[nodiscard]] std::uint32_t PartitionOffsetBytes() const noexcept override
    {
        return hardware::realizations::Esp32S3FlashBlockDevice::kDefaultPartitionOffset;
    }
    [[nodiscard]] std::uint32_t PartitionSizeBytes() const noexcept override
    {
        return hardware::realizations::Esp32S3FlashBlockDevice::kDefaultPartitionBytes;
    }
    [[nodiscard]] std::uint32_t EraseSectorBytes() const noexcept override
    {
        return hardware::realizations::Esp32S3FlashBlockDevice::kDefaultSectorBytes;
    }
    [[nodiscard]] foundation::Status ReadBytes(std::uint32_t offsetBytes,
                                               std::span<std::uint8_t> dst) noexcept override;
    [[nodiscard]] foundation::Status
    ProgramBytes(std::uint32_t offsetBytes, std::span<const std::uint8_t> src) noexcept override;
    [[nodiscard]] foundation::Status EraseSector(std::uint32_t sectorIndex) noexcept override;
    [[nodiscard]] bootloader::esp32s3::FlashStorage& RawFlash() noexcept { return m_flash; }

private:
    bootloader::esp32s3::FlashStorage& m_flash;
};

/// @brief Layer 3 `IStorageFileAdapter` backed directly by the Layer 1 `VfsRouter`.
class VfsStorageFileAdapter final : public environment::storage_mount_service::IStorageFileAdapter
{
public:
    explicit VfsStorageFileAdapter(kernel::virtual_file_system::VfsRouter& vfs) noexcept;

    [[nodiscard]] foundation::Expected<std::size_t>
    ReadFile(std::string_view absolutePath, std::span<std::uint8_t> outBuffer) noexcept override;
    [[nodiscard]] foundation::Status
    WriteFileAtomic(std::string_view absolutePath,
                    std::span<const std::uint8_t> data) noexcept override;
    [[nodiscard]] foundation::Status DeleteFile(std::string_view absolutePath) noexcept override;
    [[nodiscard]] bool FileExists(std::string_view absolutePath) noexcept override;
    [[nodiscard]] foundation::Status MakeDirectory(std::string_view absolutePath) noexcept override;
    [[nodiscard]] foundation::Status SyncVolume(std::string_view mountRoot) noexcept override;
    [[nodiscard]] foundation::Expected<environment::storage_mount_service::StorageVolumeGeometry>
    QueryVolumeGeometry(std::string_view mountRoot) noexcept override;

    /// @brief Returns privileged system VFS identity used by internal OS services.
    [[nodiscard]] static kernel::messaging::CallerIdentity SystemCaller() noexcept;

private:
    kernel::virtual_file_system::VfsRouter& m_vfs;
};

/// @brief Adapts `Esp32S3RtcClock` to Layer 3 `IRtcEpochAnchorPort` & `IWakeTimerPort`.
class RtcClockAdapter final : public environment::settings_broker_service::IRtcEpochAnchorPort,
                              public environment::settings_broker_service::IWakeTimerPort
{
public:
    explicit RtcClockAdapter(hardware::realizations::Esp32S3RtcClock& rtc) noexcept;

    [[nodiscard]] std::uint64_t ReadMonotonicRtcUs() const noexcept override;
    [[nodiscard]] foundation::Expected<environment::settings_broker_service::RtcPersistedAnchor>
    LoadRtcAnchor() const noexcept override;
    [[nodiscard]] foundation::Status SaveRtcAnchor(
        const environment::settings_broker_service::RtcPersistedAnchor& anchor) noexcept override;
    [[nodiscard]] foundation::Status ArmWakeAfterUs(std::uint64_t deltaUs) noexcept override;
    [[nodiscard]] foundation::Status CancelWake() noexcept override;

private:
    hardware::realizations::Esp32S3RtcClock& m_rtc;
};

/// @brief Optional host/test hardware port overrides for `TDeckStorageClock::MountAll()`.
struct StorageClockConfig
{
    hardware::realizations::INorFlashPort* flashPortOverride{nullptr};
    hardware::realizations::IRtcHardwarePort* rtcPortOverride{nullptr};
    hardware::abstract::IBlockStorageDevice* sdDeviceOverride{nullptr};
    hardware::realizations::FlashCoreParkHooks flashParkHooks{};
    kernel::core::MinidumpWriter* minidumpWriter{nullptr};
    bool probeSdCard{true};
    bool autoFormatSdIfEmpty{false};
};

/// @brief Outcome counters returned by `TDeckStorageClock::MountAll()`.
struct StorageMountReport
{
    bool spi2Ready{false};
    bool flashMounted{false};
    bool flashFormatted{false};
    bool panicHarvested{false};
    foundation::Status panicStatus{};
    bool sdMounted{false};
    bool settingsLoaded{false};
    bool clockRestored{false};
};

/// CPU-only metadata. Flash I/O still uses LittleFS sector scratch in internal DRAM.
struct TDeckStorageMetadata
{
    kernel::virtual_file_system::MountTable mounts{};
    environment::settings_broker_service::PersistentSettingsRepository settings{};
    environment::settings_broker_service::WallClockManager clock{};
};

/// @brief Internal-DRAM owner of SPI2, block devices, LittleFS and the storage adapters.
class TDeckStorageClock
{
public:
    TDeckStorageClock(bootloader::esp32s3::FlashStorage& rawFlash,
                      TDeckStorageMetadata& metadata) noexcept;
#if !defined(GEARBOX_TARGET_ESP32S3)
    // Host fixtures can mount multiple independent volumes at once.
    explicit TDeckStorageClock(bootloader::esp32s3::FlashStorage& rawFlash) noexcept
        : TDeckStorageClock(rawFlash, m_hostMetadata)
    {
    }
#endif
    ~TDeckStorageClock() noexcept;
    TDeckStorageClock(const TDeckStorageClock&) = delete;
    TDeckStorageClock& operator=(const TDeckStorageClock&) = delete;

    /// @brief Mounts `/flash`, probes `/sd`, harvests pending panics, loads settings & wall clock.
    [[nodiscard]] StorageMountReport MountAll(const StorageClockConfig& config) noexcept;

    /// @brief Builds `MinidumpStorageHooks` writing crash files into `/flash/crash/` (and `/sd`).
    [[nodiscard]] kernel::core::MinidumpStorageHooks
    MakeMinidumpHooks(std::span<std::uint8_t> rtcSlowPanicSlot) noexcept;

    /// @brief Syncs all mounted filesystems (`/flash` and `/sd` if present).
    [[nodiscard]] foundation::Status SyncAllMounted() noexcept;

    /// @brief Updates the hardware RTC wake timer for the next alarm/reminder deadline.
    [[nodiscard]] foundation::Status SyncWakeTimer() noexcept;

    /// @brief Returns current local civil date/time from `WallClockManager`.
    [[nodiscard]] api::system::CivilDateTime NowLocal() const noexcept;

    /// @brief Returns current UTC epoch timestamp from `WallClockManager`.
    [[nodiscard]] api::system::UtcTimestamp NowUtc() const noexcept;

    /// @brief Callback suitable for `DisplaySt7789::SetBusYieldCallback`.
    [[nodiscard]] static bool ShouldDisplayYieldCallback(void* ctx) noexcept;

    [[nodiscard]] bool IsFlashMounted() const noexcept { return m_flashMounted; }
    [[nodiscard]] foundation::Status BeginSdExport() noexcept;
    [[nodiscard]] foundation::Status EndSdExport() noexcept;
    [[nodiscard]] bool IsSdMounted() const noexcept { return m_sdMounted; }
    [[nodiscard]] hardware::abstract::IBlockStorageDevice* ActiveSdDevice() const noexcept
    {
        return m_sdMounted ? m_activeSdDevice : nullptr;
    }
    [[nodiscard]] hardware::realizations::Spi2DefaultDeviceSlots Spi2Slots() const noexcept
    {
        return m_spiSlots;
    }
    [[nodiscard]] hardware::realizations::Esp32S3Spi2BusArbiter& Arbiter() noexcept
    {
        return m_arbiter;
    }
    [[nodiscard]] hardware::realizations::Esp32S3FlashBlockDevice& FlashDevice() noexcept
    {
        return m_flashDevice;
    }
    [[nodiscard]] kernel::virtual_file_system::LittleFsVolume& FlashFs() noexcept
    {
        return m_littleFs;
    }
    [[nodiscard]] kernel::virtual_file_system::Fat32FileSystem& SdFs() noexcept { return m_fat32; }
    [[nodiscard]] kernel::virtual_file_system::VfsRouter& Vfs() noexcept { return m_vfs; }
    [[nodiscard]] environment::storage_mount_service::StoragePersistenceCoordinator&
    Storage() noexcept
    {
        return m_storage;
    }
    [[nodiscard]] environment::settings_broker_service::PersistentSettingsRepository&
    Settings() noexcept
    {
        return m_metadata.settings;
    }
    [[nodiscard]] environment::settings_broker_service::WallClockManager& Clock() noexcept
    {
        return m_metadata.clock;
    }
    [[nodiscard]] RtcClockAdapter& RtcAdapter() noexcept { return m_rtcAdapter; }

private:
    [[nodiscard]] static foundation::Status HookWriteCrashFile(std::string_view path,
                                                               std::span<const std::uint8_t> data,
                                                               void* ctx) noexcept;
    [[nodiscard]] static foundation::Status
    HookWriteRawPanic(std::uint32_t offset, std::span<const std::uint8_t> data, void* ctx) noexcept;
    [[nodiscard]] static foundation::Status
    HookReadRawPanic(std::uint32_t offset, std::span<std::uint8_t> outData, void* ctx) noexcept;

    [[nodiscard]] static bool HookParkRawFlash(void* ctx) noexcept;
    static void HookResumeRawFlash(void* ctx) noexcept;
    [[nodiscard]] bool InitializeSpi2() noexcept;
    [[nodiscard]] bool MountFlashVolume(const StorageClockConfig& config,
                                        StorageMountReport& report) noexcept;
    [[nodiscard]] bool MountSdVolume(const StorageClockConfig& config) noexcept;

    hardware::realizations::Esp32S3Spi2MmioPort m_spiPort{};
    hardware::realizations::Esp32S3Spi2BusArbiter m_arbiter;
    hardware::realizations::Spi2DefaultDeviceSlots m_spiSlots{};
    RomNorFlashPort m_romFlashPort;
    hardware::realizations::FlashCoreParkHooks m_flashParkHooks{};
    hardware::realizations::Esp32S3FlashBlockDevice m_flashDevice;
    alignas(hardware::realizations::Esp32S3SdSpiDevice) std::array<
        std::uint8_t, sizeof(hardware::realizations::Esp32S3SdSpiDevice)> m_sdSpiStorage{};
    hardware::realizations::Esp32S3SdSpiDevice* m_sdSpiDevice{nullptr};
    hardware::abstract::IBlockStorageDevice* m_activeSdDevice{nullptr};
    hardware::realizations::Esp32S3RtcClock m_rtcClock{};
    RtcClockAdapter m_rtcAdapter;
    kernel::virtual_file_system::LittleFsVolume m_littleFs{};
    kernel::virtual_file_system::Fat32FileSystem m_fat32{};
#if !defined(GEARBOX_TARGET_ESP32S3)
    TDeckStorageMetadata m_hostMetadata{};
#endif
    TDeckStorageMetadata& m_metadata;
    kernel::virtual_file_system::VfsRouter m_vfs;
    VfsStorageFileAdapter m_vfsAdapter;
    environment::storage_mount_service::StoragePersistenceCoordinator m_storage;
    bool m_flashMounted{false};
    bool m_sdMounted{false};
};

} // namespace gbx::system_image
