/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   HostOsRuntime.cpp
 *
 * Implements full-parity host boot, `/flash` & FAT32 `/sd` persistence,
 * 14 OS daemons, 18 live app bindings, host RTC/battery/Wi-Fi, and clean
 * in-place reboot matching `TDeckPlusMain.cpp`.
 */

#include "gbx/Simulator/HostOsRuntime.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

#include "TDeckShellPersistence.hpp"
#include "gbx/Applications/Terminal/TerminalLiveSession.hpp"
#include "gbx/Bootloader/Esp32S3/BoardConfig.hpp"
#include "gbx/Bootloader/Esp32S3/SocBringup.hpp"
#include "gbx/Kernel/VirtualFileSystem/Fat32FileSystem.hpp"
#include "gbx/Simulator/HostSdImporter.hpp"

namespace gbx::simulator
{
namespace host_os_detail
{
void SetActiveHostOs(HostOsRuntime* os) noexcept;
} // namespace host_os_detail

namespace
{

namespace esp = gbx::bootloader::esp32s3;
namespace sys = gbx::system_image;
namespace vfs = gbx::kernel::virtual_file_system;
using gbx::apps::desktop_shell::DesktopShell;

template <std::size_t N>
std::string_view CopyPathBuf(std::string_view src, std::array<char, N>& dst) noexcept
{
    const std::size_t n = (src.size() < (dst.size() - 1U)) ? src.size() : (dst.size() - 1U);
    if (n > 0U)
    {
        std::memcpy(dst.data(), src.data(), n);
    }
    dst[n] = '\0';
    return std::string_view{dst.data(), n};
}

} // namespace

HostOsRuntime::HostOsRuntime() noexcept
    : m_bootStore(m_bootFlash)
    , m_rawFlash(false)
    , m_storageClock(m_rawFlash)
    , m_powerSup(esp::PowerControlEsp32S3::Instance(), esp::BatteryAdcEsp32S3::Instance(),
                 m_bootStore, m_storageClock)
    , m_bootRunner(m_bootFlash, m_norFlash)
{
}

HostOsRuntime::~HostOsRuntime() noexcept
{
    Shutdown();
}

bool HostOsRuntime::Boot(const HostOsConfig& config, std::uint64_t nowMs) noexcept
{
    Shutdown();
    m_config = config;
    m_config.stateDir =
        CopyPathBuf(config.stateDir.empty() ? ".gbx_host_state" : config.stateDir, m_stateDirBuf);
    const std::string_view effectiveSd = config.sdDir.empty() ? m_config.stateDir : config.sdDir;
    m_config.sdDir = CopyPathBuf(effectiveSd, m_sdDirBuf);
    m_config.sdImportDir = CopyPathBuf(config.sdImportDir, m_sdImportDirBuf);
    m_config.bridgeEndpoint = CopyPathBuf(config.bridgeEndpoint, m_bridgeEndpointBuf);
    m_config.bridgeToken = CopyPathBuf(config.bridgeToken, m_bridgeTokenBuf);
    m_config.bridgeSpkiPin = CopyPathBuf(config.bridgeSpkiPin, m_bridgeSpkiBuf);
    host_os_detail::SetActiveHostOs(this);
    m_activeMode = HostBootMode::NormalOs;
    m_modeSwitchRequested = false;
    m_sleeping = false;
    m_rebootRequested = false;
    m_exitRequested = false;

    esp::SocBringup::ResetHostState();
    esp::PowerControlEsp32S3::Instance().ResetHostState();
    esp::BatteryAdcEsp32S3::Instance().ResetHostState();
    esp::BatteryAdcEsp32S3::Instance().Init();
    esp::SocBringup::SetHostMockPsramBytes(8U * 1024U * 1024U);
    (void)esp::SocBringup::ConfigureCpuPll240Mhz();
    (void)esp::SocBringup::ConfigureExtMemCaches();
    m_powerSup.Initialize();
    RegisterHostCryptoBackend();

    m_psram = sys::InitSystemPsramWorkspace();
    if (m_psram == nullptr)
    {
        return false;
    }
    sys::KernelRuntimeConfig kCfg{};
    kCfg.psramWorkspace = m_psram;
    kCfg.psramAppBaseOverride = m_appPsramPool.data();
    kCfg.psramAppBytesOverride = m_appPsramPool.size();
    kCfg.watchdogTimeoutMs = esp::board::kBootWatchdogTimeoutMs;
    kCfg.bootNowMs = nowMs;
    kCfg.launchHardwareCore1 = true;
    kCfg.minidumpHooks = m_storageClock.MakeMinidumpHooks(m_panicSlot);
    if (!m_kernel.Boot(kCfg).is_ok())
    {
        return false;
    }
    if (!InitStorageSubsystem(nowMs) || !InitShellServices(nowMs))
    {
        return false;
    }
    m_lastInputMs = nowMs;
    m_booted = true;
    if (m_config.initialMode != HostBootMode::NormalOs)
    {
        EnterBootMode(m_config.initialMode, nowMs);
        return true;
    }
    Tick(nowMs);
    return true;
}

bool HostOsRuntime::InitStorageSubsystem(std::uint64_t /*nowMs*/) noexcept
{
    if (!m_norFlash.Open(m_config.stateDir).is_ok())
    {
        (void)std::fprintf(stderr, "gbx_sim: failed to open flash.img\n");
        return false;
    }
    (void)m_bootFlash.Open(m_config.stateDir);
    if (!EnsureHostDirectory(m_config.sdDir).is_ok() ||
        !m_sdBackend.Open(m_config.sdDir, kHostSdSectors, false).is_ok())
    {
        (void)std::fprintf(stderr, "gbx_sim: failed to open sdcard.img\n");
        return false;
    }
    m_sdDevice.AttachBackend(&m_sdBackend);
    (void)m_sdDevice.initialize();

    sys::StorageClockConfig sCfg{};
    sCfg.flashPortOverride = &m_norFlash;
    sCfg.rtcPortOverride = &m_rtcPort;
    sCfg.sdDeviceOverride = &m_sdDevice;
    sCfg.flashParkHooks = m_kernel.MakeFlashCoreParkHooks();
    sCfg.minidumpWriter = &m_kernel.Minidump();
    sCfg.probeSdCard = true;
    sCfg.autoFormatSdIfEmpty = true;
    const sys::StorageMountReport rep = m_storageClock.MountAll(sCfg);
    m_flashMounted = rep.flashMounted;
    m_sdMounted = rep.sdMounted;
    if (!m_flashMounted)
    {
        return false;
    }
    const std::int64_t utcNow = HostRtcHardwarePort::ReadHostUtcSeconds();
    (void)m_storageClock.Clock().SetManualUtcSeconds(utcNow, &m_storageClock.RtcAdapter());
    if (!m_storageClock.Settings().Store().Get(
            environment::settings_broker_service::SettingsScope::System, "sys.tz_offset_min"))
    {
        const std::int16_t tzMin = HostRtcHardwarePort::ReadHostTzOffsetMinutes();
        const auto tz = api::system::TimeZoneOffset::from_hours_minutes(tzMin / 60, tzMin % 60);
        (void)m_storageClock.Clock().SetTimeZoneOffset(tz, &m_storageClock.RtcAdapter());
    }
    if (m_sdMounted)
    {
        SeedDefaultSdDirs();
        std::array<char, 288U> defaultImport{};
        const int n =
            std::snprintf(defaultImport.data(), defaultImport.size(), "%.*s/sd_import",
                          static_cast<int>(m_config.stateDir.size()), m_config.stateDir.data());
        if (n > 0 && static_cast<std::size_t>(n) < defaultImport.size())
        {
            (void)ImportHostDirectoryToSd(
                std::string_view{defaultImport.data(), static_cast<std::size_t>(n)},
                m_storageClock);
        }
        if (!m_config.sdImportDir.empty())
        {
            (void)ImportHostDirectoryToSd(m_config.sdImportDir, m_storageClock);
        }
    }
    return true;
}

void HostOsRuntime::SeedDefaultSdDirs() noexcept
{
    static constexpr std::array<std::string_view, 6U> kDirs{{
        "/sd/maps",
        "/sd/books",
        "/sd/music",
        "/sd/roms",
        "/sd/recordings",
        "/sd/apps",
    }};
    const auto caller = sys::VfsStorageFileAdapter::SystemCaller();
    for (const auto dir : kDirs)
    {
        (void)m_storageClock.Vfs().Mkdir(dir, caller);
    }
}

bool HostOsRuntime::InitShellServices(std::uint64_t nowMs) noexcept
{
    m_liveCtx = apps::desktop_shell::DesktopShellLiveContext{};
    (void)m_liveCtx.bridgeStatus.endpoint.assign(apps::desktop_shell::kDefaultBridgeHost);
    m_shell = new (m_psram->shellStorage.data()) DesktopShell();
    m_shell->SetSystemActionCallback(&HostOsRuntime::OnSystemAction, this);
    m_shell->BindLiveContext(&m_liveCtx);
    sys::detail::LoadPersistedSettingsIntoShell(m_storageClock, *m_shell, m_liveCtx, nowMs);
    ApplyOobeOverrides(nowMs);

    m_services =
        new (m_servicesStorage.data()) sys::TDeckLiveServices(m_kernel, m_storageClock, *m_psram);
    const auto aRep =
        m_assembly.Initialize(m_kernel, m_storageClock, *m_services, *m_psram, m_liveCtx);
    const auto lRep = m_services->StartAll(nowMs);
    (void)m_assembly.StartRadioCore1(m_kernel);
    if (!lRep.audioReady || !m_services->AudioOut().configure_stream({44100U, 1U, 16U}).is_ok())
        return false;
    auto* radioAudio = m_assembly.RadioAudio();
    m_audioBridge.Attach(m_services->AudioOut(),
                         (radioAudio != nullptr) ? &radioAudio->AudioIn() : nullptr);
    if (auto* bridge = m_assembly.BridgeSync(); bridge != nullptr)
    {
        if (!m_config.bridgeSpkiPin.empty())
        {
            (void)bridge->ConfigureSpkiPin(m_config.bridgeSpkiPin);
        }
        std::string_view effEndpoint = m_config.bridgeEndpoint;
        std::string_view effToken = m_config.bridgeToken;
        if (const char* h = std::getenv("GBX_BRIDGE_HOST"); effEndpoint.empty() && h && h[0])
            effEndpoint = h;
        if (const char* t = std::getenv("GBX_BRIDGE_TOKEN"); effToken.empty() && t && t[0])
            effToken = t;
        if (effEndpoint.empty() && !effToken.empty())
            effEndpoint = apps::desktop_shell::kDefaultBridgeHost;
        if (!effEndpoint.empty())
            (void)bridge->ConfigureEndpoint(effEndpoint, effToken),
                (void)m_liveCtx.bridgeStatus.endpoint.assign(effEndpoint);
        m_bridgeTransport.Attach(*bridge);
        const auto savedSsid = m_storageClock.Settings().Store().Get(
            environment::settings_broker_service::SettingsScope::System, "wifi.ssid");
        if (!effEndpoint.empty() || (savedSsid.has_value() && !savedSsid.value().empty()))
        {
            m_liveCtx.bridgeStatus.wifiConnected = true, m_liveCtx.bridgeStatus.wifiRssiDbm = -48;
            bridge->UpdateWifiLink(true, -48, {127U, 0U, 0U, 1U}, {127U, 0U, 0U, 1U});
            if (!effEndpoint.empty())
                bridge->RequestSyncNow();
        }
    }
    m_radioGnss.Start(HostRadioGnssConfig{m_config.gpsEnabled, m_config.gpsLatDeg,
                                          m_config.gpsLonDeg, 156000, m_config.loraUdpPort},
                      *m_services, radioAudio);
    m_liveCtx.scanWifiNetworks = &HostOsRuntime::HookScanWifi;
    m_liveCtx.connectWifi = &HostOsRuntime::HookConnectWifi;
    if (m_liveCtx.terminal != nullptr)
    {
        m_liveCtx.terminal->SetSshPort(&m_sshPort);
    }
    m_daemonsStarted = lRep.daemonsStarted;
    m_packagesRegistered = lRep.packagesRegistered;
    m_all18Bound = aRep.all18Bound;
    RefreshPowerTelemetry(nowMs);
    sys::detail::PushLiveClockGnss(nowMs, m_storageClock, *m_services, *m_shell);
    m_shell->Render(m_psram->FramebufferPixels());
    return true;
}

void HostOsRuntime::ApplyOobeOverrides(std::uint64_t nowMs) noexcept
{
    if (m_config.resetOobe)
    {
        auto snap = m_shell->BuildSettingsSnapshot();
        snap.oobeCompleted = false;
        m_liveCtx.settingsSaved =
            sys::detail::SavePersistedSettingsSnapshot(m_storageClock, m_liveCtx, snap);
        m_shell->StartOobe(nowMs);
    }
    else if (m_config.skipOobe && m_shell->IsOobeActive())
    {
        auto snap = m_shell->BuildSettingsSnapshot();
        snap.oobeCompleted = true;
        m_shell->ApplyPersistedSettings(snap);
        m_liveCtx.settingsSaved =
            sys::detail::SavePersistedSettingsSnapshot(m_storageClock, m_liveCtx, snap);
        m_shell->ReturnHome();
    }
}

void HostOsRuntime::Shutdown() noexcept
{
    if (m_booted)
    {
        SyncStorage();
    }
    m_bootRunner.Leave();
    m_radioGnss.Stop();
    m_bridgeTransport.Detach();
    m_audioBridge.Detach();
    m_assembly.Destroy();
    if (m_services != nullptr)
    {
        m_services->~TDeckLiveServices();
        m_services = nullptr;
    }
    if (m_shell != nullptr)
    {
        m_shell->~DesktopShell();
        m_shell = nullptr;
    }
    m_sdBackend.Close();
    m_norFlash.Close();
    m_bootFlash.Close();
    host_os_detail::SetActiveHostOs(nullptr);
    m_booted = false;
}

bool HostOsRuntime::RebootInPlace(std::uint64_t nowMs) noexcept
{
    std::array<char, 256U> stateCopy = m_stateDirBuf;
    std::array<char, 256U> sdCopy = m_sdDirBuf;
    std::array<char, 256U> importCopy = m_sdImportDirBuf;
    std::array<char, 128U> bridgeCopy = m_bridgeEndpointBuf;
    std::array<char, 80U> tokenCopy = m_bridgeTokenBuf;
    std::array<char, 64U> spkiCopy = m_bridgeSpkiBuf;
    HostOsConfig saved = m_config;
    saved.resetOobe = false;
    saved.initialMode = HostBootMode::NormalOs;
    saved.stateDir = std::string_view{stateCopy.data()};
    saved.sdDir = std::string_view{sdCopy.data()};
    saved.sdImportDir = std::string_view{importCopy.data()};
    saved.bridgeEndpoint = std::string_view{bridgeCopy.data()};
    saved.bridgeToken = std::string_view{tokenCopy.data()};
    saved.bridgeSpkiPin = std::string_view{spkiCopy.data()};
    this->~HostOsRuntime();
    new (this) HostOsRuntime();
    return Boot(saved, nowMs);
}

} // namespace gbx::simulator
