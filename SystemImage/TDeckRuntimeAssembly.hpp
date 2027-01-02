/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration | Module: gbx_tdeck_os
 *
 * The shell and bridge scratch space share the PID 1 arena. Core 0 decodes audio
 * while Core 1 services the SX1262 even when the ES7210 is unavailable.
 */
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>

#include "TDeckBridgeEndpoint.hpp"
#include "TDeckDaemonExecutor.hpp"
#include "TDeckKernelRuntime.hpp"
#include "TDeckLiveServices.hpp"
#include "TDeckOsServices.hpp"
#include "TDeckPsramWorkspace.hpp"
#include "TDeckRadioAudioPump.hpp"
#include "TDeckShellBridge.hpp"
#include "TDeckStorageClock.hpp"
#include "TDeckWifiLinkPump.hpp"
#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Kernel/Abi/Core/Status.h"

namespace gbx::system_image
{
[[nodiscard]] constexpr std::size_t AlignPsram32(std::size_t v) noexcept
{
    return (v + 31U) & ~static_cast<std::size_t>(31U);
}

struct Wave5PsramLayout
{
    static constexpr std::size_t kBridgeScratchOffset = 48U * 1024U;
    static constexpr std::size_t kLoaderTailOffset = SystemPsramWorkspace::kLoaderTailOffset;
    static constexpr GbxProcessId kShellBridgeOwnerPid = 1U;
    static constexpr std::size_t kShellBridgeArenaBytes = 192U * 1024U;
    static constexpr std::size_t kKernelIpcBytes =
        AlignPsram32(sizeof(kernel::messaging::PubSubBroker)) +
        AlignPsram32(sizeof(kernel::messaging::RpcChannelBroker));
    static constexpr std::size_t kBridgeSyncOffset = kKernelIpcBytes;
    static constexpr std::size_t kBridgeSyncEnd =
        kBridgeSyncOffset + AlignPsram32(sizeof(TDeckBridgeSyncPump));
    static constexpr std::size_t kRadioAudioOffset = 0U;
    static constexpr std::size_t kDaemonExecOffset =
        kRadioAudioOffset + AlignPsram32(sizeof(TDeckRadioAudioPump));
    static constexpr std::size_t kWifiLinkOffset =
        kDaemonExecOffset + AlignPsram32(sizeof(TDeckDaemonExecutor));
    static constexpr std::size_t kMapTileUsedEnd =
        kWifiLinkOffset + AlignPsram32(sizeof(TDeckWifiLinkPump));
};
static_assert(TDeckRadioAudioPump::kMixedScratchOffset +
                      (TDeckRadioAudioPump::kPcmChunkSamples * sizeof(std::int16_t)) <=
                  Wave5PsramLayout::kBridgeScratchOffset,
              "BridgeSync scratch overlaps RadioAudio");
static_assert(Wave5PsramLayout::kBridgeScratchOffset + 16384U <=
                  SystemPsramWorkspace::kAudioStreamBytes,
              "BridgeSync scratch overflows audioStreamScratch");
static_assert(128U * 1024U + TDeckBridgeSyncPump::kMinPsramScratchBytes <=
              Wave5PsramLayout::kShellBridgeArenaBytes);
static_assert(Wave5PsramLayout::kBridgeSyncEnd <= SystemPsramWorkspace::kReservedMarginBytes,
              "BridgeSync exceeds reservedMargin");
static_assert(Wave5PsramLayout::kMapTileUsedEnd <= SystemPsramWorkspace::kMapTileCacheBytes,
              "Wave5+6 objects exceed mapTileCache");
static_assert(Wave5PsramLayout::kLoaderTailOffset < SystemPsramWorkspace::kLoaderSnapshotBytes,
              "Loader tail offset exceeds loaderSnapshotScratch");

struct RuntimeAssemblyReport
{
    bool osServicesOk{}, psramLayoutOk{}, bridgeSyncOk{}, daemonExecReady{}, shellBridgeOk{},
        all18Bound{};
    std::size_t reservedMarginUsedBytes{}, mapTileCacheUsedBytes{}, shellBridgeBytes{};
};

class TDeckRuntimeAssembly
{
public:
    TDeckRuntimeAssembly() noexcept = default;
    ~TDeckRuntimeAssembly() noexcept { Destroy(); }
    TDeckRuntimeAssembly(const TDeckRuntimeAssembly&) = delete;
    TDeckRuntimeAssembly& operator=(const TDeckRuntimeAssembly&) = delete;
    [[nodiscard]] RuntimeAssemblyReport
    Initialize(TDeckKernelRuntime& kernel, TDeckStorageClock& storageClock,
               TDeckLiveServices& services, SystemPsramWorkspace& psram,
               apps::desktop_shell::DesktopShellLiveContext& liveCtx,
               bootloader::BootMetadataStore* bootStore = nullptr) noexcept
    {
        Destroy();
        RuntimeAssemblyReport rep{};
        m_services = &services;
        m_storageClock = &storageClock;
        auto* margin = psram.reservedMargin.data();
        auto* tiles = psram.mapTileCache.data();

        m_radioAudio = new (tiles + Wave5PsramLayout::kRadioAudioOffset)
            TDeckRadioAudioPump(storageClock, services, psram, m_audioIn, m_i2sRxDmaArena);
        m_bridgeSync =
            new (margin + Wave5PsramLayout::kBridgeSyncOffset) TDeckBridgeSyncPump(services);
        auto loaderTail =
            std::span{psram.loaderSnapshotScratch}.subspan(Wave5PsramLayout::kLoaderTailOffset);
        m_daemonExec = new (tiles + Wave5PsramLayout::kDaemonExecOffset)
            TDeckDaemonExecutor(kernel, storageClock, services, loaderTail);
        m_daemonExec->BindProductionServices();
        m_daemonExec->SetAppCapabilityCeiling(GBX_CAP_VFS_READ);
        services.SetDaemonIpcCallbacks(m_daemonExec->MakeSupervisorCallbacks());
        rep.daemonExecReady = m_daemonExec->HasSyscallBackend();
        rep.psramLayoutOk = AllocateShellBridge(kernel, storageClock, services, psram);
        if (rep.psramLayoutOk)
        {
            m_osServices = PlacementCreateOsServicesInPsram(
                kernel, storageClock, services, *m_radioAudio, *m_bridgeSync, *m_daemonExec, 0ULL);
            rep.osServicesOk = m_osServices && m_osServices->IsReady();
        }
        m_wifiLinkSlot = tiles + Wave5PsramLayout::kWifiLinkOffset;
        EnsureWifiLinkAttached(0ULL);
        rep.bridgeSyncOk =
            rep.psramLayoutOk && bridge::RestoreEndpoint(*m_bridgeSync, storageClock, liveCtx);
        rep.reservedMarginUsedBytes = Wave5PsramLayout::kBridgeSyncEnd;
        rep.mapTileCacheUsedBytes = Wave5PsramLayout::kMapTileUsedEnd;
        rep.shellBridgeBytes = TDeckShellBridge::RequiredPsramBytes();
        rep.shellBridgeOk = (m_shellBridge != nullptr) && m_shellBridge->IsReady();
        if (rep.shellBridgeOk)
        {
            m_shellBridge->BindRuntime(m_daemonExec, m_wifiLink);
            m_shellBridge->BindPool(kernel.PsramPool());
            m_bridgeSync->BindAuth(&liveCtx.telegramAuth);
            m_shellBridge->PopulateContext(liveCtx);
            rep.all18Bound = AreAll18BindingsNonNull(liveCtx);
        }
        m_liveCtx = &liveCtx;
        m_bootStore = bootStore;
        liveCtx.telemetry = {};
        liveCtx.telemetry.abiMajor = GBX_ABI_VERSION_MAJOR;
        liveCtx.telemetry.abiMinor = GBX_ABI_VERSION_MINOR;
        m_nextTelemetryMs = m_nextRtcMs = m_cachedEpoch = 0;
        RefreshTelemetry(0);
        return rep;
    }
    [[nodiscard]] bool StartRadioCore1(TDeckKernelRuntime& kernel) noexcept
    {
        if (m_radioAudio == nullptr || m_services == nullptr || !kernel.DualCore().IsCore1Running())
        {
            return false;
        }
        const auto status = m_radioAudio->Initialize();
        // A missing ES7210 also reports DeviceOffline. Keep a healthy SX1262 on Core 1.
        if (!m_radioAudio->RadioReady() ||
            (!status.is_ok() && status.code() != foundation::StatusCode::DeviceOffline))
            return false;
        if (m_shellBridge)
        {
            m_shellBridge->StartRadio();
        }
        m_services->SetExternalMeshPump(true);
        m_kernel = &kernel;
        m_core1Ready.store(true, std::memory_order_release);
        kernel.SetCore1WorkCallback(&TDeckRuntimeAssembly::Core1WorkCallback, this);
        return status.is_ok();
    }
    void TickCore0(std::uint64_t nowMs, bool telemetryDue = true) noexcept;
    void PumpAudio(std::uint64_t nowMs) noexcept
    {
        if (m_radioAudio)
        {
            m_radioAudio->PumpAudio(nowMs);
        }
    }
    [[nodiscard]] static bool
    AreAll18BindingsNonNull(const apps::desktop_shell::DesktopShellLiveContext& c) noexcept
    {
        return (c.files != nullptr) && (c.books != nullptr) && (c.pim != nullptr) &&
               (c.vault != nullptr) && (c.emulators != nullptr) && (c.arcadeSaves != nullptr) &&
               (c.dungeonSaves != nullptr) && (c.shell != nullptr) && (c.terminal != nullptr) &&
               (c.launcher != nullptr) && (c.profiles != nullptr) && (c.telegram != nullptr) &&
               (c.mail != nullptr) && (c.mesh != nullptr) && (c.rss != nullptr) &&
               (c.ai != nullptr) && (c.maps != nullptr) && (c.media != nullptr);
    }
    void Destroy() noexcept
    {
        m_core1Ready.store(false, std::memory_order_release);
        if (m_kernel != nullptr)
        {
            m_kernel->SetCore1WorkCallback(nullptr, nullptr);
            m_kernel = nullptr;
        }
        while (m_radioBusy.test_and_set(std::memory_order_acquire))
        {
            foundation::PlatformSyncHooks::cpu_pause();
        }
        m_radioBusy.clear(std::memory_order_release);
        if (m_liveCtx && m_liveCtx->hostCtx == m_shellBridge)
        {
            *m_liveCtx = {};
        }
        DestroyPtr(m_shellBridge);
        if (m_osServices)
        {
            DestroyPtr(m_osServices);
            (void)m_psramPool->ReleaseProcessArena(kOsServicesOwnerPid, true);
        }
        if (m_psramPool != nullptr)
        {
            (void)m_psramPool->ReleaseProcessArena(Wave5PsramLayout::kShellBridgeOwnerPid, false);
            m_psramPool = nullptr;
        }
        DestroyPtr(m_wifiLink);
        m_wifiLinkSlot = nullptr;
        if (m_services != nullptr)
        {
            m_services->SetExternalWifiPump(false);
            m_services->SetExternalMeshPump(false);
            m_services->SetDaemonIpcCallbacks({});
        }
        DestroyPtr(m_daemonExec);
        DestroyPtr(m_bridgeSync);
        DestroyPtr(m_radioAudio);
        m_services = nullptr;
        m_storageClock = nullptr;
        m_liveCtx = nullptr;
        m_bootStore = nullptr;
    }
    [[nodiscard]] TDeckRadioAudioPump* RadioAudio() noexcept { return m_radioAudio; }
    [[nodiscard]] TDeckBridgeSyncPump* BridgeSync() noexcept { return m_bridgeSync; }
    [[nodiscard]] TDeckWifiLinkPump* WifiLink() noexcept { return m_wifiLink; }
    [[nodiscard]] TDeckDaemonExecutor* DaemonExecutor() noexcept { return m_daemonExec; }
    TDeckOsServices* OsServices() noexcept { return m_osServices; }
    [[nodiscard]] TDeckShellBridge* ShellBridge() noexcept { return m_shellBridge; }
    [[nodiscard]] std::uint32_t Core1RadioTicks() const noexcept
    {
        return m_core1RadioTicks.load(std::memory_order_relaxed);
    }

private:
    void RefreshTelemetry(std::uint64_t nowMs) noexcept;
    void ReadStorageTelemetry(apps::desktop_shell::LiveTelemetry& sample) noexcept;
    bootloader::BootMetadataStore* m_bootStore{};
    std::uint64_t m_nextTelemetryMs{}, m_nextRtcMs{}, m_cachedEpoch{};

