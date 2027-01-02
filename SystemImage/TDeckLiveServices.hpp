/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckLiveServices.hpp
 *
 * Orchestrates all Layer 3 live OS daemons and Layer 1 peripheral pipelines:
 *   - `LiveDaemonSupervisor` booting all 14 OS daemons in dependency order
 *   - `GbxImageLoader` (`HybridXipMmu` + relocator + `PsramPoolManager`)
 *   - `LivePackageScanner` discovering `/flash/apps` & `/sd/apps`
 *   - `ImeRouter` (`JCUKEN` / `Phonetic`, `Sym+Space`), `SystemClipboard`,
 *     `KeyboardBacklightController`
 *   - `MeshDaemon` (`MeshCore` <-> `Meshtastic` hot-switch)
 *   - `Esp32S3WifiOsiAdapter` + `WifiBurstFsm` + `WifiProfileVault` +
 *     `BareMetalNetif` + `WifiNetworkController` + `OfflineOutboxStore` +
 *     `BurstSyncFsm`
 *   - `Esp32S3I2sAudioOutput` (internal-DRAM DMA arena) + `AudioMixerEngine`
 *   - `Esp32S3GnssUartDriver` + `NavigationBroker`
 *   - `Esp32S3UsbModeController` (internal-DRAM MSC bounce + Fastboot latch)
 *
 * Invariants:
 *   - Zero dynamic heap allocation; DMA bounce arenas live in internal DRAM.
 *   - Package staging uses PSRAM workspace `loaderSnapshotScratch`, never DRAM.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "TDeckKernelRuntime.hpp"
#include "TDeckPsramWorkspace.hpp"
#include "TDeckStorageClock.hpp"
#include "gbx/Api/Networking/BareMetalNetif.hpp"
#include "gbx/Environment/AudioMixerService/AudioMixerEngine.hpp"
#include "gbx/Environment/CompanionSyncService/BurstSyncFsm.hpp"
#include "gbx/Environment/CompanionSyncService/OfflineOutboxStore.hpp"
#include "gbx/Environment/InitSupervisor/LiveDaemonSupervisor.hpp"
#include "gbx/Environment/InputMethodService/ImeRouter.hpp"
#include "gbx/Environment/InputMethodService/KeyboardBacklightController.hpp"
#include "gbx/Environment/InputMethodService/SystemClipboard.hpp"
#include "gbx/Environment/MeshRadioService/MeshDaemon.hpp"
#include "gbx/Environment/NavigationService/NavigationBroker.hpp"
#include "gbx/Environment/NetworkManager/WifiBurstFsm.hpp"
#include "gbx/Environment/NetworkManager/WifiNetworkController.hpp"
#include "gbx/Environment/NetworkManager/WifiProfileVault.hpp"
#include "gbx/Environment/PackageRegistryService/LivePackageScanner.hpp"
#include "gbx/Environment/PackageRegistryService/PackageRegistryIndex.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Realizations/Esp32S3GnssUartDriver.hpp"
#include "gbx/Hardware/Realizations/Esp32S3I2sAudioDriver.hpp"
#include "gbx/Hardware/Realizations/Esp32S3UsbModeController.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiBlobOsiV9.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiOsiAdapter.hpp"
#include "gbx/Kernel/Architecture/Realizations/EspressifEsp32S3/HybridXipMmu.hpp"
#include "gbx/Kernel/ImageLoader/GbxImageLoader.hpp"

#if defined(__XTENSA__)
#include "gbx/Kernel/Architecture/Isa/Xtensa/XtensaRelocator.hpp"
#else
#include "gbx/Kernel/Architecture/Isa/HostCpu/HostRelocator.hpp"
#endif

namespace gbx::system_image
{

/// @brief Summary snapshot returned by `TDeckLiveServices::StartAll()`.
struct LiveServicesBootReport
{
    std::size_t daemonsStarted{0U};
    std::size_t packagesRegistered{0U};
    bool xipMmuReady{false};
    bool meshReady{false};
    bool audioReady{false};
    bool gnssReady{false};
    bool usbReady{false};
    bool wifiArmed{false};
};

/// @brief Coordinates live OS daemons, `.gbx` loader, IME, radios, audio, GNSS, and USB.
class TDeckLiveServices
{
public:
    static constexpr std::size_t kDaemonCount = 14U;

    TDeckLiveServices(TDeckKernelRuntime& kernel, TDeckStorageClock& storageClock,
                      SystemPsramWorkspace& psramWorkspace,
                      const kernel::architecture::IBinaryRelocator* relocator = nullptr) noexcept;
    ~TDeckLiveServices() noexcept;
    TDeckLiveServices(const TDeckLiveServices&) = delete;
    TDeckLiveServices& operator=(const TDeckLiveServices&) = delete;

    /// @brief Boots all 14 OS daemons and initializes every live peripheral pipeline.
    [[nodiscard]] LiveServicesBootReport StartAll(std::uint64_t nowMs) noexcept;

    /// @brief Advances periodic ticks for supervisor, mesh, Wi-Fi burst, GNSS, audio, and USB.
    void TickAll(std::uint64_t nowMs) noexcept;

