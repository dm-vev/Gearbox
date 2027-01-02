/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckOsServices.hpp
 *
 * PSRAM-placed OS subsystem bundle wiring the previously disconnected layers:
 *   - `LilygoTDeckPlusDevice` + populated `HardwareInventory`
 *   - `LiveCompositorRuntime` (`Environment/DisplayCompositor`)
 *   - `LiveNotificationHub` (`Environment/NotificationCenterService`)
 *   - `KeymasterStore` (`Environment/SecurityVaultService`)
 *   - `TDeckKernelIpcBridge` (`DualCoreScheduler`, `PubSubBroker`, `RpcChannelBroker`)
 *   - `TDeckSyscallDispatcher` (real `World1SyscallBackend` + Xtensa trampoline)
 *   - `TDeckNetToolClient` (real `ping`/`dns`/`http`/`wifi` for `NetShellPort`)
 *   - Real `InImageServiceHooks` backing all 14 daemons in `TDeckDaemonExecutor`
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "TDeckBridgeSyncPump.hpp"
#include "TDeckDaemonExecutor.hpp"
#include "TDeckKernelIpcBridge.hpp"
#include "TDeckKernelRuntime.hpp"
#include "TDeckLiveServices.hpp"
#include "TDeckNetToolClient.hpp"
#include "TDeckRadioAudioPump.hpp"
#include "TDeckStorageClock.hpp"
#include "TDeckSyscallDispatcher.hpp"
#include "TDeckWifiLinkPump.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellLiveContext.hpp"
#include "gbx/Devices/LilygoTDeckPlus/LilygoTDeckPlusDevice.hpp"
#include "gbx/Environment/DisplayCompositor/LiveCompositorRuntime.hpp"
#include "gbx/Environment/NotificationCenterService/LiveNotificationHub.hpp"
#include "gbx/Environment/SecurityVaultService/KeymasterStore.hpp"
#include "gbx/Foundation/Status.hpp"

#if defined(__XTENSA__)
extern "C"
{
    extern std::uint32_t _data_start;
    extern std::uint32_t _bss_end;
}
#endif

namespace gbx::system_image
{

/// @brief Compact PSRAM-resident owner of all real OS services, IPC, syscalls, and device tree.
class TDeckOsServices
{
public:
    static constexpr std::string_view kKeymasterPath{"/flash/sys/keymaster.ckpt"};

    TDeckOsServices(TDeckKernelRuntime& kernel, TDeckStorageClock& storageClock,
                    TDeckLiveServices& services, TDeckRadioAudioPump& radioAudio,
                    TDeckBridgeSyncPump& bridgeSync, TDeckDaemonExecutor& daemonExec) noexcept;
    ~TDeckOsServices() noexcept;
    TDeckOsServices(const TDeckOsServices&) = delete;
    TDeckOsServices& operator=(const TDeckOsServices&) = delete;

    [[nodiscard]] foundation::Status Initialize(std::uint64_t nowMs) noexcept;
    void AttachWifiLink(TDeckWifiLinkPump* wifiLink) noexcept;
    void TickCore0(std::uint64_t nowMs) noexcept;

    /// @brief Composites live OS notification banner over the rendered 320x240 RGB565 frame.
    void CompositeOverlay(std::span<std::uint16_t> framebufferPixels, std::uint64_t nowMs) noexcept;

    /// @brief Publishes a notification to `LiveNotificationHub` and kernel `os.notify` Pub/Sub.
    void PublishNotification(std::string_view appId, std::string_view title, std::string_view body,
                             environment::notification_center_service::AlertPriority priority,
                             std::uint64_t nowMs) noexcept;

    /// @brief Updates `KeymasterStore` PIN verifiers in `/flash/sys/keymaster.ckpt`.
    void SyncUnlockPin(std::string_view unlockPin, std::string_view panicPin) noexcept;

    /// @brief Executes persistent `KeymasterStore` panic wipe.
    void ExecutePanicWipe() noexcept;

