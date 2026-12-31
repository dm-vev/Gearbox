/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckRuntimeAssembly.hpp
 *
 * Disjoint PSRAM placement (zero DRAM overlap): reservedMargin (Brokers + BridgeSync),
 * mapTileCache (RadioAudio + DaemonExec + WifiLink), PID 1 arena (ShellBridge + 18).
 * Core 0 (32 KiB) runs audio decode; Core 1 (8 KiB) runs SX1262 LoRa + WDT.
 */

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>

#include "TDeckBridgeSyncPump.hpp"
#include "TDeckDaemonExecutor.hpp"
#include "TDeckKernelRuntime.hpp"
#include "TDeckLiveServices.hpp"
#include "TDeckOsServices.hpp"
#include "TDeckPsramWorkspace.hpp"
#include "TDeckRadioAudioPump.hpp"
#include "TDeckShellBridge.hpp"
#include "TDeckStorageClock.hpp"
#include "TDeckWifiLinkPump.hpp"

namespace gbx::system_image
{

/// @brief Aligns a byte offset upward to 32-byte cache line boundaries.
[[nodiscard]] constexpr std::size_t AlignPsram32(std::size_t v) noexcept
{
    return (v + 31U) & ~static_cast<std::size_t>(31U);
}

/// @brief Byte layout constants for disjoint PSRAM placement of Wave 5 modules.
struct Wave5PsramLayout
{
    static constexpr std::size_t kBridgeScratchOffset = 48U * 1024U;
    static constexpr std::size_t kLoaderTailOffset = 128U * 1024U;
    static constexpr GbxProcessId kShellBridgeOwnerPid = 1U;
    static constexpr std::size_t kShellBridgeArenaBytes = 128U * 1024U;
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
              Wave5PsramLayout::kBridgeScratchOffset);
static_assert(Wave5PsramLayout::kBridgeScratchOffset + TDeckBridgeSyncPump::kMinPsramScratchBytes <=
              SystemPsramWorkspace::kAudioStreamBytes);
static_assert(Wave5PsramLayout::kBridgeSyncEnd <= SystemPsramWorkspace::kReservedMarginBytes);
static_assert(Wave5PsramLayout::kMapTileUsedEnd <= SystemPsramWorkspace::kMapTileCacheBytes);
static_assert(Wave5PsramLayout::kLoaderTailOffset < SystemPsramWorkspace::kLoaderSnapshotBytes);

/// @brief Health summary produced by `TDeckRuntimeAssembly::Initialize()`.
struct RuntimeAssemblyReport
{
    bool psramLayoutOk{false};
    bool bridgeSyncOk{false};
    bool daemonExecReady{false};
    bool osServicesOk{false};
    bool shellBridgeOk{false};
    bool all18Bound{false};
    std::size_t reservedMarginUsedBytes{0U};
    std::size_t mapTileCacheUsedBytes{0U};
    std::size_t shellBridgeBytes{0U};
};

/// @brief Wires all Wave 5 live modules cleanly into `SystemPsramWorkspace`.
class TDeckRuntimeAssembly
{
public:
    TDeckRuntimeAssembly() noexcept = default;
    ~TDeckRuntimeAssembly() noexcept { Destroy(); }
    TDeckRuntimeAssembly(const TDeckRuntimeAssembly&) = delete;
    TDeckRuntimeAssembly& operator=(const TDeckRuntimeAssembly&) = delete;

    /// @brief Placement-creates RadioAudio, BridgeSync, DaemonExecutor, and ShellBridge.
    /// @note Call BEFORE `services.StartAll()` so `TDeckDaemonExecutor` backs all 14 daemons.
    [[nodiscard]] RuntimeAssemblyReport
    Initialize(TDeckKernelRuntime& kernel, TDeckStorageClock& storageClock,
               TDeckLiveServices& services, SystemPsramWorkspace& psram,
               apps::desktop_shell::DesktopShellLiveContext& liveCtx) noexcept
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
        const auto loaderTail = std::span<std::uint8_t>(
            psram.loaderSnapshotScratch.data() + Wave5PsramLayout::kLoaderTailOffset,
            SystemPsramWorkspace::kLoaderSnapshotBytes - Wave5PsramLayout::kLoaderTailOffset);
        m_daemonExec = new (tiles + Wave5PsramLayout::kDaemonExecOffset)
            TDeckDaemonExecutor(kernel, storageClock, services, loaderTail);
        services.SetDaemonIpcCallbacks(m_daemonExec->MakeSupervisorCallbacks());
        rep.daemonExecReady = true;
        m_osServices = PlacementCreateOsServicesInPsram(
            kernel, storageClock, services, *m_radioAudio, *m_bridgeSync, *m_daemonExec, 0ULL);
        rep.osServicesOk = (m_osServices != nullptr) && m_osServices->IsReady();
        const auto bridgeScratch = std::span<std::uint8_t>(
            psram.audioStreamScratch.data() + Wave5PsramLayout::kBridgeScratchOffset,
            TDeckBridgeSyncPump::kMinPsramScratchBytes);
        rep.bridgeSyncOk = m_bridgeSync->BindPsramScratch(bridgeScratch).is_ok() &&
                           m_bridgeSync->Initialize().is_ok();
        m_wifiLinkSlot = tiles + Wave5PsramLayout::kWifiLinkOffset;
        EnsureWifiLinkAttached(0ULL);
        if (rep.bridgeSyncOk)
            LoadBridgeEndpointFromSettings(storageClock.Settings().Store(), liveCtx);
        rep.reservedMarginUsedBytes = Wave5PsramLayout::kBridgeSyncEnd;
        rep.mapTileCacheUsedBytes = Wave5PsramLayout::kMapTileUsedEnd;
        rep.shellBridgeBytes = TDeckShellBridge::RequiredPsramBytes();
        rep.psramLayoutOk = AllocateShellBridge(kernel, storageClock, services, psram);
        rep.shellBridgeOk = (m_shellBridge != nullptr) && m_shellBridge->IsReady();
        if (rep.shellBridgeOk)
        {
            m_shellBridge->SetWifiLink(m_wifiLink);
            m_shellBridge->SetDaemonExecutor(m_daemonExec);
            m_shellBridge->PopulateContext(liveCtx);
            rep.all18Bound = AreAll18BindingsNonNull(liveCtx);
        }
        m_liveCtx = &liveCtx;
        return rep;
    }