    template <typename T> static void DestroyPtr(T*& ptr) noexcept
    {
        if (ptr != nullptr)
        {
            ptr->~T();
            ptr = nullptr;
        }
    }
    void EnsureWifiLinkAttached(std::uint64_t nowMs) noexcept
    {
        if (!m_services || !m_bridgeSync || !m_storageClock)
        {
            return;
        }
        if (m_wifiLink == nullptr)
        {
            if (!m_wifiLinkSlot || !m_services->WifiBlobBridge())
            {
                return;
            }
            m_wifiLink = new (m_wifiLinkSlot)
                TDeckWifiLinkPump(*m_services->WifiBlobBridge(), *m_bridgeSync);
            if (m_osServices)
                m_osServices->AttachWifiLink(m_wifiLink);
            m_services->SetExternalWifiPump(true);
            (void)m_wifiLink->LoadFromSettings(m_storageClock->Settings());
            if (m_shellBridge)
            {
                m_shellBridge->BindRuntime(m_daemonExec, m_wifiLink);
            }
        }
        m_wifiLink->StartIfDue(nowMs);
    }
    [[nodiscard]] bool AllocateShellBridge(TDeckKernelRuntime& kernel,
                                           TDeckStorageClock& storageClock,
                                           TDeckLiveServices& services,
                                           SystemPsramWorkspace& psram) noexcept
    {
        constexpr auto owner = Wave5PsramLayout::kShellBridgeOwnerPid;
        constexpr auto bytes = Wave5PsramLayout::kShellBridgeArenaBytes;
        constexpr auto scratch = TDeckBridgeSyncPump::kMinPsramScratchBytes;
        const auto shellBytes = TDeckShellBridge::RequiredPsramBytes();
        if (shellBytes > bytes - scratch)
            return false;
        auto& pool = kernel.PsramPool();
        auto arena = pool.AllocateProcessArena(owner, bytes, 0ULL, true);
        if (!arena || !*arena)
            return false;
        // A combined request rounds up to the entire arena in TLSF, leaving no header space.
        auto* buffer = static_cast<std::uint8_t*>((*arena)->Allocate(scratch, 16U));
        if (!buffer)
        {
            (void)pool.ReleaseProcessArena(owner, false);
            return false;
        }
        auto* raw = static_cast<std::uint8_t*>((*arena)->Allocate(shellBytes, 16U));
        if (!raw || !m_bridgeSync->BindPsramScratch({buffer, scratch}).is_ok())
        {
            (void)pool.ReleaseProcessArena(owner, false);
            return false;
        }
        m_psramPool = &pool;
        m_shellBridge = TDeckShellBridge::PlacementCreateInPsram(
            std::span<std::uint8_t>(raw, shellBytes), storageClock, services, *m_radioAudio,
            *m_bridgeSync, psram);
        return m_shellBridge != nullptr;
    }