    /// @brief Populates real PSRAM, `/flash`, `/sd`, and notification stats for UI views.
    void PopulateSystemStats(apps::desktop_shell::LiveSystemStats& out) const noexcept
    {
        const auto ps = m_kernel.PsramPool().Stats();
        out.psramTotalKb = static_cast<std::uint32_t>(ps.totalPages * 64U);
        out.psramFreeKb = static_cast<std::uint32_t>(ps.freePages * 64U);
#if defined(__XTENSA__)
        const std::uintptr_t usedBytes = reinterpret_cast<std::uintptr_t>(&::_bss_end) -
                                         reinterpret_cast<std::uintptr_t>(&::_data_start);
        out.sramUsedKb = static_cast<std::uint32_t>((usedBytes + 1023U) / 1024U);
        out.sramTotalKb = 256U;
#else
        out.sramTotalKb = 256U;
        out.sramUsedKb = static_cast<std::uint32_t>(
            (sizeof(TDeckKernelRuntime) + sizeof(TDeckLiveServices) + 1023U) / 1024U);
#endif
        out.flashMounted = m_storageClock.IsFlashMounted();
        out.sdMounted = m_storageClock.IsSdMounted();
        out.activeSlot = 0U;
        out.rollbackIndex = 0U;
        out.bootVerified = true;
        out.bootLocked = false;
        const auto caller = VfsStorageFileAdapter::SystemCaller();
        if (const auto st = m_storageClock.Vfs().StatFs("/flash", caller); st.has_value())
        {
            out.flashTotalKb = static_cast<std::uint32_t>(st->totalBytes / 1024ULL);
            out.flashFreeKb = static_cast<std::uint32_t>(st->freeBytes / 1024ULL);
        }
        if (const auto st = m_storageClock.Vfs().StatFs("/sd", caller); st.has_value())
        {
            out.sdTotalKb = static_cast<std::uint32_t>(st->totalBytes / 1024ULL);
            out.sdFreeKb = static_cast<std::uint32_t>(st->freeBytes / 1024ULL);
        }
        out.unreadNotifications = m_notifyHub.Router().TotalUnreadCount();
    }

    [[nodiscard]] devices::lilygo_tdeck_plus::LilygoTDeckPlusDevice& Device() noexcept
    {
        return m_device;
    }
    [[nodiscard]] environment::display_compositor::LiveCompositorRuntime& Compositor() noexcept
    {
        return m_compositor;
    }
    [[nodiscard]] environment::notification_center_service::LiveNotificationHub&
    Notifications() noexcept
    {
        return m_notifyHub;
    }
    [[nodiscard]] environment::security_vault_service::KeymasterStore& Keymaster() noexcept
    {
        return m_keymaster;
    }
    [[nodiscard]] TDeckKernelIpcBridge& IpcBridge() noexcept { return m_ipcBridge; }
    [[nodiscard]] TDeckSyscallDispatcher& Syscalls() noexcept { return m_syscalls; }
    [[nodiscard]] TDeckNetToolClient& NetTools() noexcept { return m_netTools; }
    [[nodiscard]] bool IsReady() const noexcept { return m_ready; }

    [[nodiscard]] static TDeckOsServices* Active() noexcept;

private:
    void PopulateHardwareInventory() noexcept;
    void BindKeymasterHooks() noexcept;

    static void HookShowBanner(void* ctx, std::string_view text,
                               environment::notification_center_service::AlertPriority priority,
                               std::uint64_t id, std::uint64_t nowMs) noexcept;
    static void HookUpdateUnread(void* ctx, std::uint16_t total, bool hasPriority) noexcept;
    static void
    HookPlayCue(void* ctx,
                environment::notification_center_service::AlertPriority priority) noexcept;
    [[nodiscard]] static foundation::Status HookDaemonStart(void* ctx, DaemonId id,
                                                            std::uint64_t nowMs) noexcept;
    [[nodiscard]] static foundation::Status HookDaemonStop(void* ctx, DaemonId id) noexcept;
    static bool HookDaemonPoll(void* ctx, DaemonId id, std::uint64_t nowMs) noexcept;

    TDeckKernelRuntime& m_kernel;
    TDeckStorageClock& m_storageClock;
    TDeckLiveServices& m_services;
    TDeckRadioAudioPump& m_radioAudio;
    TDeckBridgeSyncPump& m_bridgeSync;
    TDeckDaemonExecutor& m_daemonExec;

    devices::lilygo_tdeck_plus::LilygoTDeckPlusDevice m_device{};
    environment::display_compositor::LiveCompositorRuntime m_compositor{};
    environment::notification_center_service::LiveNotificationHub m_notifyHub{};
    environment::security_vault_service::KeymasterStore m_keymaster{};
    TDeckKernelIpcBridge m_ipcBridge;
    TDeckSyscallDispatcher m_syscalls;
    TDeckNetToolClient m_netTools;
    TDeckWifiLinkPump* m_wifiLink{nullptr};
    bool m_lastWifiConnected{false};
    bool m_ready{false};
};

static constexpr GbxProcessId kOsServicesOwnerPid = 3U;
static constexpr std::size_t kOsServicesArenaBytes = 96U * 1024U;

[[nodiscard]] TDeckOsServices*
PlacementCreateOsServicesInPsram(TDeckKernelRuntime& kernel, TDeckStorageClock& storageClock,
                                 TDeckLiveServices& services, TDeckRadioAudioPump& radioAudio,
                                 TDeckBridgeSyncPump& bridgeSync, TDeckDaemonExecutor& daemonExec,
                                 std::uint64_t nowMs) noexcept;

} // namespace gbx::system_image
