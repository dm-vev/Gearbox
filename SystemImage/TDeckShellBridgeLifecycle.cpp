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

#include "TDeckBridgeControlParse.hpp"
#include "TDeckOsServices.hpp"
#include "TDeckShellBridge.hpp"
#include "TDeckShellPersistence.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#if defined(__XTENSA__)
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#endif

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

TDeckStorageClock* g_activeStorageClock = nullptr;

[[nodiscard]] fnd::Expected<std::size_t> ReadByteFile(TDeckStorageClock& sc, std::string_view path,
                                                      std::span<std::uint8_t> out) noexcept
{
    std::size_t n = 0U;
    if (const auto s = detail::ReadVfsFileHelper(sc, path, out, n); s.is_ok())
    {
        return n;
    }
    return fnd::unexpected(fnd::Status{fnd::StatusCode::NotFound});
}

} // namespace

namespace detail
{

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
    detail::SavePersistedSettingsSnapshot(deps.storageClock, nullptr, snap);
    const std::string_view host =
        snap.bridgeHost.view().empty() ? ds::kDefaultBridgeHost : snap.bridgeHost.view();
    (void)deps.bridgeSync.ConfigureEndpoint(host, snap.bridgeToken.view());
    if (auto* os = TDeckOsServices::Active(); os != nullptr)
        os->SyncUnlockPin(snap.unlockPin.view(), snap.panicPin.view());
}

bool LaunchShellGbxPackage(ShellBridgeDeps& deps, std::string_view appId,
                           std::uint64_t nowMs) noexcept
{
    if (deps.daemonExec != nullptr)
        return deps.daemonExec->LaunchGbxApplication(appId, nowMs).has_value();
    constexpr std::size_t kOff = 128U * 1024U;
    constexpr std::size_t kManifestBytes = 16U * 1024U;
    auto tail = std::span<std::uint8_t>(deps.psramWorkspace.loaderSnapshotScratch.data() + kOff,
                                        SystemPsramWorkspace::kLoaderSnapshotBytes - kOff);
    auto img = tail.subspan(0U, tail.size() - kManifestBytes);
    auto mf = std::span<char>(reinterpret_cast<char*>(tail.data() + img.size()), kManifestBytes);
    kernel::loader::ImageStorageReader r{};
    r.context = &deps.storageClock;
    r.readFile = [](void* ctx, std::string_view path,
                    std::span<std::uint8_t> out) noexcept -> fnd::Expected<std::size_t>
    { return ReadByteFile(*static_cast<TDeckStorageClock*>(ctx), path, out); };
    const GbxSystemCallTableV1 syscalls{};
    std::int32_t exitCode = 0;
    return deps.services.ImageLoader()
        .LoadFromSd(appId, 16U, 0U, r, img, mf, syscalls, GBX_CAP_VFS_READ, {}, nullptr, exitCode,
                    nowMs)
        .has_value();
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
    return deps.services.Usb().configure_mode(mode).is_ok();
}

