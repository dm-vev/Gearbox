/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckShellBridgeLifecycle.cpp
 *
 * PSRAM-placed `TDeckShellBridge` lifecycle, shell
 * callbacks (`persistSettings`, `launchGbxPackage`, `setUsbMode`,
 * `configureBridge`), and VFS-backed Vault hooks.
 */

#include "TDeckDaemonExecutor.hpp"
#include "TDeckOsServices.hpp"
#include "TDeckShellBridge.hpp"
#include "TDeckShellPersistence.hpp"
#include "TDeckVaultHooks.hpp"
#include "TDeckWifiDiscovery.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Applications/MeshCommunicator/MeshLiveBinding.hpp"

#include <new>

namespace gbx::system_image
{
namespace
{

namespace fnd = gbx::foundation;
namespace ds = gbx::apps::desktop_shell;

TDeckStorageClock* g_activeStorageClock = nullptr;
constexpr std::size_t AlignUp16(std::size_t n) noexcept
{
    return (n + 15U) & ~static_cast<std::size_t>(15U);
}

} // namespace

namespace detail
{
void PersistShellSettings(ShellBridgeDeps& deps, const ds::LiveSettingsSnapshot& snap) noexcept
{
    if (!deps.context)
        return;
    auto& live = *deps.context;
    const std::string_view host =
        snap.bridgeHost.view().empty() ? ds::kDefaultBridgeHost : snap.bridgeHost.view();
    if (!deps.bridgeSync.ConfigureEndpoint(host, snap.bridgeToken.view()).is_ok())
    {
        live.settingsSaved = false;
        return;
    }
    live.settingsSaved = SavePersistedSettingsSnapshot(deps.storageClock, live, snap);
    if (!live.settingsSaved)
    {
        return;
    }
#if defined(__XTENSA__)
    bootloader::esp32s3::HardwareBringup::Instance().LogLine(
        snap.oobeCompleted ? "[OS] Settings saved oobe=1" : "[OS] Settings saved oobe=0");
#endif
    if (deps.wifi)
    {
        (void)deps.wifi->LoadFromSettings(deps.storageClock.Settings());
    }
}

bool LaunchShellGbxPackage(ShellBridgeDeps& deps, std::string_view appId,
                           std::uint64_t nowMs) noexcept
{
    return deps.executor && deps.executor->LaunchGbxApplication(appId, nowMs).has_value();
}

bool ApplyShellUsbMode(ShellBridgeDeps& deps, std::uint8_t usbMode) noexcept
{
    if (usbMode == 1U)
    {
        return deps.services.EnableUsbMassStorageSd().is_ok();
    }
    const auto mode =
        (usbMode == 2U)
            ? hardware::abstract::UsbDeviceMode::CdcAcmSerial
            : ((usbMode == 3U) ? hardware::abstract::UsbDeviceMode::CompositeConsoleMassStorage
                               : hardware::abstract::UsbDeviceMode::ChargingOnly);
    return deps.services.SetUsbMode(mode).is_ok();
}

bool ConfigureShellBridgeEndpoint(ShellBridgeDeps& deps, std::string_view hostPort,
                                  std::string_view token) noexcept
{
    if (!deps.bridgeSync.ConfigureEndpoint(hostPort, token).is_ok())
        return false;
    deps.bridgeSync.RequestSyncNow();
    return true;
}

apps::security_vault::VaultFileHooks MakeVfsVaultHooks(ShellBridgeDeps& deps) noexcept
{
    apps::security_vault::VaultFileHooks h{};
    h.userContext = &deps.storageClock;
    h.writeFile = [](void* ctx, std::string_view p,
                     std::span<const std::uint8_t> d) noexcept -> fnd::Status
    { return WriteVfsFileHelper(*static_cast<TDeckStorageClock*>(ctx), p, d); };
    h.readFile = ReadVaultFile;
    h.scrubFile = ScrubVaultFile;
    h.clipboard = ClipboardHooks(deps.services);
    return h;
}

} // namespace detail

TDeckShellBridge::TDeckShellBridge(TDeckStorageClock& sc, TDeckLiveServices& svc,
                                   TDeckRadioAudioPump& ra, TDeckBridgeSyncPump& br,
                                   SystemPsramWorkspace& ws) noexcept
    : m_deps{sc, svc, ra, br, ws}
{
}

TDeckShellBridge::~TDeckShellBridge() noexcept
{
    detail::DestroyMapMediaBridge(m_mapMedia);
    detail::DestroyCommsBridge(m_comms);
    detail::DestroySystemBridge(m_system);
    detail::DestroyCoreBridge(m_core);
    if (g_activeStorageClock == &m_deps.storageClock)
        g_activeStorageClock = nullptr;
    m_mapMedia = nullptr;
    m_comms = nullptr;
    m_system = nullptr;
    m_core = nullptr;
}

std::size_t TDeckShellBridge::RequiredPsramBytes() noexcept
{
    return AlignUp16(sizeof(TDeckShellBridge)) + detail::CoreBridgeRequiredBytes() +
           detail::SystemBridgeRequiredBytes() + detail::CommsBridgeRequiredBytes() +
           detail::MapMediaBridgeRequiredBytes();
}

TDeckShellBridge*
TDeckShellBridge::PlacementCreateInPsram(std::span<std::uint8_t> arena, TDeckStorageClock& sc,
                                         TDeckLiveServices& svc, TDeckRadioAudioPump& ra,
                                         TDeckBridgeSyncPump& br, SystemPsramWorkspace& ws) noexcept
{
    if (arena.size() < RequiredPsramBytes())
    {
        return nullptr;
    }
    auto* self = new (arena.data()) TDeckShellBridge(sc, svc, ra, br, ws);
    std::size_t off = AlignUp16(sizeof(TDeckShellBridge));
    self->m_core = detail::PlacementInitCoreBridge(
        arena.subspan(off, detail::CoreBridgeRequiredBytes()), self->m_deps);
    off += detail::CoreBridgeRequiredBytes();
    self->m_system = detail::PlacementInitSystemBridge(
        arena.subspan(off, detail::SystemBridgeRequiredBytes()), self->m_deps);
    off += detail::SystemBridgeRequiredBytes();
    self->m_comms = detail::PlacementInitCommsBridge(
        arena.subspan(off, detail::CommsBridgeRequiredBytes()), self->m_deps);
    off += detail::CommsBridgeRequiredBytes();
    self->m_mapMedia = detail::PlacementInitMapMediaBridge(
        arena.subspan(off, detail::MapMediaBridgeRequiredBytes()), self->m_deps);
    return self->IsReady() ? self : nullptr;
}

void TDeckShellBridge::StartRadio() noexcept
{
    auto& live = *m_deps.context;
    auto& ctrl = live.mesh->Controller();
    ctrl.SetLocalNodeNumber(m_deps.services.Mesh().LocalNodeNumber());
    auto settings = detail::LoadRadioSettings(m_deps.storageClock, ctrl.ActiveProtocol());
    if (!live.configureRadio(this, settings))
    {
        (void)live.meshStatus.assign("Radio configuration unavailable");
        if (ctrl.ActiveProtocol() != m_deps.services.Mesh().ActiveProtocol())
        {
            (void)ctrl.HotSwitchProtocol();
        }
    }
}

void TDeckShellBridge::PopulateContext(ds::DesktopShellLiveContext& ctx) noexcept
{
    if (m_core != nullptr)
    {
        detail::PopulateCoreBridgeContext(*m_core, ctx);
    }
    if (m_system != nullptr)
    {
        detail::PopulateSystemBridgeContext(*m_system, ctx);
    }
    if (m_comms != nullptr)
    {
        detail::PopulateCommsBridgeContext(*m_comms, ctx);
    }
    if (m_mapMedia != nullptr)
    {
        detail::PopulateMapMediaBridgeContext(*m_mapMedia, ctx);
    }
    g_activeStorageClock = &m_deps.storageClock;
    m_deps.context = &ctx;
    ctx.hostCtx = this;
    ctx.configureRadio = [](void* raw, ds::LiveRadioSettings cfg) noexcept
    {
        auto& self = *static_cast<TDeckShellBridge*>(raw);
        auto& deps = self.m_deps;
        auto& live = *deps.context;
        const auto region = detail::ResolveRegion(cfg.region);
        const auto protocol = live.mesh->Controller().ActiveProtocol();
        const auto st = deps.radioAudio.ConfigureRadio(protocol, region, cfg.preset, cfg.powerDbm,
                                                       self.m_lastNowMs);
        if (st.is_ok())
        {
            cfg.powerDbm = api::mesh_radio::regulatory_band_for(region).clamp_sx1262_tx_power_dbm(
                cfg.powerDbm);
            live.radio = cfg;
        }
        return st.is_ok();
    };
    ctx.applyTimeZone = [](void* raw, std::int16_t offset) noexcept
    {
        auto& sc = static_cast<TDeckShellBridge*>(raw)->m_deps.storageClock;
        return sc.Clock()
            .SetTimeZoneOffset(api::system::TimeZoneOffset::from_seconds(offset * 60), nullptr)
            .is_ok();
    };
    ctx.persistSettings = &TDeckShellBridge::HookPersistSettings;
    ctx.launchGbxPackage = &TDeckShellBridge::HookLaunchGbxPackage;
    ctx.setUsbMode = &TDeckShellBridge::HookSetUsbMode;
    ctx.configureBridge = &TDeckShellBridge::HookConfigureBridge;
    ctx.scanWifiNetworks = &TDeckShellBridge::HookScanWifiNetworks;
    ctx.connectWifi = &TDeckShellBridge::HookConnectWifi;
    ctx.telegramAuthAction = &TDeckShellBridge::HookTelegramAuthAction;
    ctx.wifiScan = m_deps.services.WifiVault().ScanResults();
    ctx.bridgeStatus = m_deps.bridgeSync.StatusSnapshot();
}

void TDeckShellBridge::RefreshLiveStatus(ds::DesktopShellLiveContext& ctx,
                                         std::uint64_t nowMs) noexcept
{
    const bool refresh = nowMs - m_lastNowMs >= 8U;
    if (refresh)
    {
        m_lastNowMs = nowMs;
    }
    if (refresh && m_comms && ctx.mesh)
    {
        detail::RefreshCommsBridge(*m_comms, ctx, nowMs);
    }
    // Deliver network completions on every link poll, even within one display interval.
    if (m_system != nullptr)
    {
        detail::RefreshSystemBridgeState(*m_system, nowMs);
    }
    if (refresh && m_mapMedia != nullptr)
    {
        detail::RefreshMapMediaBridgeState(*m_mapMedia, nowMs);
    }
    detail::RefreshWifiDiscovery(m_deps, ctx, nowMs);
    auto status = m_deps.bridgeSync.StatusSnapshot();
    // The transport snapshot does not own the live inbox and radio revision.
    status.commsVersion = ctx.bridgeStatus.commsVersion;
    ctx.commsDirty |= ctx.bridgeStatus.wifiConnected != status.wifiConnected ||
                      ctx.bridgeStatus.wifiRssiDbm != status.wifiRssiDbm ||
                      ctx.bridgeStatus.bridgeConnected != status.bridgeConnected ||
                      ctx.bridgeStatus.pendingOutbox != status.pendingOutbox;
    ctx.bridgeStatus = status;
    if (refresh)
        if (auto* os = TDeckOsServices::Active())
            os->PopulateSystemStats(ctx.sysStats);
}

apps::security_vault::VaultFileHooks TDeckShellBridge::MakeVaultHooks() noexcept
{
    return detail::MakeVfsVaultHooks(m_deps);
}

void TDeckShellBridge::HookPersistSettings(void* ctx, const ds::LiveSettingsSnapshot& s) noexcept
{
    detail::PersistShellSettings(static_cast<TDeckShellBridge*>(ctx)->m_deps, s);
}

bool TDeckShellBridge::HookLaunchGbxPackage(void* ctx, std::string_view appId) noexcept
{
    auto* self = static_cast<TDeckShellBridge*>(ctx);
    return detail::LaunchShellGbxPackage(self->m_deps, appId, self->m_lastNowMs);
}

bool TDeckShellBridge::HookSetUsbMode(void* ctx, std::uint8_t mode) noexcept
{
    return detail::ApplyShellUsbMode(static_cast<TDeckShellBridge*>(ctx)->m_deps, mode);
}

bool TDeckShellBridge::HookConfigureBridge(void* ctx, std::string_view h,
                                           std::string_view t) noexcept
{
    return detail::ConfigureShellBridgeEndpoint(static_cast<TDeckShellBridge*>(ctx)->m_deps, h, t);
}

} // namespace gbx::system_image
#if defined(__XTENSA__)
namespace gbx::api::system
{
// Bare-metal World0 system image always passes VFS `VaultFileHooks` into
// `TotpVaultPersistence::{SaveToFile,LoadFromFile}`; its fallback `api::storage::File`
// path is unreachable here, so return `NotSupported` for non-zero raw handles.
__attribute__((weak)) foundation::Status
DescriptorHandle::close_raw_handle(RawHandleValue raw) noexcept
{
    if (raw == kInvalidRawHandle)
        return foundation::Status::ok();
    if (auto* sc = gbx::system_image::g_activeStorageClock; sc != nullptr)
        return sc->Vfs().Close(static_cast<kernel::virtual_file_system::VfsDescriptor>(raw),
                               gbx::system_image::VfsStorageFileAdapter::SystemCaller().processId);
    return foundation::Status{foundation::StatusCode::InvalidHandle};
}
} // namespace gbx::api::system
#endif
