/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Verification — Host ASan/UBSan Integration & Soak Suite
 * Module: TestWave3IntegrationSoak
 * File:   TestWave3IntegrationSoak.cpp
 *
 * Stage 7 production integration & accelerated 72-hour soak suite exercising
 * `SystemImage/` end-to-end: boot sequence, 1 MiB PSRAM carve-out, delayed
 * OTA confirm, 72h soak, power-cut atomicity, panic harvest, 3.30 V flush,
 * and live 14-daemon / IME / radio / audio / GNSS / USB orchestration.
 */

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <span>

#include "TDeckInputPump.hpp"
#include "TDeckKernelRuntime.hpp"
#include "TDeckLiveServices.hpp"
#include "TDeckPlusCrypto.hpp"
#include "TDeckPowerSupervisor.hpp"
#include "TDeckPsramWorkspace.hpp"
#include "TDeckRuntimeAssembly.hpp"
#include "TDeckStorageClock.hpp"
#include "Wave3SoakMocks.hpp"
#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Bootloader/Esp32S3/BatteryAdcEsp32S3.hpp"
#include "gbx/Bootloader/Esp32S3/FlashStorage.hpp"
#include "gbx/Bootloader/Esp32S3/PowerControlEsp32S3.hpp"
#include "gbx/Bootloader/Esp32S3/SocBringup.hpp"
#include "gbx/Hardware/Realizations/Esp32S3FlashBlockDevice.hpp"
#include "gbx/Kernel/VirtualFileSystem/Fat32FileSystem.hpp"

#if !defined(__XTENSA__)
namespace gbx::bootloader::esp32s3
{
void FlashStorage::Init() noexcept
{
    m_initialized = true;
}
u32 FlashStorage::TotalBytes() const noexcept
{
    return kInternalFlashTotalBytes;
}
u32 FlashStorage::SectorBytes() const noexcept
{
    return kDefaultFlashSectorBytes;
}
foundation::Status FlashStorage::Read(u32, u8*, usize) noexcept
{
    return foundation::StatusCode::NotSupported;
}
foundation::Status FlashStorage::EraseSector(u32) noexcept
{
    return foundation::StatusCode::NotSupported;
}
foundation::Status FlashStorage::Write(u32, const u8*, usize) noexcept
{
    return foundation::StatusCode::NotSupported;
}
} // namespace gbx::bootloader::esp32s3
#endif

namespace
{

namespace sys = gbx::system_image;
namespace bl = gbx::bootloader;
namespace esp = gbx::bootloader::esp32s3;
namespace hr = gbx::hardware::realizations;
namespace pwr = gbx::environment::power_profile_service;
namespace tw = gbx::test_wave3;

constexpr std::size_t kTestFlashBytes = 64U * 4096U;
constexpr std::size_t kTestPsramPoolBytes = 8U * 65536U;

int g_failures = 0;

void Check(bool cond, const char* msg) noexcept
{
    if (!cond)
    {
        (void)std::fprintf(stderr, "[FAIL] %s\n", msg);
        ++g_failures;
    }
}
struct SoakEnv
{
    std::array<std::uint8_t, kTestFlashBytes> flashMem{};
    std::array<std::uint8_t, kTestPsramPoolBytes> psramPoolMem{};
    std::array<std::uint8_t, gbx::kernel::core::kPanicSlotBytes> panicSlot{};
    hr::MemoryNorFlashPort norPort{flashMem, 4096U, 0x520000U};
    tw::MockRtcPort rtcPort{};
    tw::MockBootFlash bootFlash{};
    bl::BootMetadataStore bootStore{bootFlash};
    esp::FlashStorage rawFlash{false};
    sys::TDeckKernelRuntime kernel{};
    sys::TDeckStorageClock storageClock{rawFlash};
    sys::TDeckPowerSupervisor powerSup{esp::PowerControlEsp32S3::Instance(),
                                       esp::BatteryAdcEsp32S3::Instance(), bootStore, storageClock};

