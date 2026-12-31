/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckOsServices.cpp
 *
 * Initializes and coordinates `LilygoTDeckPlusDevice`, `LiveCompositorRuntime`,
 * `LiveNotificationHub`, `KeymasterStore`, `TDeckKernelIpcBridge`,
 * `TDeckSyscallDispatcher`, `TDeckNetToolClient`, and real `InImageServiceHooks`.
 */

#include "TDeckOsServices.hpp"
#include "TDeckShellBridge.hpp"

#include "gbx/Api/Graphics/E72Renderer.hpp"
#include "gbx/Api/Graphics/Rgb565Canvas.hpp"
#include "gbx/Api/Security/EntropyMonitor.hpp"
#include "gbx/Api/Security/HmacEngine.hpp"
#if defined(__XTENSA__)
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#endif

namespace gbx::system_image
{
namespace
{

namespace fnd = gbx::foundation;
namespace gfx = gbx::api::graphics;
namespace ncs = gbx::environment::notification_center_service;
namespace svs = gbx::environment::security_vault_service;

TDeckOsServices* g_activeOsServices = nullptr;

fnd::Status HookKeymasterWrite(void* ctx, std::string_view path,
                               std::span<const std::uint8_t> data) noexcept
{
    return detail::WriteVfsFileHelper(*static_cast<TDeckStorageClock*>(ctx), path, data);
}

fnd::Expected<std::size_t> HookKeymasterRead(void* ctx, std::string_view path,
                                             std::span<std::uint8_t> dst) noexcept
{
    std::size_t bytes = 0U;
    const auto st =
        detail::ReadVfsFileHelper(*static_cast<TDeckStorageClock*>(ctx), path, dst, bytes);
    return st.is_ok() ? fnd::Expected<std::size_t>{bytes} : fnd::unexpected(st);
}

fnd::Status HookKeymasterScrub(void* ctx, std::string_view path) noexcept
{
    return static_cast<TDeckStorageClock*>(ctx)->Vfs().Unlink(
        path, VfsStorageFileAdapter::SystemCaller());
}

fnd::Status HookKeymasterPurgeDir(void* ctx, std::string_view dirPath) noexcept
{
    auto* sc = static_cast<TDeckStorageClock*>(ctx);
    const auto caller = VfsStorageFileAdapter::SystemCaller();
    std::uint64_t cookie = 0ULL;
    for (int i = 0; i < 32; ++i)
    {
        GbxDirectoryEntry e{};
        const auto ok = sc->Vfs().ReadDir(dirPath, cookie, e, caller);
        if (!ok.has_value() || !ok.value())
            break;
        fnd::StaticString<96U> full{};
        if (e.type != GBX_NODE_DIRECTORY && full.assign(dirPath) && full.append_char('/') &&
            full.append(std::string_view{e.name, e.name_length}))
            (void)sc->Vfs().Unlink(full.view(), caller);
        cookie = e.next_cookie;
    }
    return fnd::Status::ok();
}

fnd::Status HookDeviceHmac(void*, std::span<const std::uint8_t> msg,
                           std::span<std::uint8_t, 32U> outDigest) noexcept
{
    constexpr std::array<std::uint8_t, 16U> kSalt{0x47U, 0x42U, 0x58U, 0x36U, 0x54U, 0x44U,
                                                  0x45U, 0x43U, 0x4BU, 0x50U, 0x4CU, 0x55U,
                                                  0x53U, 0x56U, 0x31U, 0x00U};
    const auto mac = api::security::HmacEngine::Compute(kSalt, msg);
    if (!mac.has_value())
        return mac.error();
    std::memcpy(outDigest.data(), mac.value().data(), outDigest.size());
    return fnd::Status::ok();
}

} // namespace

TDeckOsServices::TDeckOsServices(TDeckKernelRuntime& kernel, TDeckStorageClock& storageClock,
                                 TDeckLiveServices& services, TDeckRadioAudioPump& radioAudio,
                                 TDeckBridgeSyncPump& bridgeSync,
                                 TDeckDaemonExecutor& daemonExec) noexcept
    : m_kernel(kernel)
    , m_storageClock(storageClock)
    , m_services(services)
    , m_radioAudio(radioAudio)
    , m_bridgeSync(bridgeSync)
    , m_daemonExec(daemonExec)
    , m_ipcBridge(kernel, storageClock, services, m_notifyHub, m_keymaster)
    , m_syscalls(kernel, storageClock, m_ipcBridge, daemonExec)
    , m_netTools(bridgeSync, services)
{
}

TDeckOsServices* TDeckOsServices::Active() noexcept
{
    return g_activeOsServices;
}

fnd::Status TDeckOsServices::Initialize(std::uint64_t nowMs) noexcept
{
    g_activeOsServices = this;
    const auto devSt = m_device.initialize_board();
    PopulateHardwareInventory();

    m_notifyHub.AttachSinks({this, &TDeckOsServices::HookShowBanner,
                             &TDeckOsServices::HookUpdateUnread, &TDeckOsServices::HookPlayCue});
    BindKeymasterHooks();
    (void)m_keymaster.LoadFromFlash(kKeymasterPath);

    const auto ipcSt = m_ipcBridge.Initialize(nowMs);
    m_daemonExec.SetSyscallBackend(m_syscalls.MakeBackend());
    m_daemonExec.SetAppLaunchTrampoline(TDeckSyscallDispatcher::MakeAppTrampoline());
    m_daemonExec.SetInImageHooks({this, &TDeckOsServices::HookDaemonStart,
                                  &TDeckOsServices::HookDaemonStop,
                                  &TDeckOsServices::HookDaemonPoll});

    m_ready = devSt.is_ok() && ipcSt.is_ok();
    return m_ready ? fnd::Status::ok() : (devSt.is_ok() ? ipcSt : devSt);
}

void TDeckOsServices::PopulateHardwareInventory() noexcept
{
    auto& inv = m_device.hardware_inventory();
    inv.internal_flash_storage = &m_storageClock.FlashDevice();
    inv.audio_output = &m_services.AudioOut();
    inv.audio_input = &m_radioAudio.AudioIn();
    inv.gnss_receiver = &m_services.Gnss();
    inv.register_component(*inv.internal_flash_storage);
    if (auto* sd = m_storageClock.ActiveSdDevice(); sd != nullptr)
    {
        inv.removable_sd_storage = sd;
        inv.register_component(*sd);
    }
    inv.register_component(*inv.audio_output);
    inv.register_component(*inv.audio_input);
    inv.register_component(*inv.gnss_receiver);
}

void TDeckOsServices::BindKeymasterHooks() noexcept
{
    svs::KeymasterStorageHooks hooks{&m_storageClock, &HookKeymasterWrite, &HookKeymasterRead,
                                     &HookKeymasterScrub, &HookKeymasterPurgeDir};
    m_keymaster.SetStorageHooks(hooks);
    m_keymaster.BindHardwareHmac(&HookDeviceHmac, nullptr);
}

void TDeckOsServices::AttachWifiLink(TDeckWifiLinkPump* wifiLink) noexcept
{
    m_wifiLink = wifiLink;
    m_netTools.AttachWifiLink(wifiLink);
}

void TDeckOsServices::TickCore0(std::uint64_t nowMs) noexcept
{
    const bool wifiNow = m_bridgeSync.IsWifiConnected();
    if (wifiNow != m_lastWifiConnected)
    {
        m_lastWifiConnected = wifiNow;
        m_ipcBridge.PublishNetLinkEvent(wifiNow ? "wifi:up" : "wifi:down", nowMs);
    }
    m_ipcBridge.Tick(nowMs);
}

void TDeckOsServices::CompositeOverlay(std::span<std::uint16_t> framebufferPixels,
                                       std::uint64_t nowMs) noexcept
{
    if (framebufferPixels.size() <
        gfx::Rgb565Canvas::kDefaultWidth * gfx::Rgb565Canvas::kDefaultHeight)
    {
        return;
    }
    gfx::Rgb565Canvas canvas{framebufferPixels, gfx::Rgb565Canvas::kDefaultWidth,
                             gfx::Rgb565Canvas::kDefaultHeight};
    (void)m_compositor.RenderFrame(canvas, nowMs);
    const auto& banner = m_compositor.ActiveBanner();
    if (!banner.visible || banner.text.empty())
    {
        return;
    }
    const gfx::Rectangle bar{6, environment::display_compositor::LiveCompositorRuntime::kBannerY,
                             308,
                             environment::display_compositor::LiveCompositorRuntime::kBannerHeight};
    canvas.FillRect(bar, gfx::ColorRgb565::from_rgb888(18U, 26U, 38U));
    canvas.StrokeRect(bar, gfx::ColorRgb565::from_rgb888(80U, 170U, 240U));
    gfx::e72::E72Renderer::DrawTextVertCentered(canvas, bar.x + 6, bar.y, bar.height,
                                                banner.text.view(), gfx::colors::kWhite,
                                                gfx::e72::E72FontFace::Small13);
}

void TDeckOsServices::PublishNotification(std::string_view appId, std::string_view title,
                                          std::string_view body, ncs::AlertPriority priority,
                                          std::uint64_t nowMs) noexcept
{
    ncs::NotificationItem item{};
    (void)item.appId.assign(appId);
    (void)item.title.assign(title);
    (void)item.body.assign(body);
    item.priority = priority;
    item.createdAtMs = nowMs;
    (void)m_notifyHub.Publish(item);
    m_ipcBridge.PublishNotifyEvent(body.empty() ? title : body, nowMs);
    m_ipcBridge.PublishCommsRxEvent(appId, nowMs);
}

void TDeckOsServices::SyncUnlockPin(std::string_view unlockPin, std::string_view panicPin) noexcept
{
    if (unlockPin.size() < svs::KeymasterStore::kMinPinBytes)
    {
        return;
    }
    const std::string_view effectivePanic = (panicPin.size() >= svs::KeymasterStore::kMinPinBytes)
                                                ? panicPin
                                                : std::string_view{"9119"};
    api::security::EntropyMonitor entropy{};
    std::array<std::uint8_t, 64U> seed{};
    const std::uint64_t nowUs = m_storageClock.RtcAdapter().ReadMonotonicRtcUs();
    for (std::size_t i = 0U; i < seed.size(); ++i)
        seed[i] = static_cast<std::uint8_t>(((nowUs + i * 37ULL) ^ (i * 0x5DU)) & 0xFFU);
    (void)entropy.FeedEntropy(seed);
    if (m_keymaster.ProvisionPins(unlockPin, "0000", effectivePanic, entropy).is_ok())
        (void)m_keymaster.PersistToFlash(kKeymasterPath);
}

void TDeckOsServices::ExecutePanicWipe() noexcept
{
    (void)m_keymaster.ExecutePanicStorageWipe();
    (void)m_storageClock.Vfs().Unlink(kKeymasterPath, VfsStorageFileAdapter::SystemCaller());
}

void TDeckOsServices::HookShowBanner(void* ctx, std::string_view text, ncs::AlertPriority,
                                     std::uint64_t id, std::uint64_t nowMs) noexcept
{
    if (ctx != nullptr)
        static_cast<TDeckOsServices*>(ctx)->m_compositor.ShowBanner(text, id, nowMs);
}
void TDeckOsServices::HookUpdateUnread(void* ctx, std::uint16_t total, bool hasPriority) noexcept
{
    if (ctx != nullptr)
        static_cast<TDeckOsServices*>(ctx)->m_compositor.SetUnreadBadgeCount(total, hasPriority);
}

void TDeckOsServices::HookPlayCue(void* ctx, ncs::AlertPriority priority) noexcept
{
    auto* self = static_cast<TDeckOsServices*>(ctx);
    if (!self || priority == ncs::AlertPriority::SilentBadge ||
        self->m_services.AudioOut().is_amplifier_muted())
        return;
    std::array<std::int16_t, 32U> chime{};
    for (std::size_t i = 0U; i < chime.size(); ++i)
        chime[i] = static_cast<std::int16_t>((i & 1U) ? 1800 : -1800);
    (void)self->m_services.AudioOut().write_samples(chime);
}

fnd::Status TDeckOsServices::HookDaemonStart(void* ctx, DaemonId id, std::uint64_t) noexcept
{
    return HookDaemonPoll(ctx, id, 0ULL) ? fnd::Status::ok() : fnd::StatusCode::DeviceOffline;
}

fnd::Status TDeckOsServices::HookDaemonStop(void*, DaemonId) noexcept
{
    return fnd::Status::ok();
}

bool TDeckOsServices::HookDaemonPoll(void* ctx, DaemonId id, std::uint64_t) noexcept
{
    auto* self = static_cast<TDeckOsServices*>(ctx);
    if (self == nullptr)
        return false;
    switch (id)
    {
    case DaemonId::Init:
        return self->m_services.Supervisor().Counters().totalUnits <= 64U;
    case DaemonId::StorageMount:
        return self->m_storageClock.IsFlashMounted();
    case DaemonId::SettingsBroker:
        return self->m_storageClock.Settings().Store().Count() < 1024U;
    case DaemonId::PowerProfile:
        return self->m_kernel.QueryStatus().booted;
    case DaemonId::NotificationCenter:
        return self->m_notifyHub.Router().TotalUnreadCount() <= 9999U;
    case DaemonId::PackageRegistry:
        return self->m_services.PackageRegistry().Count() <= 256U;
    case DaemonId::InputMethod:
    case DaemonId::AudioMixer:
    case DaemonId::Navigation:
        return true;
    case DaemonId::MeshRadio:
        return self->m_services.Mesh().CurrentRfParams().centerFreqHz > 0U;
    case DaemonId::NetworkManager:
        return self->m_wifiLink != nullptr ||
               !self->m_bridgeSync.Netif().Config().netmask.is_unspecified();
    case DaemonId::CompanionSync:
        return !self->m_bridgeSync.EndpointText().empty();
    case DaemonId::SecurityVault:
        return self->m_keymaster.Mode() != svs::KeymasterMode::PanicWiped;
    case DaemonId::DisplayCompositor:
        return self->m_compositor.Snapshot().frameSequence < UINT64_MAX;
    }
    return false;
}

TDeckOsServices*
PlacementCreateOsServicesInPsram(TDeckKernelRuntime& kernel, TDeckStorageClock& storageClock,
                                 TDeckLiveServices& services, TDeckRadioAudioPump& radioAudio,
                                 TDeckBridgeSyncPump& bridgeSync, TDeckDaemonExecutor& daemonExec,
                                 std::uint64_t nowMs) noexcept
{
    static_assert(sizeof(TDeckOsServices) <= kOsServicesArenaBytes);
    auto arena = kernel.PsramPool().AllocateProcessArena(kOsServicesOwnerPid, kOsServicesArenaBytes,
                                                         0ULL, true);
    if (!arena.has_value() || arena.value() == nullptr)
        return nullptr;
    auto* raw = static_cast<std::uint8_t*>(arena.value()->Allocate(sizeof(TDeckOsServices), 16U));
    if (raw == nullptr)
    {
        (void)kernel.PsramPool().ReleaseProcessArena(kOsServicesOwnerPid, false);
        return nullptr;
    }
    auto* obj = new (raw)
        TDeckOsServices(kernel, storageClock, services, radioAudio, bridgeSync, daemonExec);
    (void)obj->Initialize(nowMs);
    return obj;
}

} // namespace gbx::system_image
