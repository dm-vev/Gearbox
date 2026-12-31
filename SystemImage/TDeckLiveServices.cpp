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
#include "TDeckWifiBlobHooks.hpp"

#include <new>

#include "gbx/Hardware/Realizations/Esp32S3WifiBlobOsiV9.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiOsiExtended.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiOsiPool.hpp"

namespace gbx::system_image
{
namespace
{

namespace init_ns = gbx::environment::init_supervisor;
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

#if defined(GEARBOX_TARGET_ESP32S3)
alignas(16) std::array<std::uint8_t, 24U * 1024U> g_wifiDramDmaArena{};
hardware::realizations::Esp32S3WifiBlobBridge* g_wifiBlobBridge = nullptr;
kernel::architecture::isa::xtensa::XtensaInterruptRouter* g_wifiIrqRouter = nullptr;
TDeckKernelRuntime* g_wifiKernelRuntime = nullptr;
#endif
void HookBlobRxToNetif(void* ctx, std::span<const std::uint8_t> ethFrame) noexcept
{
    auto* netif = static_cast<api::networking::BareMetalNetif*>(ctx);
    api::networking::MacAddress dst{}, src{};
    api::networking::EtherType ethType{};
    const auto pl =
        api::networking::BareMetalNetif::DecodeEthernetFrame(ethFrame, dst, src, ethType);
    if (netif == nullptr || !pl.has_value() || ethType != api::networking::EtherType::Arp)
    {
        return;
    }
    std::array<std::uint8_t, 64> reply{};
    const auto len = netif->HandleArpFrame(*pl, 0ULL, reply);
#if defined(GEARBOX_TARGET_ESP32S3)
    if (g_wifiBlobBridge != nullptr && len.has_value() && *len > 0U)
    {
        static_cast<void>(g_wifiBlobBridge->TransmitFrame({reply.data(), *len}));
    }
#else
    static_cast<void>(len);
#endif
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
    , m_wifiOsi(hardware::realizations::WifiOsiHooks{&TDeckLiveServices::HookOsiNowUs,
                                                     &wifi_hooks::ReadCoreId, &wifi_hooks::IrqSave,
                                                     &wifi_hooks::IrqRestore, this})
    , m_wifiController(m_wifiBurst, m_wifiVault, m_netif)
    , m_syncFsm(m_outbox)
{
    // Place non-DMA MeshDaemon protocol state machine in PSRAM workspace after ArenaManager.
    constexpr std::size_t kMeshOffset = 64U * 1024U;
    constexpr std::size_t kPkgScratchOffset = 128U * 1024U;
    static_assert(sizeof(kernel::memory::ArenaManager) <= kMeshOffset,
                  "ArenaManager overlaps MeshDaemon slot in loaderSnapshotScratch");
    static_assert(kMeshOffset + sizeof(environment::mesh_radio_service::MeshDaemon) <=
                      kPkgScratchOffset,
                  "MeshDaemon overlaps package scratch slot in loaderSnapshotScratch");
    static_assert(kPkgScratchOffset < SystemPsramWorkspace::kLoaderSnapshotBytes,
                  "Package scratch offset exceeds loaderSnapshotScratch");
    m_mesh = new (m_psramWorkspace.loaderSnapshotScratch.data() + kMeshOffset)
        environment::mesh_radio_service::MeshDaemon();
#if defined(GEARBOX_TARGET_ESP32S3)
    g_wifiIrqRouter = &kernel.SocRuntime().Router();
    g_wifiKernelRuntime = &kernel;
#endif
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
    if (!m_hasDaemonCallbacks)
        m_supervisor.AttachIpcCallbacks(init_ns::DaemonIpcCallbacks{
            this, &TDeckLiveServices::HookStartDaemon, &TDeckLiveServices::HookStopDaemon,
            &TDeckLiveServices::HookPollHeartbeat});
    if (RegisterAllDaemons())
    {
        if (const auto booted = m_supervisor.BootAll(nowMs); booted.has_value())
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
#if defined(GEARBOX_TARGET_ESP32S3)
    using PoolT = hardware::realizations::Esp32S3WifiOsiPool;
    using BridgeT = hardware::realizations::Esp32S3WifiBlobBridge;
    using ExtT = hardware::realizations::Esp32S3WifiOsiExtended;
    constexpr std::size_t kWifiCtrlPoolBytes = 96U * 1024U;
    constexpr std::size_t kPoolOff = kWifiCtrlPoolBytes;
    constexpr std::size_t kBridgeOff = kPoolOff + ((sizeof(PoolT) + 31U) & ~std::size_t{31U});
    constexpr std::size_t kExtOff = kBridgeOff + ((sizeof(BridgeT) + 31U) & ~std::size_t{31U});
    static_assert((kExtOff + sizeof(ExtT)) <= SystemPsramWorkspace::kWifiNetScratchBytes,
                  "Wi-Fi blob objects overflow wifiNetScratch");
    auto* ws = m_psramWorkspace.wifiNetScratch.data();
    auto* pool = new (ws + kPoolOff) PoolT();
    if (pool->AttachBacking(g_wifiDramDmaArena, {ws, kWifiCtrlPoolBytes}).is_ok())
    {
        auto* ext = new (ws + kExtOff)
            ExtT(m_wifiOsi, nullptr,
                 wifi_hooks::MakeSchedulerHooks(g_wifiKernelRuntime, &m_wifiOsi), pool);
        g_wifiBlobBridge = new (ws + kBridgeOff) BridgeT();
        m_wifiBlobBridge = g_wifiBlobBridge;
        hardware::realizations::BindWifiBlobOsiRuntime(
            ext, wifi_hooks::MakeIrqCallbacks(g_wifiIrqRouter));
    }
#endif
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
    if (!m_externalMeshPump)
    {
        (void)m_mesh->Pump(nowMs);
    }
    (void)m_wifiBurst.Tick(nowMs);
    (void)m_wifiController.TickScheduler(nowMs);
    (void)m_wifiOsi.PollTimers(m_wifiOsi.MonotonicTimeUs());
#if defined(GEARBOX_TARGET_ESP32S3)
    if (!m_externalWifiPump && m_wifiBlobBridge != nullptr)
    {
        static_cast<void>(m_wifiBlobBridge->DrainRxToNetif(&HookBlobRxToNetif, &m_netif));
    }
#else
    static_cast<void>(&HookBlobRxToNetif);
#endif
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

foundation::Status TDeckLiveServices::EnableUsbMassStorageSd() noexcept
{
    auto* sdDev = m_storageClock.ActiveSdDevice();
    if (sdDev == nullptr || !sdDev->is_media_present())
    {
        return foundation::StatusCode::DeviceOffline;
    }
    hardware::abstract::UsbMassStorageLunBinding lun{};
    lun.backing_storage = sdDev;
    lun.read_only = sdDev->is_write_protected();
    lun.expected_media_generation = sdDev->media_generation();
    return m_usb.configure_mode(hardware::abstract::UsbDeviceMode::MassStorageBlockBridge, &lun);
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
        if (!m_supervisor.RegisterDaemon(desc, spec.binaryPath).is_ok() ||
            (!spec.dependency.empty() &&
             !m_supervisor.AddDependency(spec.name, spec.dependency).is_ok()))
        {
            return false;
        }
    }
    return true;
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

std::uint64_t TDeckLiveServices::HookOsiNowUs(void* ctx) noexcept
{
    auto* self = static_cast<TDeckLiveServices*>(ctx);
    const std::uint32_t ps = wifi_hooks::IrqSave(nullptr);
    const std::uint64_t us = self->m_storageClock.RtcAdapter().ReadMonotonicRtcUs();
    wifi_hooks::IrqRestore(nullptr, ps);
    return us;
}

} // namespace gbx::system_image