bool ConfigureShellBridgeEndpoint(ShellBridgeDeps& deps, std::string_view hostPort,
                                  std::string_view token) noexcept
{
    const bool ok = deps.bridgeSync.ConfigureEndpoint(hostPort, token).is_ok();
    if (ok)
    {
        deps.bridgeSync.RequestSyncNow();
    }
    return ok;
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
    : m_deps{sc, svc, ra, br, ws, nullptr}
{
    g_activeStorageClock = &sc;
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

void TDeckShellBridge::PopulateContext(ds::DesktopShellLiveContext& ctx) noexcept
{
    if (m_core != nullptr) detail::PopulateCoreBridgeContext(*m_core, ctx);
    if (m_system != nullptr) detail::PopulateSystemBridgeContext(*m_system, ctx);
    if (m_comms != nullptr) detail::PopulateCommsBridgeContext(*m_comms, ctx);
    if (m_mapMedia != nullptr) detail::PopulateMapMediaBridgeContext(*m_mapMedia, ctx);
    ctx.hostCtx = this;
    ctx.persistSettings = &TDeckShellBridge::HookPersistSettings;
    ctx.launchGbxPackage = &TDeckShellBridge::HookLaunchGbxPackage;
    ctx.setUsbMode = &TDeckShellBridge::HookSetUsbMode;
    ctx.configureBridge = &TDeckShellBridge::HookConfigureBridge;
    ctx.scanWifiNetworks = &TDeckShellBridge::HookScanWifiNetworks;
    ctx.connectWifi = &TDeckShellBridge::HookConnectWifi;
    ctx.telegramAuthAction = &TDeckShellBridge::HookTelegramAuthAction;
    ctx.bridgeStatus = m_deps.bridgeSync.StatusSnapshot();
}

void TDeckShellBridge::RefreshLiveStatus(ds::DesktopShellLiveContext& ctx,
                                         std::uint64_t nowMs) noexcept
{
    m_lastNowMs = nowMs;
    if (m_system != nullptr) detail::RefreshSystemBridgeState(*m_system, nowMs);
    if (m_mapMedia != nullptr) detail::RefreshMapMediaBridgeState(*m_mapMedia, nowMs);
    ctx.bridgeStatus = m_deps.bridgeSync.StatusSnapshot();
    if (m_comms != nullptr) detail::RefreshCommsBridgeState(*m_comms, ctx, nowMs);
    if (auto* os = TDeckOsServices::Active(); os != nullptr) os->PopulateSystemStats(ctx.sysStats);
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
bool TDeckShellBridge::HookScanWifiNetworks(void* ctx, ds::LiveWifiScanEntry* outEntries,
                                            std::size_t maxEntries, std::size_t& outCount) noexcept
{
    outCount = 0U;
    auto* self = static_cast<TDeckShellBridge*>(ctx);
    auto* radio = (self != nullptr) ? self->m_deps.services.WifiBlobBridge() : nullptr;
    if (radio == nullptr || outEntries == nullptr || maxEntries == 0U)
        return false;
    std::array<hardware::realizations::WifiScanApRecord, 16U> recs{};
    const std::size_t cap = (maxEntries < recs.size()) ? maxEntries : recs.size();
    std::size_t found = 0U;
    const auto st = radio->ScanNearbyNetworks(std::span{recs.data(), cap}, found);
#if defined(__XTENSA__)
    bootloader::TextBuffer<48> msg{st.is_ok() ? "[OS] WiFi scan ok n=" : "[OS] WiFi scan fail rc="};
    msg.AppendUint(st.is_ok() ? static_cast<bootloader::u32>(found)
                              : static_cast<bootloader::u32>(st.code()));
    bootloader::esp32s3::HardwareBringup::Instance().LogLine(msg.View());
#endif
    if (!st.is_ok())
        return false;
    for (std::size_t i = 0U; i < found; ++i)
    {
        auto& dst = outEntries[i];
        dst.ssid.clear(), (void)dst.ssid.assign({recs[i].ssid.data(), recs[i].ssidLength});
        dst.rssiDbm = recs[i].rssiDbm, dst.channel = recs[i].channel, dst.authMode = recs[i].authMode;
    }
    return outCount = found, true;
}
bool TDeckShellBridge::HookConnectWifi(void* ctx, std::string_view ssid,
                                       std::string_view password) noexcept
{
    auto* self = static_cast<TDeckShellBridge*>(ctx);
    if (self == nullptr || ssid.empty()) return false;
    if (self->m_wifiLink != nullptr)
        return self->m_wifiLink->ConfigureWifi(ssid, password).is_ok() &&
               self->m_wifiLink->Start(self->m_lastNowMs).is_ok();
    auto* radio = self->m_deps.services.WifiBlobBridge();
    if (radio == nullptr) return false;
    if (!radio->IsInitialized() &&
        !radio->Initialize(hardware::realizations::BuildDefaultWifiInitConfig()).is_ok())
        return false;
    return radio->StartSta(ssid, password).is_ok();
}
bool TDeckShellBridge::HookTelegramAuthAction(void* ctx, std::uint8_t action,
                                              std::string_view arg) noexcept
{
    auto* self = static_cast<TDeckShellBridge*>(ctx);
    if (self == nullptr)
        return false;
    std::array<char, 160U> buf{};
    const std::string_view req = detail::BuildTelegramAuthRequest(action, arg, buf);
    return !req.empty() && self->m_deps.bridgeSync.SendControlJson(req, self->m_lastNowMs).is_ok();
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
