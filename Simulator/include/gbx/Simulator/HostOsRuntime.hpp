/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   HostOsRuntime.hpp
 *
 * Full-parity Linux host OS runtime mirroring `TDeckPlusMain.cpp`:
 *   - Persistent `/flash` (2 MiB NOR `flash.img`) & auto-formatted FAT32 `/sd` (`sdcard.img`)
 *   - Real Linux monotonic + UTC wall clock, battery telemetry, and NMEA GNSS fix
 *   - All 14 OS daemons (`TDeckLiveServices`) and all 18 live app bindings (`TDeckRuntimeAssembly`)
 *   - SDL2 audio TX/RX, POSIX TCP CompanionBridge, Recovery/Fastboot, and UDP LoRa ether
 *
 * Note: Always instantiate in `static` storage (never on stack) because of the
 * 2 MiB app PSRAM arena and `TDeckLiveServices` footprint.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "TDeckKernelRuntime.hpp"
#include "TDeckLiveServices.hpp"
#include "TDeckPowerSupervisor.hpp"
#include "TDeckPsramWorkspace.hpp"
#include "TDeckRuntimeAssembly.hpp"
#include "TDeckStorageClock.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Bootloader/Esp32S3/BatteryAdcEsp32S3.hpp"
#include "gbx/Bootloader/Esp32S3/FlashStorage.hpp"
#include "gbx/Bootloader/Esp32S3/PowerControlEsp32S3.hpp"
#include "gbx/Devices/HostSimulatorDevice/VirtualSdStorageDevice.hpp"
#include "gbx/Simulator/HostAudioBridge.hpp"
#include "gbx/Simulator/HostBootModeRunner.hpp"
#include "gbx/Simulator/HostDirectoryBlockBackend.hpp"
#include "gbx/Simulator/HostPosixBridgeTransport.hpp"
#include "gbx/Simulator/HostRadioGnssBridge.hpp"
#include "gbx/Simulator/HostSshTerminalPort.hpp"
#include "gbx/Simulator/HostStorageBackends.hpp"

namespace gbx::simulator
{

/// @brief Startup configuration flags for `HostOsRuntime::Boot()`.
struct HostOsConfig
{
    std::string_view stateDir{".gbx_host_state"};
    std::string_view sdDir{};
    std::string_view sdImportDir{};
    std::string_view bridgeEndpoint{};
    std::string_view bridgeToken{};
    std::string_view bridgeSpkiPin{};
    bool skipOobe{false};
    bool resetOobe{false};
    bool gpsEnabled{true};
    double gpsLatDeg{55.7558};
    double gpsLonDeg{37.6173};
    std::uint16_t loraUdpPort{HostRadioGnssBridge::kDefaultLoraUdpPort};
    std::uint16_t fastbootTcpPort{5554U};
    HostBootMode initialMode{HostBootMode::NormalOs};
};

/// @brief Diagnostic health report returned by `HostOsRuntime::QueryHealth()`.
struct HostOsHealth
{
    bool booted{false};
    bool flashMounted{false};
    bool sdMounted{false};
    bool all18Bound{false};
    bool oobeCompleted{false};
    bool gnssFixValid{false};
    bool audioSinkAttached{false};
    bool bridgeTransportAttached{false};
    bool loraUdpOpen{false};
    std::size_t daemonsStarted{0U};
    std::size_t packagesRegistered{0U};
};

/// @brief Full-parity host OS orchestrator matching `TDeckOsRunner` on T-Deck Plus.
class HostOsRuntime
{
public:
    static constexpr std::size_t kHostAppPsramBytes = 2U * 1024U * 1024U;
    static constexpr std::uint64_t kHostSdSectors = 8192ULL; // 4 MiB FAT32 virtual SD.

    HostOsRuntime() noexcept;
    ~HostOsRuntime() noexcept;
    HostOsRuntime(const HostOsRuntime&) = delete;
    HostOsRuntime& operator=(const HostOsRuntime&) = delete;

    [[nodiscard]] bool Boot(const HostOsConfig& config, std::uint64_t nowMs) noexcept;
    void Shutdown() noexcept;
    [[nodiscard]] bool RebootInPlace(std::uint64_t nowMs) noexcept;

    void Tick(std::uint64_t nowMs) noexcept;
    void Render() noexcept;
    void NotifyUserInput(std::uint64_t nowMs) noexcept;
    void ToggleImeLayout(std::uint64_t nowMs) noexcept;
    void ToggleGps() noexcept;
    void EnterBootMode(HostBootMode mode, std::uint64_t nowMs) noexcept;
    void HandleBootInput(const bootloader::BootInputEvent& ev, std::uint64_t nowMs) noexcept;
    void SyncStorage() noexcept;

    [[nodiscard]] apps::desktop_shell::DesktopShell& Shell() noexcept { return *m_shell; }
    [[nodiscard]] apps::desktop_shell::DesktopShellLiveContext& LiveContext() noexcept
    {
        return m_liveCtx;
    }
    [[nodiscard]] system_image::TDeckLiveServices* Services() noexcept { return m_services; }
    [[nodiscard]] system_image::TDeckRadioAudioPump* RadioAudio() noexcept
    {
        return m_assembly.RadioAudio();
    }
    [[nodiscard]] system_image::TDeckBridgeSyncPump* BridgeSync() noexcept
    {
        return m_assembly.BridgeSync();
    }
    [[nodiscard]] HostAudioBridge& AudioBridge() noexcept { return m_audioBridge; }
    [[nodiscard]] HostPosixBridgeTransport& BridgeTransport() noexcept { return m_bridgeTransport; }
    [[nodiscard]] HostRadioGnssBridge& RadioGnssBridge() noexcept { return m_radioGnss; }
    [[nodiscard]] HostBootModeRunner& BootRunner() noexcept { return m_bootRunner; }
    [[nodiscard]] HostBootFlash& BootFlash() noexcept { return m_bootFlash; }
    [[nodiscard]] system_image::TDeckStorageClock& StorageClock() noexcept
    {
        return m_storageClock;
    }
    [[nodiscard]] HostBootMode ActiveMode() const noexcept { return m_activeMode; }
    [[nodiscard]] bool IsGpsEnabled() const noexcept { return m_radioGnss.IsGpsEnabled(); }