    /// @brief Registers a platform callback used when USB requests bootloader Fastboot mode.
    void SetFastbootLatchCallback(hardware::realizations::FastbootBcbLatchCallback cb,
                                  void* ctx) noexcept;

    /// @brief Attaches external daemon lifecycle callbacks (e.g. `TDeckDaemonExecutor`).
    [[nodiscard]] environment::init_supervisor::DaemonIpcCallbacks BuiltInServices() noexcept
    {
        return {this, &HookStartDaemon, &HookStopDaemon, &HookPollHeartbeat};
    }
    void SetDaemonIpcCallbacks(const environment::init_supervisor::DaemonIpcCallbacks& cb) noexcept
    {
        m_daemonCallbacks = cb;
        m_hasDaemonCallbacks = (cb.startDaemon != nullptr);
        m_records.supervisor.AttachIpcCallbacks(cb);
    }

    /// @brief When true, Core 1 owns `MeshDaemon::Pump()` so `TickAll()` skips it.
    void SetExternalMeshPump(bool external) noexcept { m_externalMeshPump = external; }

    /// @brief When true, an external pump (e.g. `TDeckWifiLinkPump`) owns RX ring draining.
    void SetExternalWifiPump(bool external) noexcept { m_externalWifiPump = external; }

    /// @brief Skips UART1 GNSS register polling while the receiver is in backup mode.
    void SetGpsInBackup(bool inBackup) noexcept { m_gpsInBackup = inBackup; }

    /// @brief Attaches an external or test-injected `Esp32S3WifiBlobBridge`.
    void SetWifiBlobBridge(hardware::realizations::Esp32S3WifiBlobBridge* bridge) noexcept
    {
        m_wifiBlobBridge = bridge;
    }

    /// @brief Switches USB-C into Mass Storage mode backed by the mounted `/sd` block device.
    [[nodiscard]] foundation::Status EnableUsbMassStorageSd() noexcept;
    [[nodiscard]] foundation::Status SetUsbMode(hardware::abstract::UsbDeviceMode mode) noexcept;

    /// @brief Re-runs dynamic `.gbx` package discovery across `/flash/apps` and `/sd/apps`.
    void ScanPackages() noexcept;

    /// @brief Returns true if any active subsystem requires keeping the CPU awake (no Light Sleep).
    [[nodiscard]] bool HasActiveWakeDemand() const noexcept;

    /// @brief Maps current `WifiBurstFsm` / audio / USB activity bitmask for `PowerSupervisor`.
    [[nodiscard]] bool IsWifiBurstActive() const noexcept;
    [[nodiscard]] foundation::Status GnssStatus() const noexcept { return m_gnssStatus; }
    void ApplyGnssPower(bool backup, std::uint32_t nowMs) noexcept;
    void SetAudioActive(bool active) noexcept { m_audioStreamPlaying = active; }
    [[nodiscard]] bool IsAudioStreamActive() const noexcept;
    [[nodiscard]] bool IsUsbMscActive() const noexcept;

    [[nodiscard]] environment::init_supervisor::LiveDaemonSupervisor& Supervisor() noexcept
    {
        return m_records.supervisor;
    }
    [[nodiscard]] environment::input_method_service::ImeRouter& Ime() noexcept { return m_ime; }
    [[nodiscard]] environment::input_method_service::SystemClipboard& Clipboard() noexcept
    {
        return m_records.clipboard;
    }
    [[nodiscard]] environment::input_method_service::KeyboardBacklightController&
    KeyboardBacklight() noexcept
    {
        return m_kbdBacklight;
    }
    [[nodiscard]] environment::mesh_radio_service::MeshDaemon& Mesh() noexcept { return *m_mesh; }
    [[nodiscard]] environment::network_manager::WifiProfileVault& WifiVault() noexcept
    {
        return m_wifiVault;
    }
    [[nodiscard]] environment::network_manager::WifiBurstFsm& WifiBurst() noexcept
    {
        return m_wifiBurst;
    }
    [[nodiscard]] environment::network_manager::WifiNetworkController& WifiController() noexcept
    {
        return m_wifiController;
    }
    [[nodiscard]] environment::companion_sync_service::OfflineOutboxStore& Outbox() noexcept
    {
        return m_records.outbox;
    }
    [[nodiscard]] environment::audio_mixer_service::AudioMixerEngine& AudioMixer() noexcept
    {
        return m_audioMixer;
    }
    [[nodiscard]] environment::navigation_service::NavigationBroker& Navigation() noexcept
    {
        return m_navigation;
    }
    [[nodiscard]] hardware::realizations::Esp32S3GnssUartDriver& Gnss() noexcept { return m_gnss; }
    [[nodiscard]] hardware::realizations::Esp32S3I2sAudioOutput& AudioOut() noexcept
    {
        return m_audioOut;
    }
    [[nodiscard]] hardware::realizations::Esp32S3UsbModeController& Usb() noexcept { return m_usb; }
    [[nodiscard]] hardware::realizations::Esp32S3WifiOsiAdapter& WifiOsi() noexcept
    {
        return m_wifiOsi;
    }
    [[nodiscard]] hardware::realizations::Esp32S3WifiBlobBridge* WifiBlobBridge() noexcept
    {
        return m_wifiBlobBridge;
    }
    [[nodiscard]] auto MappingStats() const noexcept { return m_xipMmu.Stats(); }
    [[nodiscard]] kernel::loader::GbxImageLoader& ImageLoader() noexcept { return m_imageLoader; }
    [[nodiscard]] environment::package_registry_service::PackageRegistryIndex&
    PackageRegistry() noexcept
    {
        return m_records.pkgIndex;
    }

private:
    [[nodiscard]] static foundation::Status HookStartDaemon(void* ctx, std::string_view name,
                                                            std::string_view binaryPath) noexcept;
    [[nodiscard]] static foundation::Status HookStopDaemon(void* ctx,
                                                           std::string_view name) noexcept;
    static bool HookPollHeartbeat(void* ctx, std::string_view name) noexcept;
    static foundation::Status
    HookMapXipSegment(void* ctx, GbxProcessId ownerId, std::uint64_t packageHash64,
                      std::uint16_t pageIndex, std::uint16_t backingPageNumber,
                      std::uintptr_t virtualBase, std::size_t sizeBytes, GbxXipPlacement placement,
                      GbxMemoryProtection protection) noexcept;
    static void HookEvictXipOwner(void* ctx, GbxProcessId ownerId) noexcept;
    static void HookFlushXipCaches(void* ctx, bool flushI, bool flushD) noexcept;
    static std::uint64_t HookOsiNowUs(void* ctx) noexcept;

