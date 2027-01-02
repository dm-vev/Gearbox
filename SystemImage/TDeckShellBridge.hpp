/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckShellBridge.hpp
 *
 * Zero-heap PSRAM-placed bridge wiring ALL 18 `DesktopShellLiveContext`
 * bindings (`files`, `books`, `pim`, `vault`, `emulators`, `arcadeSaves`,
 * `dungeonSaves`, `shell`, `terminal`, `launcher`, `profiles`, `telegram`,
 * `mail`, `mesh`, `rss`, `ai`, `maps`, `media`) plus `persistSettings`,
 * `launchGbxPackage`, `setUsbMode`, and `configureBridge` callbacks to live
 * `TDeckStorageClock`, `TDeckLiveServices`, `TDeckRadioAudioPump`, and
 * `TDeckBridgeSyncPump` instances.
 *
 * Invariants:
 *   - ZERO dynamic heap allocation; ZERO large internal-DRAM buffers.
 *   - Use `PlacementCreateInPsram(arena, ...)` so `CoreBindings`, `CommsBindings`,
 *     and `TDeckShellBridge` itself reside strictly inside OPI PSRAM.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "TDeckBridgeSyncPump.hpp"
#include "TDeckLiveServices.hpp"
#include "TDeckPsramWorkspace.hpp"
#include "TDeckRadioAudioPump.hpp"
#include "TDeckStorageClock.hpp"
#include "TDeckWifiLinkPump.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellLiveContext.hpp"
#include "gbx/Applications/SecurityVault/TotpVaultPersistence.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/MemoryManagement/PsramPoolManager.hpp"

namespace gbx::system_image
{

class TDeckDaemonExecutor;
class TDeckWifiLinkPump;
struct ShellBridgeCoreState;
struct ShellBridgeCommsState;
struct ShellBridgeSystemState;
struct ShellBridgeMapMediaState;

/// @brief Shared runtime dependencies consumed by both core and comms bridge adapters.
struct ShellBridgeDeps
{
    TDeckStorageClock& storageClock;
    TDeckLiveServices& services;
    TDeckRadioAudioPump& radioAudio;
    TDeckBridgeSyncPump& bridgeSync;
    SystemPsramWorkspace& psramWorkspace;
    kernel::memory::PsramPoolManager* pool{nullptr};
    TDeckDaemonExecutor* executor{nullptr};
    TDeckWifiLinkPump* wifi{nullptr};
    apps::desktop_shell::DesktopShellLiveContext* context{nullptr};
};

namespace detail
{
[[nodiscard]] foundation::Expected<std::size_t>
ReadByteFile(TDeckStorageClock& sc, std::string_view path, std::span<std::uint8_t> out) noexcept;
[[nodiscard]] std::size_t CoreBridgeRequiredBytes() noexcept;
[[nodiscard]] std::size_t SystemBridgeRequiredBytes() noexcept;
[[nodiscard]] std::size_t CommsBridgeRequiredBytes() noexcept;
[[nodiscard]] std::size_t MapMediaBridgeRequiredBytes() noexcept;
[[nodiscard]] ShellBridgeCoreState* PlacementInitCoreBridge(std::span<std::uint8_t> arena,
                                                            ShellBridgeDeps& deps) noexcept;
[[nodiscard]] ShellBridgeSystemState* PlacementInitSystemBridge(std::span<std::uint8_t> arena,
                                                                ShellBridgeDeps& deps) noexcept;
[[nodiscard]] ShellBridgeCommsState* PlacementInitCommsBridge(std::span<std::uint8_t> arena,
                                                              ShellBridgeDeps& deps) noexcept;
[[nodiscard]] ShellBridgeMapMediaState* PlacementInitMapMediaBridge(std::span<std::uint8_t> arena,
                                                                    ShellBridgeDeps& deps) noexcept;
void PopulateCoreBridgeContext(ShellBridgeCoreState& core,
                               apps::desktop_shell::DesktopShellLiveContext& ctx) noexcept;
void PopulateSystemBridgeContext(ShellBridgeSystemState& sys,
                                 apps::desktop_shell::DesktopShellLiveContext& ctx) noexcept;
void PopulateCommsBridgeContext(ShellBridgeCommsState& comms,
                                apps::desktop_shell::DesktopShellLiveContext& ctx) noexcept;
void PopulateMapMediaBridgeContext(ShellBridgeMapMediaState& mm,
                                   apps::desktop_shell::DesktopShellLiveContext& ctx) noexcept;
void DestroyCoreBridge(ShellBridgeCoreState* core) noexcept;
void DestroySystemBridge(ShellBridgeSystemState* sys) noexcept;
void RefreshCommsBridge(ShellBridgeCommsState& comms,
                        apps::desktop_shell::DesktopShellLiveContext& ctx,
                        std::uint64_t nowMs) noexcept;
void DestroyCommsBridge(ShellBridgeCommsState* comms) noexcept;
void DestroyMapMediaBridge(ShellBridgeMapMediaState* mm) noexcept;
void RefreshSystemBridgeState(ShellBridgeSystemState& sys, std::uint64_t nowMs) noexcept;
void RefreshMapMediaBridgeState(ShellBridgeMapMediaState& mm, std::uint64_t nowMs) noexcept;
void PersistShellSettings(ShellBridgeDeps& deps,
                          const apps::desktop_shell::LiveSettingsSnapshot& snapshot) noexcept;
[[nodiscard]] bool LaunchShellGbxPackage(ShellBridgeDeps& deps, std::string_view appId,
                                         std::uint64_t nowMs) noexcept;
[[nodiscard]] bool ApplyShellUsbMode(ShellBridgeDeps& deps, std::uint8_t usbMode) noexcept;
[[nodiscard]] bool ConfigureShellBridgeEndpoint(ShellBridgeDeps& deps, std::string_view hostPort,
                                                std::string_view token) noexcept;
[[nodiscard]] apps::security_vault::VaultFileHooks
MakeVfsVaultHooks(ShellBridgeDeps& deps) noexcept;
[[nodiscard]] foundation::Status ReadVfsFileHelper(TDeckStorageClock& storageClock,
                                                   std::string_view path,
                                                   std::span<std::uint8_t> outBuf,
                                                   std::size_t& outBytes) noexcept;
[[nodiscard]] foundation::Status WriteVfsFileHelper(TDeckStorageClock& storageClock,
                                                    std::string_view path,
                                                    std::span<const std::uint8_t> data) noexcept;
} // namespace detail

/// @brief Compact handle owning PSRAM-placed adapters for all 18 `DesktopShellLiveContext` slots.
class TDeckShellBridge
{
public:
    TDeckShellBridge(TDeckStorageClock& storageClock, TDeckLiveServices& services,
                     TDeckRadioAudioPump& radioAudio, TDeckBridgeSyncPump& bridgeSync,
                     SystemPsramWorkspace& psramWorkspace) noexcept;
    ~TDeckShellBridge() noexcept;
    TDeckShellBridge(const TDeckShellBridge&) = delete;
    TDeckShellBridge& operator=(const TDeckShellBridge&) = delete;