    [[nodiscard]] std::span<std::uint16_t> FramebufferPixels() noexcept;
    [[nodiscard]] HostOsHealth QueryHealth() const noexcept;

    [[nodiscard]] bool IsSleeping() const noexcept { return m_sleeping; }
    [[nodiscard]] bool IsRebootRequested() const noexcept { return m_rebootRequested; }
    [[nodiscard]] bool IsExitRequested() const noexcept { return m_exitRequested; }
    [[nodiscard]] apps::desktop_shell::SystemAction LastSystemAction() const noexcept
    {
        return m_lastAction;
    }

private:
    bool InitStorageSubsystem(std::uint64_t nowMs) noexcept;
    bool InitShellServices(std::uint64_t nowMs) noexcept;
    void SeedDefaultSdDirs() noexcept;
    void ApplyOobeOverrides(std::uint64_t nowMs) noexcept;
    void RefreshPowerTelemetry(std::uint64_t nowMs) noexcept;
    void TickBootMode(std::uint64_t nowMs) noexcept;

    static void OnSystemAction(void* ctx, apps::desktop_shell::SystemAction action) noexcept;
    static bool HookScanWifi(void* ctx, apps::desktop_shell::LiveWifiScanEntry* outEntries,
                             std::size_t maxEntries, std::size_t& outCount) noexcept;
    static bool HookConnectWifi(void* ctx, std::string_view ssid,
                                std::string_view password) noexcept;

    HostOsConfig m_config{};
    std::array<char, 256U> m_stateDirBuf{};
    std::array<char, 256U> m_sdDirBuf{};
    std::array<char, 256U> m_sdImportDirBuf{};
    std::array<char, 128U> m_bridgeEndpointBuf{};
    std::array<char, 80U> m_bridgeTokenBuf{};
    std::array<char, 64U> m_bridgeSpkiBuf{};
    std::array<std::uint8_t, kHostAppPsramBytes> m_appPsramPool{};
    std::array<std::uint8_t, kernel::core::kPanicSlotBytes> m_panicSlot{};

    HostNorFlashPort m_norFlash{};
    HostRtcHardwarePort m_rtcPort{};
    HostBootFlash m_bootFlash{};
    bootloader::BootMetadataStore m_bootStore;
    HostDirectoryBlockBackend m_sdBackend{};
    devices::host_simulator::VirtualSdStorageDevice m_sdDevice{};
    bootloader::esp32s3::FlashStorage m_rawFlash;
    system_image::TDeckKernelRuntime m_kernel{};
    system_image::TDeckStorageClock m_storageClock;
    system_image::TDeckPowerSupervisor m_powerSup;
    apps::desktop_shell::DesktopShellLiveContext m_liveCtx{};
    system_image::TDeckRuntimeAssembly m_assembly{};
    HostAudioBridge m_audioBridge{};
    HostPosixBridgeTransport m_bridgeTransport{};
    HostRadioGnssBridge m_radioGnss{};
    HostSshTerminalPort m_sshPort{};
    HostBootModeRunner m_bootRunner;

    alignas(system_image::TDeckLiveServices)
        std::array<std::uint8_t, sizeof(system_image::TDeckLiveServices)> m_servicesStorage{};
    system_image::TDeckLiveServices* m_services{nullptr};
    apps::desktop_shell::DesktopShell* m_shell{nullptr};
    system_image::SystemPsramWorkspace* m_psram{nullptr};

    HostBootMode m_activeMode{HostBootMode::NormalOs};
    HostBootMode m_pendingMode{HostBootMode::NormalOs};
    bool m_modeSwitchRequested{false};
    std::size_t m_daemonsStarted{0U};
    std::size_t m_packagesRegistered{0U};
    std::uint64_t m_lastInputMs{0ULL};
    std::uint64_t m_lastServiceMs{0ULL};
    std::uint64_t m_lastLivePushMs{0ULL};
    std::uint64_t m_lastBatteryMs{0ULL};
    std::uint64_t m_lastTickMs{0ULL};
    std::uint8_t m_lastBacklightPct{65U};
    bool m_booted{false};
    bool m_flashMounted{false};
    bool m_sdMounted{false};
    bool m_all18Bound{false};
    bool m_sleeping{false};
    bool m_rebootRequested{false};
    bool m_exitRequested{false};
    apps::desktop_shell::SystemAction m_lastAction{apps::desktop_shell::SystemAction::PowerOff};
};

/// @brief Automated host-parity verification suite (`--parity-check`).
[[nodiscard]] int RunHostParityCheck(HostOsRuntime& os, const HostOsConfig& cfg) noexcept;

/// @brief Runs headless TLS 1.3 bridge sync loop until `HelloAck` + initial pull settle.
[[nodiscard]] int RunHeadlessBridgeSync(HostOsRuntime& os) noexcept;

} // namespace gbx::simulator