    [[nodiscard]] bool RegisterAllDaemons() noexcept;

    void PumpGnssClock(std::uint64_t nowMs) noexcept;

    // Shared only with the CPU. Device descriptors, USB and I2S DMA stay in DRAM.
    struct ServiceRecords
    {
        environment::init_supervisor::LiveDaemonSupervisor supervisor{};
        environment::package_registry_service::PackageRegistryIndex pkgIndex{};
        environment::input_method_service::SystemClipboard clipboard{};
        environment::companion_sync_service::OfflineOutboxStore outbox{};
    };
    [[nodiscard]] static ServiceRecords& InitRecords(SystemPsramWorkspace& workspace) noexcept;

    TDeckStorageClock& m_storageClock;
    SystemPsramWorkspace& m_psramWorkspace;
    ServiceRecords& m_records;

    // Internal-DRAM DMA bounce arenas (never placed in PSRAM).
    alignas(16)
        std::array<std::uint8_t,
                   hardware::realizations::Esp32S3I2sConfig::kTotalDmaArenaBytes> m_i2sTxDmaArena{};
    alignas(16) std::array<std::uint8_t, 512U> m_usbMscBounce{};

    // Loader & MMU pipeline.
    kernel::architecture::realizations::esp32s3::HybridXipMmu m_xipMmu{};
#if defined(__XTENSA__)
    kernel::architecture::isa::xtensa::XtensaRelocator m_relocator{};
#else
    kernel::architecture::isa::host::HostRelocator m_relocator{};
#endif
    kernel::loader::GbxImageLoader m_imageLoader;

    // Layer 3 supervisor & package registry.
    environment::package_registry_service::LivePackageScanner m_pkgScanner;
    std::array<bool, kDaemonCount> m_daemonRunning{};

    // IME, clipboard & keyboard backlight.
    environment::input_method_service::ImeRouter m_ime{};
    environment::input_method_service::KeyboardBacklightController m_kbdBacklight{};

    // Mesh, Wi-Fi burst & Companion outbox (`MeshDaemon` placed in PSRAM workspace).
    environment::mesh_radio_service::MeshDaemon* m_mesh{nullptr};
    hardware::realizations::Esp32S3WifiOsiAdapter m_wifiOsi;
    environment::network_manager::WifiBurstFsm m_wifiBurst{};
    environment::network_manager::WifiProfileVault m_wifiVault{};
    api::networking::BareMetalNetif m_netif{};
    environment::network_manager::WifiNetworkController m_wifiController;
    environment::companion_sync_service::BurstSyncFsm m_syncFsm;

    // Audio, GNSS & USB.
    hardware::realizations::Esp32S3I2sAudioOutput m_audioOut{};
    environment::audio_mixer_service::AudioMixerEngine m_audioMixer{};
    hardware::realizations::Esp32S3GnssUartDriver m_gnss{};
    environment::navigation_service::NavigationBroker m_navigation{};
    hardware::realizations::Esp32S3UsbModeController m_usb{};

    foundation::Status m_gnssStatus{};
    std::uint32_t m_gnssRetryMs{};
    bool m_audioStreamPlaying{false};
    bool m_hasDaemonCallbacks{false};
    bool m_externalMeshPump{false};
    bool m_externalWifiPump{false};
    bool m_gpsInBackup{false};
    hardware::realizations::Esp32S3WifiBlobBridge* m_wifiBlobBridge{nullptr};
    environment::init_supervisor::DaemonIpcCallbacks m_daemonCallbacks{};
};

} // namespace gbx::system_image