    /// @brief Returns total aligned bytes required in PSRAM for `TDeckShellBridge` + all 18
    /// bindings.
    [[nodiscard]] static std::size_t RequiredPsramBytes() noexcept;

    /// @brief Placement-constructs `TDeckShellBridge` and ALL 18 bindings inside `psramArena`.
    /// @return Pointer inside `psramArena`, or `nullptr` if `psramArena` is too small.
    [[nodiscard]] static TDeckShellBridge*
    PlacementCreateInPsram(std::span<std::uint8_t> psramArena, TDeckStorageClock& storageClock,
                           TDeckLiveServices& services, TDeckRadioAudioPump& radioAudio,
                           TDeckBridgeSyncPump& bridgeSync,
                           SystemPsramWorkspace& psramWorkspace) noexcept;

    void StartRadio() noexcept;
    void BindPool(kernel::memory::PsramPoolManager& pool) noexcept { m_deps.pool = &pool; }
    void BindRuntime(TDeckDaemonExecutor* executor, TDeckWifiLinkPump* wifi) noexcept
    {
        m_deps.executor = executor;
        m_deps.wifi = wifi;
    }

    /// @brief Populates ALL 18 binding pointers and callbacks on `ctx`.
    void PopulateContext(apps::desktop_shell::DesktopShellLiveContext& ctx) noexcept;

    /// @brief Updates `ctx.bridgeStatus`, GNSS/Mesh map overlays, profile timers, and VU telemetry.
    void RefreshLiveStatus(apps::desktop_shell::DesktopShellLiveContext& ctx,
                           std::uint64_t nowMs) noexcept;

    /// @brief Returns VFS-backed encrypted file hooks for `/sd/vault/vault.enc`.
    [[nodiscard]] apps::security_vault::VaultFileHooks MakeVaultHooks() noexcept;

    [[nodiscard]] bool IsReady() const noexcept
    {
        return (m_core != nullptr) && (m_system != nullptr) && (m_comms != nullptr) &&
               (m_mapMedia != nullptr);
    }

private:
    static void
    HookPersistSettings(void* ctx,
                        const apps::desktop_shell::LiveSettingsSnapshot& snapshot) noexcept;
    static bool HookLaunchGbxPackage(void* ctx, std::string_view appId) noexcept;
    static bool HookSetUsbMode(void* ctx, std::uint8_t usbMode) noexcept;
    static bool HookConfigureBridge(void* ctx, std::string_view hostPort,
                                    std::string_view token) noexcept;
    static bool HookScanWifiNetworks(void* ctx, apps::desktop_shell::LiveWifiScanEntry* outEntries,
                                     std::size_t maxEntries, std::size_t& outCount) noexcept;
    static bool HookConnectWifi(void* ctx, std::string_view ssid,
                                std::string_view password) noexcept;
    static bool HookTelegramAuthAction(void* ctx, std::uint8_t action,
                                       std::string_view arg) noexcept;

    ShellBridgeDeps m_deps;
    ShellBridgeCoreState* m_core{nullptr};
    ShellBridgeSystemState* m_system{nullptr};
    ShellBridgeCommsState* m_comms{nullptr};
    ShellBridgeMapMediaState* m_mapMedia{nullptr};
    std::uint64_t m_lastNowMs{0ULL};
};

} // namespace gbx::system_image