    SoakEnv() noexcept { norPort.ResetErased(); }
};

void TestBootSequencePsram(SoakEnv& env) noexcept
{
    esp::SocBringup::ResetHostState();
    esp::PowerControlEsp32S3::Instance().ResetHostState();
    esp::BatteryAdcEsp32S3::Instance().ResetHostState();
    esp::SocBringup::SetHostMockPsramBytes(8U * 1024U * 1024U);

    Check(esp::SocBringup::ConfigureCpuPll240Mhz(), "PLL 240 MHz configured");
    Check(esp::SocBringup::ConfigureExtMemCaches(), "EXTMEM caches + linear PSRAM mapped");

    sys::SystemPsramWorkspace* ws = sys::InitSystemPsramWorkspace();
    Check(ws != nullptr && sys::IsAddressInSystemPsram(ws->framebuffer.data()) &&
              sys::IsAddressInSystemPsram(ws->shellStorage.data()),
          "SystemPsramWorkspace initialized inside carve-out");
    Check(gbx::api::user_interface::tree::WallpaperCache::Instance().HasExternalBuffer(),
          "WallpaperCache attached to PSRAM wallpaperBuf");

    sys::KernelRuntimeConfig kCfg{};
    kCfg.psramWorkspace = ws;
    kCfg.psramAppBaseOverride = env.psramPoolMem.data();
    kCfg.psramAppBytesOverride = env.psramPoolMem.size();
    kCfg.minidumpHooks = env.storageClock.MakeMinidumpHooks(env.panicSlot);
    Check(env.kernel.Boot(kCfg).is_ok(), "TDeckKernelRuntime booted");
    const auto ks = env.kernel.QueryStatus();
    Check(ks.vecbaseInstalled && ks.interruptsRouted && ks.psramPoolReady && ks.core1Booted &&
              ks.core1Running && ks.watchdogsArmed,
          "Kernel runtime flags healthy");

    GbxCrashMinidump panicDump{};
    panicDump.struct_size = sizeof(GbxCrashMinidump);
    panicDump.magic = GBX_CRASH_MINIDUMP_MAGIC;
    panicDump.reason = GBX_FAULT_WATCHDOG_TIMEOUT;
    panicDump.core_id = 1U;
    panicDump.instruction_pointer = 0x4200ABCDULL;
    Check(env.kernel.Minidump().RecordWorld0Panic(panicDump, 0xDEADU, 1U, 1U).has_value(),
          "Pending World0 panic recorded into RTC slot");

    sys::StorageClockConfig sCfg{};
    sCfg.flashPortOverride = &env.norPort;
    sCfg.rtcPortOverride = &env.rtcPort;
    sCfg.flashParkHooks = env.kernel.MakeFlashCoreParkHooks();
    sCfg.minidumpWriter = &env.kernel.Minidump();
    sCfg.probeSdCard = false;
    const auto rep = env.storageClock.MountAll(sCfg);
    Check(rep.spi2Ready && rep.flashMounted && rep.flashFormatted && rep.panicHarvested &&
              !rep.sdMounted,
          "/flash formatted, panic harvested, absent /sd non-fatal");
    Check(env.storageClock.Storage().FlashFileExists("crash/kernel_0.dmp"),
          "Harvested panic file exists in /flash/crash/kernel_0.dmp");
    auto* shell = new (ws->shellStorage.data()) gbx::apps::desktop_shell::DesktopShell();
    shell->Render(ws->FramebufferPixels());
    shell->~DesktopShell();
}
void TestDelayedOtaConfirmation(SoakEnv& env) noexcept
{
    bl::BootOtaMetadata ota = bl::BootMetadataStore::DefaultOta();
    ota.active_slot = bl::BootSlotId::SlotA;
    ota.slots[0].health_state = bl::BootSlotHealthState::PendingVerify;
    ota.slots[0].remaining_boot_attempts = 3U;
    ota.slots[0].image_size_bytes = 65536U;
    Check(env.bootStore.CommitOta(ota).is_ok(), "Seeded unconfirmed PendingVerify OTA slot");

    Check(!env.powerSup.TryConfirmActiveOtaSlot({false, true, true, 0U, 6000ULL}),
          "Blocked: Core 1 off");
    Check(!env.powerSup.TryConfirmActiveOtaSlot({true, false, true, 0U, 6000ULL}),
          "Blocked: /flash unmounted");
    Check(!env.powerSup.TryConfirmActiveOtaSlot({true, true, false, 0U, 6000ULL}),
          "Blocked: first frame failed");
    Check(!env.powerSup.TryConfirmActiveOtaSlot({true, true, true, 1U, 6000ULL}),
          "Blocked: frame timeout > 0");
    Check(!env.powerSup.TryConfirmActiveOtaSlot({true, true, true, 0U, 4999ULL}),
          "Blocked: uptime < 5000 ms");
    Check(env.powerSup.TryConfirmActiveOtaSlot({true, true, true, 0U, 5000ULL}),
          "Confirmed at 5000 ms uptime");
    Check(!env.powerSup.TryConfirmActiveOtaSlot({true, true, true, 0U, 9000ULL}),
          "Strictly one-shot");

    bl::BootOtaMetadata reloaded{};
    Check(env.bootStore.LoadOta(reloaded) &&
              reloaded.slots[0].health_state == bl::BootSlotHealthState::ConfirmedHealthy,
          "OTA slot persisted as ConfirmedHealthy");
}
void TestSoakLiveServices(SoakEnv& env) noexcept
{
    sys::SystemPsramWorkspace* ws = sys::detail::ResolveSystemPsramWorkspace();
    sys::TDeckLiveServices services(env.kernel, env.storageClock, *ws);
    const auto lRep = services.StartAll(5000ULL);
    Check(lRep.daemonsStarted == sys::TDeckLiveServices::kDaemonCount, "14 daemons booted");
    Check(lRep.xipMmuReady && lRep.meshReady && lRep.audioReady && lRep.gnssReady && lRep.usbReady,
          "XIP MMU, Mesh, Audio, GNSS, USB initialized");

    Check(env.storageClock.Settings().SetTheme("daylight").is_ok() &&
              env.storageClock.Settings().SetLanguage("ru").is_ok() &&
              env.storageClock.Settings().SaveFlashState(env.storageClock.Storage()).is_ok(),
          "Saved theme/locale settings to /flash");
    Check(env.storageClock.Clock()
                  .SetManualUtcSeconds(1767225600LL, &env.storageClock.RtcAdapter())
                  .is_ok() &&
              env.storageClock.Clock().AddAlarm(7U, 30U, 0x7FU, "Wake").has_value() &&
              env.storageClock.NowLocal().year == 2026,
          "WallClock restored real year 2026 with alarm");
    services.Ime().ToggleLayout();
    Check(services.Ime().ActiveLayout() == gbx::api::input::KeyboardLayoutId::RussianJcuken,
          "IME toggled to Russian JCUKEN");

    std::array<std::uint8_t, 512U> dumpBuf{};
    gbx::kernel::core::FaultRecord fault{};
    fault.processId = 42U;
    fault.reason = GBX_FAULT_MEMORY_PROTECTION_VIOLATION;
    fault.instructionPointer = 0x42400100ULL;
    Check(env.kernel.HandleWorld1Fault(fault, "test_app", dumpBuf).has_value(),
          "World1 fault contained and Tier-1 minidump written");
    env.powerSup.Initialize();
    std::uint64_t nowMs = 10000ULL;
    for (int hour = 0; hour < 72; ++hour)
    {
        nowMs += 3600000ULL;
        env.rtcPort.m_nowUs = nowMs * 1000ULL;
        const std::uint64_t hbBefore = env.kernel.Watchdog().LastHeartbeatMs(1U);
        env.kernel.RunCore1Step(nowMs);
        Check(env.kernel.Watchdog().LastHeartbeatMs(1U) >= hbBefore &&
                  env.kernel.Watchdog().LastHeartbeatMs(1U) == nowMs,
              "Core 1 self-fed watchdog heartbeat");
        Check(env.kernel.FeedCore0Watchdog(nowMs).is_ok() &&
                  env.kernel.CheckWatchdogs(nowMs).is_ok(),
              "Soak WDT health");
        services.TickAll(nowMs);
        env.powerSup.SetWakeLock(sys::WakeLockFlag::WifiBurst, (hour % 6) == 0);
        pwr::PowerTargetState st =
            env.powerSup.Evaluate({nowMs, 10000ULL, pwr::PowerProfileKind::BatterySaver, false,
                                   false, false, false, 3900U, 72U, false});
        st.enterLightSleep = true;
        st.lightSleepSliceMs = 60000U;
        (void)env.powerSup.TryEnterLightSleep(st);
    }
    Check(env.powerSup.LightSleepInhibitedCount() >= 12U &&
              env.powerSup.LightSleepAttempts() >= 50U &&
              env.kernel.QueryStatus().watchdogTrips == 0U && services.WifiOsi().LeakCount() == 0U,
          "72h soak: WakeLock, Light Sleep, 0 WDT trips, 0 OSI leaks");

    esp::BatteryAdcEsp32S3::Instance().Init();
    esp::BatteryAdcEsp32S3::Instance().InjectHostSampleMv(3200U);
    for (int i = 0; i < 8; ++i)
    {
        (void)esp::BatteryAdcEsp32S3::Instance().Sample();
    }
    Check(env.powerSup.PreCutoffFlushCount() >= 1U,
          "3.30 V battery cutoff invoked SyncAllMounted() flush");
}
void TestPowerCutSdRoundTrip() noexcept
{
    std::array<std::uint8_t, kTestFlashBytes> mem{};
    hr::MemoryNorFlashPort port{mem, 4096U, 0x520000U};
    port.ResetErased();
    esp::FlashStorage rawFlash{false};
    sys::TDeckStorageClock sc{rawFlash};
    tw::MockSdDevice sdDev{true};
    Check(
        gbx::kernel::virtual_file_system::Fat32FileSystem::FormatVolume(sdDev, "GBXSD", 1U).is_ok(),
        "Formatted mock FAT32 SD");

    sys::StorageClockConfig cfg{};
    cfg.flashPortOverride = &port;
    cfg.sdDeviceOverride = &sdDev;
    cfg.probeSdCard = true;
    const auto rep = sc.MountAll(cfg);
    Check(rep.flashMounted && rep.sdMounted, "Both /flash and /sd mounted cleanly");

    const std::string_view v1 = "version=1;theme=obsidian";
    Check(sc.Storage()
              .WriteFlashAtomic("cfg.txt",
                                {reinterpret_cast<const std::uint8_t*>(v1.data()), v1.size()})
              .is_ok(),
          "Committed baseline /flash/cfg.txt");
    port.ArmPowerCutAfterOps(1U);
    const std::string_view v2 = "version=2;corrupt_if_partial";
    const auto cutSt = sc.Storage().WriteFlashAtomic(
        "cfg.txt", {reinterpret_cast<const std::uint8_t*>(v2.data()), v2.size()});
    Check(!cutSt.is_ok() && port.WasPowerCutTriggered(), "Power cut triggered mid-write");
    port.ClearPowerCut();

    const std::string_view note = "Hello Gearbox6 Wave3 SD";
    Check(sc.Settings().SaveNote(sc.Storage(), "note.txt", note).is_ok(), "Saved note to /sd");
    std::array<std::uint8_t, 64U> readBuf{};
    const auto rd = sc.Settings().LoadNote(sc.Storage(), "note.txt", readBuf);
    Check(rd.has_value() && rd.value() == note.size() &&
              std::memcmp(readBuf.data(), note.data(), note.size()) == 0,
          "Read back intact note from /sd");

    // Verify real VfsRouter::ReadDir package scanning & USB-MSC /sd LUN binding.
    Check(sc.Storage().EnsureFlashDirectory("apps").is_ok(), "Created /flash/apps dir");
    std::array<std::uint8_t, 128U> appBin{};
    appBin.fill(0x5AU);
    Check(sc.Storage().WriteFlashAtomic("apps/demo.gbx", appBin).is_ok(),
          "Wrote /flash/apps/demo.gbx");
    sys::SystemPsramWorkspace* ws = sys::detail::ResolveSystemPsramWorkspace();
    std::array<std::uint8_t, 8U * 65536U> poolMem{};
    sys::TDeckKernelRuntime kRuntime{};
    sys::KernelRuntimeConfig kCfg{poolMem.data(), poolMem.size(), ws, 5000U, 0ULL, false, {}};
    Check(kRuntime.Boot(kCfg).is_ok(), "Booted local kernel for package scan");
    sys::TDeckLiveServices svc(kRuntime, sc, *ws);
    Check(svc.StartAll(0ULL).packagesRegistered >= 1U,
          "ScanPackages discovered real /flash/apps/demo.gbx via VfsRouter::ReadDir");
    Check(svc.EnableUsbMassStorageSd().is_ok(), "Bound mounted /sd device to USB-MSC LUN");
}
void TestWave5UsbPowerImePersistence(SoakEnv& env) noexcept
{
    sys::SystemPsramWorkspace* ws = sys::detail::ResolveSystemPsramWorkspace();
    tw::MockSdDevice sdDev{true};
    Check(
        gbx::kernel::virtual_file_system::Fat32FileSystem::FormatVolume(sdDev, "GBXSD", 1U).is_ok(),
        "Formatted mock SD for Wave 5");
    sys::TDeckLiveServices svc(env.kernel, env.storageClock, *ws);
    Check(svc.StartAll(0ULL).usbReady, "Wave 5 services started");
    auto& usb = svc.Usb();
    gbx::hardware::abstract::UsbMassStorageLunBinding lun{&sdDev, false, 1U};
    Check(usb.configure_mode(gbx::hardware::abstract::UsbDeviceMode::MassStorageBlockBridge, &lun)
              .is_ok(),
          "Wave 5 MSC LUN attached");
    std::array<std::uint8_t, 128U> resp{};
    std::size_t rLen = 0U;
    bool stall = false;
    const std::array<std::uint8_t, 8U> getCfg{0x80U, 0x06U, 0x00U, 0x02U, 0U, 0U, 0xFFU, 0U};
    const std::array<std::uint8_t, 8U> setAddr{0x00U, 0x05U, 7U, 0U, 0U, 0U, 0U, 0U};
    const std::array<std::uint8_t, 8U> setCfg{0x00U, 0x09U, 1U, 0U, 0U, 0U, 0U, 0U};
    const std::array<std::uint8_t, 8U> maxLun{0xA1U, 0xFEU, 0U, 0U, 0U, 0U, 1U, 0U};
    Check(usb.ProcessEp0Setup(getCfg, resp, rLen, stall) && !stall && rLen == 32U &&
              usb.ProcessEp0Setup(setAddr, resp, rLen, stall) && usb.DeviceAddress() == 7U &&
              usb.ProcessEp0Setup(setCfg, resp, rLen, stall) && usb.IsConfigured() &&
              usb.ProcessEp0Setup(maxLun, resp, rLen, stall) && rLen == 1U && resp[0] == 0U,
          "DWC2 EP0 MSC enumeration and GET_MAX_LUN succeeded");
    std::array<std::uint8_t, 31U> cbw{};
    gbx::foundation::write_little_endian_u32(cbw.data(), 0x43425355U);
    gbx::foundation::write_little_endian_u32(cbw.data() + 4U, 0x1234U);
    gbx::foundation::write_little_endian_u32(cbw.data() + 8U, 36U);
    cbw[12] = 0x80U;
    cbw[14] = 6U;
    cbw[15] = 0x12U;
    cbw[19] = 36U;
    std::array<std::uint8_t, 64U> bulkIn{};
    Check(usb.FeedMscBulkOut(cbw).is_ok() && usb.DrainMscBulkIn(bulkIn) == 36U &&
              std::memcmp(bulkIn.data() + 8U, "GBXOS", 5U) == 0 &&
              usb.DrainMscBulkIn(bulkIn) == 13U && bulkIn[12] == 0U,
          "DWC2 MSC BOT INQUIRY + CSW round-trip succeeded");
    Check(usb.configure_mode(gbx::hardware::abstract::UsbDeviceMode::CdcAcmSerial).is_ok() &&
              usb.ProcessEp0Setup(getCfg, resp, rLen, stall) && rLen == 67U &&
              usb.configure_mode(
                     gbx::hardware::abstract::UsbDeviceMode::CompositeConsoleMassStorage, &lun)
                  .is_ok() &&
              usb.BuildConfigurationDescriptor(resp) == 98U && resp[66] == 1U && resp[67] == 2U,
          "CDC-ACM (67 B) and Composite (98 B, Union 1/2) descriptors verified");
    std::uint32_t hits = 0U;
    env.kernel.SetCore1WorkCallback([](std::uint64_t, void* ctx) noexcept
                                    { ++(*static_cast<std::uint32_t*>(ctx)); }, &hits);
    env.kernel.RunCore1Step(100ULL);
    Check(hits == 1U && env.kernel.ParkCore1ForSleep().is_ok() &&
              env.kernel.IsCore1ParkedForSleep(),
          "Core 1 work callback and sleep park OK");
    env.kernel.RunCore1Step(101ULL);
    env.kernel.ResumeCore1AfterSleep();
    Check(hits == 1U && !env.kernel.IsCore1ParkedForSleep(), "Core 1 skipped while sleep-parked");
    auto* shell = new (ws->shellStorage.data()) gbx::apps::desktop_shell::DesktopShell();
    gbx::apps::desktop_shell::DesktopShellLiveContext liveCtx{};
    gbx::apps::desktop_shell::LiveSettingsSnapshot snap{};
    (void)snap.theme.assign("daylight");
    (void)snap.language.assign("ru");
    (void)snap.unlockPin.assign("4242");
    (void)snap.bridgeHost.assign("198.244.165.114:8443");
    snap.oobeCompleted = true;
    sys::detail::SavePersistedSettingsSnapshot(env.storageClock, liveCtx, snap);
    sys::detail::LoadPersistedSettingsIntoShell(env.storageClock, *shell, liveCtx, 100ULL);
    Check(shell->CurrentLocale() == gbx::apps::desktop_shell::DesktopShell::Locale::Russian &&
              !shell->IsOobeActive() &&
              liveCtx.bridgeStatus.endpoint.view() == "198.244.165.114:8443",
          "Settings, OOBE, and bridge host persisted and restored");
    sys::detail::PushLiveClockGnss(env.storageClock, svc, *shell);
    sys::detail::RouteKeyboardByteThroughIme('q', svc, *shell, 200ULL);
    Check(svc.KeyboardBacklight().IsLit(), "IME route lit keyboard backlight");
    sys::detail::WipeFlashSecrets(env.storageClock, liveCtx);
    Check(env.storageClock.Settings().Store().Count() == 0U &&
              liveCtx.bridgeStatus.endpoint.view().empty(),
          "PanicWipe cleared settings store and bridge endpoint");
    shell->~DesktopShell();
}

void TestWave5RuntimeAssembly(SoakEnv& env) noexcept
{
    sys::SystemPsramWorkspace* ws = sys::detail::ResolveSystemPsramWorkspace();
    sys::TDeckLiveServices svc(env.kernel, env.storageClock, *ws);
    gbx::apps::desktop_shell::DesktopShellLiveContext liveCtx{};
    sys::TDeckRuntimeAssembly assembly{};
    const auto rep = assembly.Initialize(env.kernel, env.storageClock, svc, *ws, liveCtx);
    Check(rep.psramLayoutOk && rep.bridgeSyncOk && rep.daemonExecReady && rep.shellBridgeOk &&
              rep.all18Bound,
          "TDeckRuntimeAssembly wired all 18 live bindings in disjoint PSRAM");
    Check(liveCtx.persistSettings != nullptr && liveCtx.launchGbxPackage != nullptr &&
              liveCtx.setUsbMode != nullptr && liveCtx.configureBridge != nullptr &&
              liveCtx.bridgeStatus.endpoint.view() == "198.244.165.114:8443" &&
              assembly.BridgeSync()->EndpointText() == "198.244.165.114:8443",
          "Shell callbacks and default 198.244.165.114:8443 endpoint live");
    Check(svc.StartAll(500ULL).daemonsStarted == sys::TDeckLiveServices::kDaemonCount &&
              assembly.DaemonExecutor()->Stats().daemonsRunning == 14U,
          "TDeckDaemonExecutor started all 14 daemons");
    gbx::apps::desktop_shell::LiveSettingsSnapshot pSnap{};
    (void)pSnap.unlockPin.assign("7391");
    pSnap.oobeCompleted = true;
    liveCtx.persistSettings(liveCtx.hostCtx, pSnap);
    const auto& st = env.storageClock.Settings().Store();
    const auto sc = gbx::environment::settings_broker_service::SettingsScope::System;
    Check(st.Get(sc, "sys.oobe_done").has_value() && st.Get(sc, "sys.oobe_done").value() == "1" &&
              st.Get(sc, "auth.unlock_pin").has_value() &&
              st.Get(sc, "auth.unlock_pin").value() == "7391",
          "ShellBridge persistSettings saved OOBE and unlock PIN");
    (void)assembly.StartRadioCore1(env.kernel);
    const std::uint32_t before = assembly.Core1RadioTicks();
    env.kernel.RunCore1Step(600ULL);
    assembly.TickCore0(600ULL);
    Check(assembly.Core1RadioTicks() == before + 1U, "Core 1 pumped SX1262 radio callback");
    assembly.Destroy();
    env.kernel.RunCore1Step(700ULL);
}
} // namespace

int main()
{
    auto env = std::make_unique<SoakEnv>();
    TestBootSequencePsram(*env);
    TestDelayedOtaConfirmation(*env);
    TestSoakLiveServices(*env);
    TestPowerCutSdRoundTrip();
    TestWave5UsbPowerImePersistence(*env);
    TestWave5RuntimeAssembly(*env);
    if (g_failures != 0)
    {
        (void)std::fprintf(stderr, "TestWave3IntegrationSoak: %d failure(s)\n", g_failures);
        return 1;
    }
    (void)std::printf("TestWave3IntegrationSoak: ALL CHECKS PASSED\n");
    return 0;
}