    static void Core1WorkCallback(std::uint64_t nowMs, void* ctx) noexcept
    {
        auto* self = static_cast<TDeckRuntimeAssembly*>(ctx);
        if (self == nullptr || !self->m_core1Ready.load(std::memory_order_acquire) ||
            self->m_radioAudio == nullptr)
        {
            return;
        }
        if (!self->m_radioBusy.test_and_set(std::memory_order_acquire))
        {
            self->m_radioAudio->PumpRadio(nowMs);
            self->m_core1RadioTicks.fetch_add(1U, std::memory_order_relaxed);
            self->m_radioBusy.clear(std::memory_order_release);
        }
    }

    alignas(16)
        std::array<std::uint8_t,
                   hardware::realizations::Esp32S3I2sConfig::kTotalDmaArenaBytes> m_i2sRxDmaArena{};
    hardware::realizations::Esp32S3I2sAudioInput m_audioIn{};

    TDeckKernelRuntime* m_kernel{nullptr};
    TDeckLiveServices* m_services{nullptr};
    TDeckStorageClock* m_storageClock{nullptr};
    kernel::memory::PsramPoolManager* m_psramPool{nullptr};
    apps::desktop_shell::DesktopShellLiveContext* m_liveCtx{nullptr};
    TDeckRadioAudioPump* m_radioAudio{nullptr};
    TDeckBridgeSyncPump* m_bridgeSync{nullptr};
    TDeckWifiLinkPump* m_wifiLink{nullptr};
    std::uint8_t* m_wifiLinkSlot{nullptr};
    TDeckOsServices* m_osServices{};
    TDeckDaemonExecutor* m_daemonExec{nullptr};
    TDeckShellBridge* m_shellBridge{nullptr};
    std::atomic<bool> m_core1Ready{false};
    std::atomic<std::uint32_t> m_core1RadioTicks{0U};
    std::atomic_flag m_radioBusy = ATOMIC_FLAG_INIT;
};

} // namespace gbx::system_image
