/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckLiveServices.cpp
 *
 * Implementation of the live 14-daemon supervisor, `.gbx` loader, IME,
 * SX1262/MeshDaemon, Wi-Fi burst scheduler, I2S audio, GNSS UART1, and USB-C.
 */

#include "TDeckLiveServices.hpp"

#include <new>

#include "gbx/Api/System/Clock.hpp"

namespace gbx::system_image
{
namespace
{

namespace init_ns = gbx::environment::init_supervisor;
namespace pkg_ns = gbx::environment::package_registry_service;
namespace xip_ns = gbx::kernel::architecture::realizations::esp32s3;

struct DaemonSpec
{
    std::string_view name;
    std::string_view binaryPath;
    std::string_view dependency;
    init_ns::UnitCriticality criticality;
};

constexpr std::array<DaemonSpec, TDeckLiveServices::kDaemonCount> kDaemonTable{{
    {"settingsd", "/flash/sys/settingsd.gbx", "", init_ns::UnitCriticality::Essential},
    {"storaged", "/flash/sys/storaged.gbx", "settingsd", init_ns::UnitCriticality::Essential},
    {"vaultd", "/flash/sys/vaultd.gbx", "storaged", init_ns::UnitCriticality::Essential},
    {"powerd", "/flash/sys/powerd.gbx", "settingsd", init_ns::UnitCriticality::Essential},
    {"compositor", "/flash/sys/compositor.gbx", "settingsd", init_ns::UnitCriticality::Essential},
    {"imed", "/flash/sys/imed.gbx", "compositor", init_ns::UnitCriticality::Essential},
    {"pkgd", "/flash/sys/pkgd.gbx", "storaged", init_ns::UnitCriticality::Restartable},
    {"notifyd", "/flash/sys/notifyd.gbx", "compositor", init_ns::UnitCriticality::Restartable},
    {"audiod", "/flash/sys/audiod.gbx", "powerd", init_ns::UnitCriticality::Restartable},
    {"navd", "/flash/sys/navd.gbx", "powerd", init_ns::UnitCriticality::Restartable},
    {"meshd", "/flash/sys/meshd.gbx", "powerd", init_ns::UnitCriticality::Restartable},
    {"netd", "/flash/sys/netd.gbx", "vaultd", init_ns::UnitCriticality::Restartable},
    {"syncd", "/flash/sys/syncd.gbx", "netd", init_ns::UnitCriticality::Restartable},
    {"init_watchd", "/flash/sys/init_watchd.gbx", "notifyd", init_ns::UnitCriticality::Essential},
}};

[[nodiscard]] std::size_t FindDaemonIndex(std::string_view name) noexcept
{
    for (std::size_t i = 0U; i < kDaemonTable.size(); ++i)
    {
        if (kDaemonTable[i].name == name)
        {
            return i;
        }
    }
    return kDaemonTable.size();
}

} // namespace

TDeckLiveServices::TDeckLiveServices(TDeckKernelRuntime& kernel, TDeckStorageClock& storageClock,
                                     SystemPsramWorkspace& psramWorkspace) noexcept
    : m_storageClock(storageClock)
    , m_psramWorkspace(psramWorkspace)
    , m_imageLoader(kernel::loader::XipMmuBridge{this, &TDeckLiveServices::HookMapXipSegment,
                                                 &TDeckLiveServices::HookEvictXipOwner,
                                                 &TDeckLiveServices::HookFlushXipCaches},
                    m_relocator, kernel.PsramPool())
    , m_pkgScanner(m_pkgIndex)
    , m_wifiOsi(hardware::realizations::WifiOsiHooks{&TDeckLiveServices::HookOsiNowUs, nullptr,
                                                     nullptr, nullptr, this})
    , m_wifiController(m_wifiBurst, m_wifiVault, m_netif)
    , m_syncFsm(m_outbox)
{
    // Place non-DMA MeshDaemon protocol state machine in PSRAM workspace after ArenaManager.
    constexpr std::size_t kMeshOffset = 64U * 1024U;
    static_assert(kMeshOffset + sizeof(environment::mesh_radio_service::MeshDaemon) <=
                      SystemPsramWorkspace::kLoaderSnapshotBytes,
                  "MeshDaemon exceeds loaderSnapshotScratch PSRAM slot");
    m_mesh = new (m_psramWorkspace.loaderSnapshotScratch.data() + kMeshOffset)
        environment::mesh_radio_service::MeshDaemon();
}

TDeckLiveServices::~TDeckLiveServices() noexcept
{
    if (m_mesh != nullptr)
    {
        m_mesh->~MeshDaemon();
        m_mesh = nullptr;
    }
}

LiveServicesBootReport TDeckLiveServices::StartAll(std::uint64_t nowMs) noexcept
{
    LiveServicesBootReport report{};

    report.xipMmuReady = m_xipMmu.Initialize().is_ok();

    m_supervisor.AttachIpcCallbacks(init_ns::DaemonIpcCallbacks{
        this,
        &TDeckLiveServices::HookStartDaemon,
        &TDeckLiveServices::HookStopDaemon,
        &TDeckLiveServices::HookPollHeartbeat,
    });
    if (RegisterAllDaemons())
    {
        const auto booted = m_supervisor.BootAll(nowMs);
        if (booted.has_value())
        {
            report.daemonsStarted = booted.value();
        }
    }

    ScanPackages();
    report.packagesRegistered = m_pkgIndex.Count();

    environment::mesh_radio_service::MeshDaemonConfig meshCfg{};
    meshCfg.capabilityMask = environment::mesh_radio_service::MeshDaemon::kCapMeshRadioRaw;
    meshCfg.capabilityName = environment::mesh_radio_service::MeshDaemon::kRequiredCapability;
    report.meshReady = m_mesh->Init(meshCfg).is_ok();

    m_wifiController.ArmPeriodicBurst(nowMs);
    report.wifiArmed = true;

    if (m_audioOut.BindTxDmaArena(m_i2sTxDmaArena).is_ok())
    {
        report.audioReady = m_audioOut.initialize().is_ok();
    }

    report.gnssReady = m_gnss.initialize().is_ok();

    if (m_usb.BindMscBounceBuffer(m_usbMscBounce).is_ok())
    {
        report.usbReady = m_usb.initialize().is_ok();
    }

    return report;
}

void TDeckLiveServices::TickAll(std::uint64_t nowMs) noexcept
{
    (void)m_supervisor.Tick(nowMs);
    (void)m_mesh->Pump(nowMs);
    (void)m_wifiBurst.Tick(nowMs);
    (void)m_wifiController.TickScheduler(nowMs);
    (void)m_wifiOsi.PollTimers(nowMs * 1000ULL);
    PumpGnssClock(nowMs);
    if (IsUsbMscActive())
    {
        (void)m_usb.poll_mass_storage_io();
    }
}

void TDeckLiveServices::SetFastbootLatchCallback(
    hardware::realizations::FastbootBcbLatchCallback cb, void* ctx) noexcept
{
    m_usb.RegisterFastbootLatchCallback(cb, ctx);
}

bool TDeckLiveServices::HasActiveWakeDemand() const noexcept
{
    return IsWifiBurstActive() || IsAudioStreamActive() || IsUsbMscActive();
}

bool TDeckLiveServices::IsWifiBurstActive() const noexcept
{
    const auto st = m_wifiBurst.State();
    return st == environment::network_manager::WifiBurstState::Scanning ||
           st == environment::network_manager::WifiBurstState::Connecting ||
           st == environment::network_manager::WifiBurstState::Connected ||
           st == environment::network_manager::WifiBurstState::BurstLease;
}

bool TDeckLiveServices::IsAudioStreamActive() const noexcept
{
    return m_audioStreamPlaying || !m_audioOut.is_amplifier_muted();
}

bool TDeckLiveServices::IsUsbMscActive() const noexcept
{
    const auto mode = m_usb.active_mode();
    return (mode == hardware::abstract::UsbDeviceMode::MassStorageBlockBridge ||
            mode == hardware::abstract::UsbDeviceMode::CompositeConsoleMassStorage) &&
           m_usb.is_vbus_present();
}

bool TDeckLiveServices::RegisterAllDaemons() noexcept
{
    for (const auto& spec : kDaemonTable)
    {
        init_ns::ServiceUnitDescriptor desc{};
        desc.name.assign(spec.name);
        desc.criticality = spec.criticality;
        desc.autoStart = true;
        if (!m_supervisor.RegisterDaemon(desc, spec.binaryPath).is_ok())
        {
            return false;
        }
        if (!spec.dependency.empty())
        {
            if (!m_supervisor.AddDependency(spec.name, spec.dependency).is_ok())
            {
                return false;
            }
        }
    }
    return true;
}

void TDeckLiveServices::ScanPackages() noexcept
{
    pkg_ns::PackageScanFsCallbacks callbacks{};
    callbacks.context = this;
    callbacks.listDirectory = [](void* /*ctx*/, std::string_view /*dir*/,
                                 std::span<pkg_ns::ScannedFileEntry> /*out*/) noexcept
        -> foundation::Expected<std::size_t> { return static_cast<std::size_t>(0U); };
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
    constexpr std::size_t kPkgScratchOffset = 128U * 1024U;
    (void)m_pkgScanner.ScanAll(
        callbacks,
        std::span<std::uint8_t>{m_psramWorkspace.loaderSnapshotScratch.data() + kPkgScratchOffset,
                                SystemPsramWorkspace::kLoaderSnapshotBytes - kPkgScratchOffset});
}

void TDeckLiveServices::PumpGnssClock(std::uint64_t nowMs) noexcept
{
    const auto pumped = m_gnss.pump_serial_stream();
    if (!pumped.has_value() || pumped.value() == 0U)
    {
        return;
    }
    hardware::abstract::GnssRawFix raw{};
    if (!m_gnss.poll_latest_fix(raw).is_ok() || !raw.fix_valid || raw.fix_dimension == 0U)
    {
        return;
    }
    environment::navigation_service::GnssFixSample sample{};
    sample.position.latE7 = raw.latitude_e7;
    sample.position.lonE7 = raw.longitude_e7;
    sample.position.altMm = raw.altitude_mm;
    sample.position.hasAltitude = true;
    sample.fixTimestampMs = nowMs;
    sample.hdopHundredths = raw.hdop_hundredths;
    sample.satellitesUsed = raw.satellites_used;
    sample.valid = true;
    (void)m_navigation.UpdateFix(sample);
    if (raw.utc_unix_seconds >=
        environment::settings_broker_service::WallClockManager::kMinValidSyncUnixSec)
    {
        const api::system::UtcTimestamp utc{raw.utc_unix_seconds, 0U};
        (void)m_storageClock.Clock().ApplyGnssSync(utc, false, &m_storageClock.RtcAdapter());
    }
}

foundation::Status TDeckLiveServices::HookStartDaemon(void* ctx, std::string_view name,
                                                      std::string_view /*binaryPath*/) noexcept
{
    auto* self = static_cast<TDeckLiveServices*>(ctx);
    const std::size_t idx = FindDaemonIndex(name);
    if (idx >= self->m_daemonRunning.size())
    {
        return foundation::StatusCode::NotFound;
    }
    self->m_daemonRunning[idx] = true;
    return foundation::Status::ok();
}

foundation::Status TDeckLiveServices::HookStopDaemon(void* ctx, std::string_view name) noexcept
{
    auto* self = static_cast<TDeckLiveServices*>(ctx);
    const std::size_t idx = FindDaemonIndex(name);
    if (idx >= self->m_daemonRunning.size())
    {
        return foundation::StatusCode::NotFound;
    }
    self->m_daemonRunning[idx] = false;
    return foundation::Status::ok();
}

bool TDeckLiveServices::HookPollHeartbeat(void* ctx, std::string_view name) noexcept
{
    auto* self = static_cast<TDeckLiveServices*>(ctx);
    const std::size_t idx = FindDaemonIndex(name);
    return (idx < self->m_daemonRunning.size()) && self->m_daemonRunning[idx];
}

foundation::Status TDeckLiveServices::HookMapXipSegment(
    void* ctx, GbxProcessId ownerId, std::uint64_t packageHash64, std::uint16_t pageIndex,
    std::uint16_t backingPageNumber, std::uintptr_t /*virtualBase*/, std::size_t /*sizeBytes*/,
    GbxXipPlacement placement, GbxMemoryProtection protection) noexcept
{
    auto* self = static_cast<TDeckLiveServices*>(ctx);
    const auto kind = (placement == GBX_XIP_FLASH_CACHE) ? xip_ns::XipBackingKind::kFlashXip
                                                         : xip_ns::XipBackingKind::kPsramXip;
    const auto mapped = self->m_xipMmu.MapPage(ownerId, packageHash64, pageIndex, backingPageNumber,
                                               kind, protection);
    return mapped.has_value() ? foundation::Status::ok() : mapped.error();
}

void TDeckLiveServices::HookEvictXipOwner(void* ctx, GbxProcessId ownerId) noexcept
{
    auto* self = static_cast<TDeckLiveServices*>(ctx);
    (void)self->m_xipMmu.EvictOwner(ownerId);
}

void TDeckLiveServices::HookFlushXipCaches(void* /*ctx*/, bool /*flushI*/, bool /*flushD*/) noexcept
{
}

std::uint64_t TDeckLiveServices::HookOsiNowUs(void* ctx) noexcept
{
    auto* self = static_cast<TDeckLiveServices*>(ctx);
    return self->m_storageClock.RtcAdapter().ReadMonotonicRtcUs();
}

} // namespace gbx::system_image
