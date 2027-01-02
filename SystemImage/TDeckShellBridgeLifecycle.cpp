/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckShellBridgeLifecycle.cpp
 *
 * PSRAM-placed `TDeckShellBridge` lifecycle, VFS read/write helpers, shell
 * callbacks (`persistSettings`, `launchGbxPackage`, `setUsbMode`,
 * `configureBridge`), and VFS-backed Vault hooks.
 */

#include "TDeckDaemonExecutor.hpp"
#include "TDeckShellBridge.hpp"
#include "TDeckShellPersistence.hpp"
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

constexpr std::size_t AlignUp16(std::size_t n) noexcept
{
    return (n + 15U) & ~static_cast<std::size_t>(15U);
}

} // namespace

namespace detail
{
[[nodiscard]] fnd::Expected<std::size_t> ReadByteFile(TDeckStorageClock& sc, std::string_view path,
                                                      std::span<std::uint8_t> out) noexcept
{
    std::size_t n = 0U;
    const auto st = detail::ReadVfsFileHelper(sc, path, out, n);
    return st.is_ok() ? fnd::Expected<std::size_t>{n} : fnd::unexpected(st);
}

fnd::Status ReadVfsFileHelper(TDeckStorageClock& sc, std::string_view path,
                              std::span<std::uint8_t> outBuf, std::size_t& outBytes) noexcept
{
    const auto caller = VfsStorageFileAdapter::SystemCaller();
    const auto fd = sc.Vfs().Open(path, GBX_OPEN_READ, caller);
    if (!fd.has_value())
    {
        return fd.error();
    }
    const auto n = sc.Vfs().Read(fd.value(), caller.processId, 0ULL, outBuf);
    (void)sc.Vfs().Close(fd.value(), caller.processId);
    if (!n.has_value())
    {
        return n.error();
    }
    outBytes = n.value();
    return fnd::Status::ok();
}

fnd::Status WriteVfsFileHelper(TDeckStorageClock& sc, std::string_view path,
                               std::span<const std::uint8_t> data) noexcept
{
    const auto caller = VfsStorageFileAdapter::SystemCaller();
    if (const std::size_t slash = path.rfind('/'); slash != std::string_view::npos && slash > 0U)
    {
        const std::string_view parent = path.substr(0U, slash);
        if (parent.rfind('/') > 0U)
        {
            (void)sc.Vfs().Mkdir(parent, caller);
        }
    }
    return sc.Vfs().WriteFileAtomic(path, data, caller);
}

void PersistShellSettings(ShellBridgeDeps& deps, const ds::LiveSettingsSnapshot& snap) noexcept
{
    ds::DesktopShellLiveContext scratchCtx{};
    auto& live = deps.context ? *deps.context : scratchCtx;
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
    return deps.bridgeSync.ConfigureEndpoint(hostPort, token).is_ok();
}

apps::security_vault::VaultFileHooks MakeVfsVaultHooks(ShellBridgeDeps& deps) noexcept
{
    apps::security_vault::VaultFileHooks h{};
    h.userContext = &deps.storageClock;
    h.writeFile = [](void* ctx, std::string_view p,
                     std::span<const std::uint8_t> d) noexcept -> fnd::Status
    { return WriteVfsFileHelper(*static_cast<TDeckStorageClock*>(ctx), p, d); };
    h.readFile = [](void* ctx, std::string_view p,
                    std::span<std::uint8_t> d) noexcept -> fnd::Expected<std::size_t>
    { return ReadByteFile(*static_cast<TDeckStorageClock*>(ctx), p, d); };
    h.scrubFile = [](void* ctx, std::string_view p) noexcept -> fnd::Status
    {
        return static_cast<TDeckStorageClock*>(ctx)->Vfs().Unlink(
            p, VfsStorageFileAdapter::SystemCaller());
    };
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
    const auto status = m_deps.bridgeSync.StatusSnapshot();
    ctx.commsDirty |= ctx.bridgeStatus.wifiConnected != status.wifiConnected ||
                      ctx.bridgeStatus.wifiRssiDbm != status.wifiRssiDbm ||
                      ctx.bridgeStatus.bridgeConnected != status.bridgeConnected ||
                      ctx.bridgeStatus.pendingOutbox != status.pendingOutbox;
    ctx.bridgeStatus = status;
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
    return (raw == kInvalidRawHandle) ? foundation::Status::ok()
                                      : foundation::Status{foundation::StatusCode::NotSupported};
}
} // namespace gbx::api::system
#endif