    /// @brief Initializes SX1262 LoRa + I2S1 RX and attaches Core 1 radio worker callback.
    /// @note Must run AFTER `services.StartAll()` and `storageClock.MountAll()`.
    [[nodiscard]] bool StartRadioCore1(TDeckKernelRuntime& kernel) noexcept
    {
        if (m_radioAudio == nullptr || m_services == nullptr)
        {
            return false;
        }
        const bool ok = m_radioAudio->Initialize().is_ok();
        m_services->SetExternalMeshPump(true);
        m_kernel = &kernel;
        m_core1Ready.store(true, std::memory_order_release);
        kernel.SetCore1WorkCallback(&TDeckRuntimeAssembly::Core1WorkCallback, this);
        return ok;
    }

    /// @brief Core 0 tick: audio decode/mix/record (32 KiB stack!), bridge sync, daemons, UI.
    void TickCore0(std::uint64_t nowMs) noexcept
    {
        if (m_radioAudio != nullptr)
        {
            m_radioAudio->PumpAudio(nowMs);
        }
        if (m_daemonExec != nullptr)
        {
            m_daemonExec->TickHeartbeats(nowMs);
        }
        if (m_bridgeSync != nullptr && m_storageClock != nullptr)
        {
            const auto utc = m_storageClock->NowUtc();
            const std::uint64_t epochSec =
                static_cast<std::uint64_t>(utc.unix_seconds > 0LL ? utc.unix_seconds : 0LL);
            const bool synced =
                (m_storageClock->Clock().SyncSource() != api::system::TimeSyncSource::Unsynced);
            EnsureWifiLinkAttached(nowMs);
            if (m_wifiLink != nullptr)
            {
                m_wifiLink->Tick(nowMs, epochSec, synced);
            }
            m_bridgeSync->Tick(nowMs, epochSec, synced);
        }
        if (m_osServices != nullptr)
            m_osServices->TickCore0(nowMs);
        if (m_shellBridge != nullptr && m_liveCtx != nullptr)
            m_shellBridge->RefreshLiveStatus(*m_liveCtx, nowMs);
    }

    /// @brief Returns true if every one of the 18 live app bindings is populated.
    [[nodiscard]] static bool
    AreAll18BindingsNonNull(const apps::desktop_shell::DesktopShellLiveContext& c) noexcept
    {
        return c.files && c.books && c.pim && c.vault && c.emulators && c.arcadeSaves &&
               c.dungeonSaves && c.shell && c.terminal && c.launcher && c.profiles && c.telegram &&
               c.mail && c.mesh && c.rss && c.ai && c.maps && c.media;
    }

    void Destroy() noexcept
    {
        m_core1Ready.store(false, std::memory_order_release);
        if (m_kernel)
            m_kernel->SetCore1WorkCallback(nullptr, nullptr), m_kernel = nullptr;
        while (m_radioBusy.test_and_set(std::memory_order_acquire))
            foundation::PlatformSyncHooks::cpu_pause();
        m_radioBusy.clear(std::memory_order_release);
        DestroyPtr(m_shellBridge), DestroyPtr(m_osServices);
        if (m_psramPool)
            (void)m_psramPool->ReleaseProcessArena(kOsServicesOwnerPid, false),
                (void)m_psramPool->ReleaseProcessArena(Wave5PsramLayout::kShellBridgeOwnerPid, false),
                m_psramPool = nullptr;
        DestroyPtr(m_wifiLink), m_wifiLinkSlot = nullptr;
        if (m_services)
            m_services->SetExternalWifiPump(false);
        DestroyPtr(m_daemonExec), DestroyPtr(m_bridgeSync), DestroyPtr(m_radioAudio);
        m_services = nullptr, m_storageClock = nullptr, m_liveCtx = nullptr;
    }

