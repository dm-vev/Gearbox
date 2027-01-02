/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckServiceHelpers.cpp
 *
 * Dynamic `.gbx` package discovery via `VfsRouter::ReadDir()`, GNSS UART1
 * stream pumping into `NavigationBroker` and `WallClockManager`, and real
 * Xtensa LX7 ROM cache writeback/invalidation hooks for relocated XIP pages.
 */

#include "TDeckLiveServices.hpp"
#include "TDeckRuntimeAssembly.hpp"

#include "gbx/Api/System/Clock.hpp"
#if defined(__XTENSA__)
#include "gbx/Bootloader/Esp32S3/RomApi.hpp"
extern "C" void Cache_WriteBack_All(void);
#endif

namespace gbx::system_image
{
namespace
{

namespace pkg_ns = gbx::environment::package_registry_service;

} // namespace

void TDeckRuntimeAssembly::TickCore0(std::uint64_t nowMs, bool telemetryDue) noexcept
{
    PumpAudio(nowMs);
    if (!m_storageClock || !m_bridgeSync)
    {
        return;
    }
    const bool synced =
        m_storageClock->Clock().SyncSource() != api::system::TimeSyncSource::Unsynced;
    if (nowMs >= m_nextRtcMs || (synced && !m_cachedEpoch))
    {
        const auto utc = m_storageClock->NowUtc();
        m_cachedEpoch = utc.unix_seconds > 0 ? static_cast<std::uint64_t>(utc.unix_seconds) : 0;
        m_nextRtcMs = nowMs + 1000U;
        if (m_daemonExec)
        {
            m_daemonExec->TickHeartbeats(nowMs);
        }
    }
    EnsureWifiLinkAttached(nowMs);
    if (m_wifiLink)
    {
        m_wifiLink->Tick(nowMs, m_cachedEpoch, synced);
    }
    m_bridgeSync->Tick(nowMs, m_cachedEpoch, synced);
    if (m_osServices)
        m_osServices->TickCore0(nowMs);
    if (telemetryDue)
    {
        RefreshTelemetry(nowMs);
    }
    if (m_shellBridge && m_liveCtx)
    {
        m_shellBridge->RefreshLiveStatus(*m_liveCtx, nowMs);
    }
}

void TDeckLiveServices::ScanPackages() noexcept
{
    pkg_ns::PackageScanFsCallbacks callbacks{};
    callbacks.context = this;
    callbacks.listDirectory =
        [](void* ctx, std::string_view dir,
           std::span<pkg_ns::ScannedFileEntry> out) noexcept -> foundation::Expected<std::size_t>
    {
        auto* self = static_cast<TDeckLiveServices*>(ctx);
        const auto caller = VfsStorageFileAdapter::SystemCaller();
        std::size_t count = 0U;
        std::uint64_t cookie = 0ULL;
        while (count < out.size())
        {
            GbxDirectoryEntry entry{};
            const auto ok = self->m_storageClock.Vfs().ReadDir(dir, cookie, entry, caller);
            if (!ok.has_value() || !ok.value())
            {
                break;
            }
            auto& dst = out[count];
            dst.fullPath.clear();
            if (dst.fullPath.append(dir) && dst.fullPath.append_char('/') &&
                dst.fullPath.append(std::string_view{entry.name, entry.name_length}))
            {
                dst.sizeBytes = static_cast<std::uint32_t>(entry.size_bytes);
                dst.isDirectory = (entry.type == GBX_NODE_DIRECTORY);
                ++count;
            }
            cookie = entry.next_cookie;
        }
        return count;
    };
    callbacks.readFileBytes =
        [](void* ctx, std::string_view path,
           std::span<std::uint8_t> out) noexcept -> foundation::Expected<std::size_t>
    {
        auto* self = static_cast<TDeckLiveServices*>(ctx);
        if (path.starts_with("/flash/"))
        {
            return self->m_storageClock.Storage().ReadFlash(path.substr(7U), out);
        }
        if (path.starts_with("/sd/"))
        {
            return self->m_storageClock.Storage().ReadSd(path.substr(4U), out);
        }
        return foundation::unexpected(foundation::Status{foundation::StatusCode::NotFound});
    };
    // Use remaining 128 KiB tail of loaderSnapshotScratch (after ArenaManager & MeshDaemon).
    constexpr std::size_t kPkgScratchOffset = SystemPsramWorkspace::kLoaderTailOffset;
    (void)m_pkgScanner.ScanAll(
        callbacks,
        std::span<std::uint8_t>{m_psramWorkspace.loaderSnapshotScratch.data() + kPkgScratchOffset,
                                SystemPsramWorkspace::kLoaderSnapshotBytes - kPkgScratchOffset});
}

void TDeckLiveServices::ApplyGnssPower(bool backup, std::uint32_t nowMs) noexcept
{
    using Profile = hardware::abstract::GnssPowerSaveProfile;
    const auto target =
        backup ? Profile::SoftwareBackupStandby : Profile::ContinuousFullPerformance;
    if (m_gnss.power_save_profile() == target ||
        (m_gnssRetryMs && static_cast<std::int32_t>(nowMs - m_gnssRetryMs) < 0))
        return;
    m_gnssStatus = m_gnss.set_power_save_profile(target);
    m_gnssRetryMs = m_gnssStatus.is_ok() ? 0 : nowMs + 1000;
    if (m_gnssStatus.is_ok())
        m_navigation.ClearFix();
}

void TDeckLiveServices::PumpGnssClock(std::uint64_t nowMs) noexcept
{
    if (m_gpsInBackup)
    {
        return;
    }
    const auto pumped = m_gnss.pump_serial_stream();
    if (!pumped.has_value())
    {
        m_gnssStatus = pumped.error();
        return;
    }
    if (!m_gnss.PositionUpdated())
    {
        return;
    }
    hardware::abstract::GnssRawFix raw{};
    if (!m_gnss.poll_latest_fix(raw).is_ok() || !raw.fix_valid || raw.fix_dimension < 2U)
    {
        m_navigation.ClearFix();
        return;
    }
    environment::navigation_service::GnssFixSample sample{};
    sample.position.latE7 = raw.latitude_e7;
    sample.position.lonE7 = raw.longitude_e7;
    sample.position.altMm = raw.altitude_mm;
    sample.position.hasAltitude = raw.fix_dimension >= 3;
    sample.fixTimestampMs = nowMs;
    sample.hdopHundredths = raw.hdop_hundredths;
    sample.satellitesUsed = raw.satellites_used;
    sample.valid = true;
    m_gnssStatus = m_navigation.UpdateFix(sample);
    if (!m_gnssStatus.is_ok())
    {
        return;
    }
    if (m_gnss.TimeUpdated() &&
        raw.utc_unix_seconds >=
            environment::settings_broker_service::WallClockManager::kMinValidSyncUnixSec)
    {
        const api::system::UtcTimestamp utc{raw.utc_unix_seconds, 0U};
        m_gnssStatus =
            m_storageClock.Clock().ApplyGnssSync(utc, false, &m_storageClock.RtcAdapter());
    }
}

void TDeckLiveServices::HookFlushXipCaches(void* /*ctx*/, bool flushI, bool flushD) noexcept
{
#if defined(__XTENSA__)
    // Write back dirty DCache lines before invalidating instruction/data views so
    // relocated World1 .gbx code pages never fetch stale cache lines.
    if (flushD || flushI)
    {
        Cache_WriteBack_All();
    }
    if (flushI)
    {
        bootloader::esp32s3::Cache_Invalidate_ICache_All();
    }
    if (flushD)
    {
        bootloader::esp32s3::Cache_Invalidate_DCache_All();
    }
#else
    (void)flushI;
    (void)flushD;
#endif
}

foundation::Status TDeckLiveServices::SetUsbMode(hardware::abstract::UsbDeviceMode mode) noexcept
{
    using Mode = hardware::abstract::UsbDeviceMode;
    if (m_usb.active_mode() == Mode::MassStorageBlockBridge ||
        m_usb.active_mode() == Mode::CompositeConsoleMassStorage)
    {
        if (const auto st = m_usb.configure_mode(Mode::ChargingOnly); !st.is_ok())
        {
            return st;
        }
    }
    if (const auto st = m_storageClock.EndSdExport(); !st.is_ok())
    {
        return st;
    }
    if (mode != Mode::MassStorageBlockBridge && mode != Mode::CompositeConsoleMassStorage)
    {
        return m_usb.configure_mode(mode);
    }
    auto* sd = m_storageClock.ActiveSdDevice();
    if (!sd || !sd->is_media_present())
    {
        return foundation::StatusCode::DeviceOffline;
    }
    hardware::abstract::UsbMassStorageLunBinding lun{};
    lun.backing_storage = sd;
    lun.read_only = sd->is_write_protected();
    lun.expected_media_generation = sd->media_generation();
    if (const auto st = m_storageClock.BeginSdExport(); !st.is_ok())
    {
        return st;
    }
    if (const auto st = m_usb.configure_mode(mode, &lun); !st.is_ok())
    {
        const auto restore = m_storageClock.EndSdExport();
        return restore.is_ok() ? st : restore;
    }
    return foundation::Status::ok();
}

} // namespace gbx::system_image
