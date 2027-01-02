/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckStorageAdapters.cpp
 *
 * Adapter implementations bridging `FlashStorage` (`RomNorFlashPort`),
 * `VfsRouter` (`VfsStorageFileAdapter`), and `Esp32S3RtcClock`
 * (`RtcClockAdapter`) into the Layer 3 persistence and wall-clock services.
 */

#include "TDeckStorageClock.hpp"

#include "gbx/Kernel/Abi/Core/Capabilities.h"
#include "gbx/Kernel/Abi/Core/SecurityIdentity.h"

namespace gbx::system_image
{
namespace
{

namespace vfs_ns = gbx::kernel::virtual_file_system;
namespace sms = gbx::environment::storage_mount_service;
namespace sbs = gbx::environment::settings_broker_service;

constexpr GbxCapabilityMask kSystemVfsCaps = GBX_CAP_VFS_READ | GBX_CAP_VFS_WRITE |
                                             GBX_CAP_VFS_MOUNT_PRIVATE |
                                             GBX_CAP_VFS_RESOURCE_MANAGER | GBX_CAP_FLASH_SYSTEM;

} // namespace

RomNorFlashPort::RomNorFlashPort(bootloader::esp32s3::FlashStorage& flash) noexcept
    : m_flash(flash)
{
}

foundation::Status RomNorFlashPort::ReadBytes(std::uint32_t offsetBytes,
                                              std::span<std::uint8_t> dst) noexcept
{
    return m_flash.Read(PartitionOffsetBytes() + offsetBytes, dst.data(), dst.size());
}

foundation::Status RomNorFlashPort::ProgramBytes(std::uint32_t offsetBytes,
                                                 std::span<const std::uint8_t> src) noexcept
{
    return m_flash.Write(PartitionOffsetBytes() + offsetBytes, src.data(), src.size());
}

foundation::Status RomNorFlashPort::EraseSector(std::uint32_t sectorIndex) noexcept
{
    const std::uint32_t byteOffset = sectorIndex * EraseSectorBytes();
    return (byteOffset < PartitionSizeBytes())
               ? m_flash.EraseSector(PartitionOffsetBytes() + byteOffset)
               : foundation::Status{foundation::StatusCode::OutOfRange};
}

VfsStorageFileAdapter::VfsStorageFileAdapter(vfs_ns::VfsRouter& vfs) noexcept
    : m_vfs(vfs)
{
}

kernel::messaging::CallerIdentity VfsStorageFileAdapter::SystemCaller() noexcept
{
    kernel::messaging::CallerIdentity id{};
    id.processId = 1U;
    id.securityDomainId = GBX_SECURITY_DOMAIN_SYSTEM;
    id.capabilities.struct_size = sizeof(GbxCapabilityProfile);
    id.capabilities.mask = kSystemVfsCaps;
    id.capabilities.rule_count = 1U;
    auto& rule = id.capabilities.rules[0];
    rule.kind = GBX_SCOPE_VFS_PATH_PREFIX;
    rule.access_flags =
        static_cast<std::uint8_t>(GBX_CAP_SCOPE_ACCESS_READ | GBX_CAP_SCOPE_ACCESS_WRITE);
    rule.pattern_length = 1U;
    rule.pattern[0] = '/';
    rule.pattern[1] = '\0';
    return id;
}

foundation::Expected<std::size_t>
VfsStorageFileAdapter::ReadFile(std::string_view absolutePath,
                                std::span<std::uint8_t> outBuffer) noexcept
{
    const auto caller = SystemCaller();
    const auto fd = m_vfs.Open(absolutePath, GBX_OPEN_READ, caller);
    if (!fd.has_value())
    {
        return foundation::unexpected(fd.error());
    }
    const auto bytes = m_vfs.Read(fd.value(), caller.processId, 0ULL, outBuffer);
    if (const auto st = m_vfs.Close(fd.value(), caller.processId); bytes && !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    return bytes;
}

foundation::Status
VfsStorageFileAdapter::WriteFileAtomic(std::string_view absolutePath,
                                       std::span<const std::uint8_t> data) noexcept
{
    return m_vfs.WriteFileAtomic(absolutePath, data, SystemCaller());
}

foundation::Status VfsStorageFileAdapter::DeleteFile(std::string_view absolutePath) noexcept
{
    return m_vfs.Unlink(absolutePath, SystemCaller());
}

bool VfsStorageFileAdapter::FileExists(std::string_view absolutePath) noexcept
{
    return m_vfs.Stat(absolutePath, SystemCaller()).has_value();
}

foundation::Status VfsStorageFileAdapter::MakeDirectory(std::string_view absolutePath) noexcept
{
    const auto st = m_vfs.Mkdir(absolutePath, SystemCaller());
    return (st == foundation::StatusCode::AlreadyExists) ? foundation::Status::ok() : st;
}

foundation::Status VfsStorageFileAdapter::SyncVolume(std::string_view mountRoot) noexcept
{
    return m_vfs.SyncMount(mountRoot, SystemCaller());
}

foundation::Expected<sms::StorageVolumeGeometry>
VfsStorageFileAdapter::QueryVolumeGeometry(std::string_view mountRoot) noexcept
{
    const auto stats = m_vfs.StatFs(mountRoot, SystemCaller());
    if (!stats.has_value())
    {
        return foundation::unexpected(stats.error());
    }
    return sms::StorageVolumeGeometry{stats.value().totalBytes, stats.value().freeBytes,
                                      stats.value().blockSizeBytes, stats.value().mediaGeneration};
}

RtcClockAdapter::RtcClockAdapter(hardware::realizations::Esp32S3RtcClock& rtc) noexcept
    : m_rtc(rtc)
{
}

std::uint64_t RtcClockAdapter::ReadMonotonicRtcUs() const noexcept
{
    return m_rtc.ReadMonotonicRtcUs();
}

foundation::Expected<sbs::RtcPersistedAnchor> RtcClockAdapter::LoadRtcAnchor() const noexcept
{
    const auto rec = m_rtc.LoadEpochAnchor();
    if (!rec.has_value())
    {
        return foundation::unexpected(rec.error());
    }
    return sbs::RtcPersistedAnchor{
        rec.value().anchorUnixSeconds, rec.value().anchorRtcUs, rec.value().tzOffsetSeconds,
        static_cast<api::system::TimeSyncSource>(rec.value().syncSourceRaw)};
}

foundation::Status RtcClockAdapter::SaveRtcAnchor(const sbs::RtcPersistedAnchor& anchor) noexcept
{
    return m_rtc.SaveEpochAnchor(anchor.anchorUnixSeconds, anchor.tzOffsetSeconds,
                                 static_cast<std::uint16_t>(anchor.syncSource));
}

foundation::Status RtcClockAdapter::ArmWakeAfterUs(std::uint64_t deltaUs) noexcept
{
    return m_rtc.ArmWakeupAfterUs(deltaUs);
}

foundation::Status RtcClockAdapter::CancelWake() noexcept
{
    return m_rtc.CancelWakeup();
}

// Called by the Core 0 service loop before exposing the raw LUN.
foundation::Status TDeckStorageClock::BeginSdExport() noexcept
{
    if (!m_sdMounted || !m_activeSdDevice)
    {
        return foundation::StatusCode::DeviceOffline;
    }
    if (m_fat32.HasOpenFiles())
    {
        return foundation::StatusCode::DeviceBusy;
    }
    if (const auto st = m_storage.BeginSafeSdEject(); !st.is_ok())
    {
        return st;
    }
    const auto synced = m_storage.CompleteSafeSdEject();
    if (m_storage.IsSdMounted())
    {
        return foundation::StatusCode::DeviceBusy;
    }
    m_sdMounted = false;
    const auto detached = m_mountTable.Unmount("/sd");
    m_fat32.DetachMedia();
    return synced.is_ok() ? detached : synced;
}

foundation::Status TDeckStorageClock::EndSdExport() noexcept
{
    if (m_sdMounted || m_activeSdDevice == nullptr)
    {
        return foundation::Status::ok();
    }
    StorageClockConfig config{};
    config.sdDeviceOverride = m_activeSdDevice;
    if (!MountSdVolume(config))
    {
        return foundation::StatusCode::DeviceOffline;
    }
    return foundation::Status::ok();
}

} // namespace gbx::system_image