    [[nodiscard]] TDeckRadioAudioPump* RadioAudio() noexcept { return m_radioAudio; }
    [[nodiscard]] TDeckBridgeSyncPump* BridgeSync() noexcept { return m_bridgeSync; }
    [[nodiscard]] TDeckWifiLinkPump* WifiLink() noexcept { return m_wifiLink; }
    [[nodiscard]] TDeckDaemonExecutor* DaemonExecutor() noexcept { return m_daemonExec; }
    [[nodiscard]] TDeckOsServices* OsServices() noexcept { return m_osServices; }
    [[nodiscard]] TDeckShellBridge* ShellBridge() noexcept { return m_shellBridge; }
    [[nodiscard]] std::uint32_t Core1RadioTicks() const noexcept
    {
        return m_core1RadioTicks.load(std::memory_order_relaxed);
    }

private:
    template <typename T> static void DestroyPtr(T*& ptr) noexcept
    {
        if (ptr != nullptr)
        {
            ptr->~T();
            ptr = nullptr;
        }
    }

    void LoadBridgeEndpointFromSettings(
        const environment::settings_broker_service::SettingsStore& store,
        const apps::desktop_shell::DesktopShellLiveContext& liveCtx) noexcept
    {
        using S = environment::settings_broker_service::SettingsScope;
        const auto h = store.Get(S::System, "bridge.host"), t = store.Get(S::System, "bridge.token");
        const auto host = (h && !h->empty()) ? *h
                                             : (!liveCtx.bridgeStatus.endpoint.empty()
                                                    ? liveCtx.bridgeStatus.endpoint.view()
                                                    : TDeckBridgeSyncPump::kDefaultHostPort);
        const auto tok = t.has_value() ? t.value() : std::string_view{};
        if (!tok.empty() || host != TDeckBridgeSyncPump::kDefaultHostPort)
            (void)m_bridgeSync->ConfigureEndpoint(host, tok);
    }
    void EnsureWifiLinkAttached(std::uint64_t nowMs) noexcept
    {
        if (m_services == nullptr || m_bridgeSync == nullptr || m_storageClock == nullptr)
        {
            return;
        }
        if (m_wifiLink == nullptr)
        {
            if (m_wifiLinkSlot == nullptr || m_services->WifiBlobBridge() == nullptr)
            {
                return;
            }
            m_wifiLink = new (m_wifiLinkSlot)
                TDeckWifiLinkPump(*m_services->WifiBlobBridge(), *m_bridgeSync);
            m_services->SetExternalWifiPump(true);
            if (m_shellBridge != nullptr)
                m_shellBridge->SetWifiLink(m_wifiLink);
            if (m_osServices != nullptr)
                m_osServices->AttachWifiLink(m_wifiLink);
        }
        if (m_wifiLink->Phase() == WifiLinkPhase::Idle &&
            m_wifiLink->LoadFromSettings(m_storageClock->Settings().Store()))
        {
            static_cast<void>(m_wifiLink->Start(nowMs));
        }
    }
    /// @brief Places `TDeckShellBridge` in a pinned 128 KiB PSRAM arena (PID 1).
    [[nodiscard]] bool AllocateShellBridge(TDeckKernelRuntime& kernel,
                                           TDeckStorageClock& storageClock,
                                           TDeckLiveServices& services,
                                           SystemPsramWorkspace& psram) noexcept
    {
        const std::size_t shellBytes = TDeckShellBridge::RequiredPsramBytes();
        m_psramPool = &kernel.PsramPool();
        auto arenaExp =
            m_psramPool->AllocateProcessArena(Wave5PsramLayout::kShellBridgeOwnerPid,
                                              Wave5PsramLayout::kShellBridgeArenaBytes, 0ULL, true);
        if (!arenaExp.has_value() || arenaExp.value() == nullptr)
        {
            return false;
        }
        auto* raw = static_cast<std::uint8_t*>(arenaExp.value()->Allocate(shellBytes, 16U));
        if (raw == nullptr)
        {
            return false;
        }
        m_shellBridge = TDeckShellBridge::PlacementCreateInPsram(
            std::span<std::uint8_t>(raw, shellBytes), storageClock, services, *m_radioAudio,
            *m_bridgeSync, psram);
        return m_shellBridge != nullptr;
    }
    /// @brief Stack-light Core 1 callback (NO MP3 decode — 8 KiB Core 1 stack!).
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
    // Internal-DRAM I2S1 RX driver & DMA ping-pong arena (NEVER placed in external PSRAM).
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
    TDeckDaemonExecutor* m_daemonExec{nullptr};
    TDeckOsServices* m_osServices{nullptr};
    TDeckShellBridge* m_shellBridge{nullptr};
    std::atomic<bool> m_core1Ready{false};
    std::atomic<std::uint32_t> m_core1RadioTicks{0U};
    std::atomic_flag m_radioBusy = ATOMIC_FLAG_INIT;
};
} // namespace gbx::system_image
