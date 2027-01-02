/* Layer: Verification — Host ASan/UBSan Integration & Soak Suite (TestWave3IntegrationSoak.cpp) */
#include "SetupEntropy.hpp"
#include "SyntheticGbxPackage.hpp"
#include "TDeckBridgeWire.hpp"
#include "TDeckInputPump.hpp"
#include "TDeckKernelRuntime.hpp"
#include "TDeckLiveServices.hpp"
#include "TDeckPlusCrypto.hpp"
#include "TDeckPowerSupervisor.hpp"
#include "TDeckPsramWorkspace.hpp"
#include "TDeckRuntimeAssembly.hpp"
#include "TDeckStorageClock.hpp"
#include "Wave3SoakMocks.hpp"
#include "WifiScanFixture.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Applications/BookReader/BookStreamSession.hpp"
#include "gbx/Applications/Emulators/GameBoyVm.hpp"
#include "gbx/Applications/FileManager/FileBrowserLiveVfs.hpp"
#include "gbx/Applications/MediaPlayer/MediaLiveAudioBinding.hpp"
#include "gbx/Applications/MeshCommunicator/MeshLiveBinding.hpp"
#include "gbx/Applications/OfflineMaps/GpxTrackBrowser.hpp"
#include "gbx/Applications/OfflineMaps/MapLiveOverlay.hpp"
#include "gbx/Applications/Shell/ShellLiveBindings.hpp"
#include "gbx/Applications/Terminal/TerminalLiveSession.hpp"
#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Bootloader/Esp32S3/BatteryAdcEsp32S3.hpp"
#include "gbx/Bootloader/Esp32S3/FlashStorage.hpp"
#include "gbx/Bootloader/Esp32S3/PowerControlEsp32S3.hpp"
#include "gbx/Bootloader/Esp32S3/SocBringup.hpp"
#include "gbx/Hardware/Realizations/Esp32S3FlashBlockDevice.hpp"
#include "gbx/Kernel/Abi/Core/SystemCallGate.h"
#include "gbx/Kernel/VirtualFileSystem/Fat32FileSystem.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <span>

#if !defined(__XTENSA__)
namespace gbx::bootloader::esp32s3
{
foundation::Status FlashStorage::Init() noexcept
{
    m_initialized = true;
    return foundation::Status::ok();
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
namespace ha = gbx::hardware::abstract;
namespace fnd = gbx::foundation;
namespace net = gbx::api::networking;
namespace pwr = gbx::environment::power_profile_service;
namespace tw = gbx::test_wave3;
namespace ui_apps = gbx::apps::desktop_shell;
namespace vfs = gbx::kernel::virtual_file_system;
constexpr net::MacAddress kGwMac{0x02U, 0xAAU, 0xBBU, 0xCCU, 0xDDU, 0xEEU};
constexpr net::MacAddress kMeMac{0x02U, 0x47U, 0x42U, 0x58U, 0x06U, 0x01U};
constexpr net::Ipv4Address kLanGw{192U, 168U, 1U, 1U}, kLanIp{192U, 168U, 1U, 42U};
constexpr net::Ipv4Address kSrvIp{198U, 244U, 165U, 114U};
constexpr std::size_t kTestFlashBytes = 64U * 4096U;
constexpr auto kTestPsramPoolBytes = 10U * gbx::kernel::memory::PsramPoolManager::kPageSizeBytes;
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
    Check(esp::SocBringup::ConfigureCpuPll240Mhz() && esp::SocBringup::ConfigureExtMemCaches(),
          "PLL 240 MHz + EXTMEM caches");
    sys::SystemPsramWorkspace* ws = sys::InitSystemPsramWorkspace();
    Check(ws != nullptr && sys::IsAddressInSystemPsram(ws->framebuffer.data()) &&
              sys::IsAddressInSystemPsram(ws->shellStorage.data()) &&
              gbx::api::user_interface::tree::WallpaperCache::Instance().HasExternalBuffer(),
          "PSRAM workspace + WallpaperCache");
    sys::KernelRuntimeConfig kCfg{};
    kCfg.psramWorkspace = ws;
    kCfg.psramAppBaseOverride = env.psramPoolMem.data();
    kCfg.psramAppBytesOverride = env.psramPoolMem.size();
    kCfg.minidumpHooks = env.storageClock.MakeMinidumpHooks(env.panicSlot);
    const auto boot = env.kernel.Boot(kCfg);
    Check(boot.is_ok(), "TDeckKernelRuntime booted");
    if (!boot.is_ok())
        return;
    {
        sys::TDeckKernelRuntime other;
        Check(other.Boot(kCfg).code() == fnd::StatusCode::AlreadyExists &&
                  sys::TDeckKernelRuntime::Active() == &env.kernel,
              "Second kernel cannot replace the live interrupt owner");
    }
    const auto ks = env.kernel.QueryStatus();
    Check(ks.vecbaseInstalled && ks.interruptsRouted && ks.psramPoolReady && ks.core1Booted &&
              ks.core1Running && ks.watchdogsArmed,
          "Kernel runtime flags healthy");
    GbxCrashMinidump d{};
    d.struct_size = sizeof(d), d.magic = GBX_CRASH_MINIDUMP_MAGIC,
    d.reason = GBX_FAULT_WATCHDOG_TIMEOUT, d.core_id = 1U, d.instruction_pointer = 0x4200ABCDULL;
    Check(env.kernel.Minidump().RecordWorld0Panic(d, 0xDEADU, 1U, 1U).has_value(), "World0 panic");
    sys::StorageClockConfig sCfg{
        &env.norPort,           &env.rtcPort, nullptr, env.kernel.MakeFlashCoreParkHooks(),
        &env.kernel.Minidump(), false};
    const auto rep = env.storageClock.MountAll(sCfg);
    Check(rep.spi2Ready && rep.flashMounted && rep.flashFormatted && rep.panicHarvested &&
              !rep.sdMounted && env.storageClock.Storage().FlashFileExists("crash/kernel_0.dmp"),
          "/flash formatted, panic harvested, absent /sd non-fatal");
    auto* shell = new (ws->shellStorage.data()) ui_apps::DesktopShell();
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
    Check(env.bootStore.CommitOta(ota).is_ok(), "Seeded PendingVerify OTA slot");
    Check(!env.powerSup.TryConfirmActiveOtaSlot({false, true, true, 0U, 6000ULL}) &&
              !env.powerSup.TryConfirmActiveOtaSlot({true, false, true, 0U, 6000ULL}) &&
              !env.powerSup.TryConfirmActiveOtaSlot({true, true, false, 0U, 6000ULL}) &&
              !env.powerSup.TryConfirmActiveOtaSlot({true, true, true, 1U, 6000ULL}) &&
              !env.powerSup.TryConfirmActiveOtaSlot({true, true, true, 0U, 4999ULL}) &&
              env.powerSup.TryConfirmActiveOtaSlot({true, true, true, 0U, 5000ULL}) &&
              !env.powerSup.TryConfirmActiveOtaSlot({true, true, true, 0U, 9000ULL}),
          "OTA confirm gates and one-shot");
    bl::BootOtaMetadata reloaded{};
    Check(env.bootStore.LoadOta(reloaded) &&
              reloaded.slots[0].health_state == bl::BootSlotHealthState::ConfirmedHealthy,
          "OTA slot persisted as ConfirmedHealthy");
}
#include "TDeckBridgeChecks.hpp"
#include "Wave3PowerChecks.hpp"

#include "TDeckBookMapChecks.hpp"
#include "TDeckBridgeActions.hpp"
#include "TDeckBridgeRecovery.hpp"
#include "TDeckFileChecks.hpp"
#include "TDeckMediaChecks.hpp"
#include "TDeckMeshChecks.hpp"
#include "TDeckOutboxChecks.hpp"
#include "TDeckPeripheralChecks.hpp"
#include "TDeckShellChecks.hpp"
#include "TDeckVaultChecks.hpp"
#include "TDeckWifiChecks.hpp"
void CheckTelemetry(SoakEnv& env, sys::TDeckStorageClock& clock,
                    const ui_apps::LiveTelemetry& sample) noexcept
{
    const auto pool = env.kernel.PsramPool().Stats();
    constexpr auto page = gbx::kernel::memory::PsramPoolManager::kPageSizeBytes;
    Check(sample.psram.totalBytes == env.psramPoolMem.size() &&
              sample.psram.usedBytes == pool.usedPages * page && pool.usedPages > 0U,
          "live PSRAM includes the shell lease but excludes the system workspace");
    Check(!sample.dram.totalBytes, "no invented SRAM on host");
    const auto flash = clock.FlashFs().StatFs();
    const auto sd = clock.SdFs().StatFs();
    Check(flash && sample.flash.totalBytes == flash->totalBytes &&
              sample.flash.usedBytes == flash->totalBytes - flash->freeBytes,
          "live LittleFS capacity");
    Check(sd && sample.sd.totalBytes == sd->totalBytes &&
              sample.sd.usedBytes == sd->totalBytes - sd->freeBytes,
          "live FAT32 capacity");
    Check(sample.boot.slot == 'B' && sample.boot.rollbacks == 23U && sample.boot.pending &&
              !sample.boot.confirmed && sample.boot.lockState == "Locked",
          "live BootMeta and lock state");
}

bl::BootOtaMetadata SeedTelemetry(SoakEnv& env)
{
    auto ota = bl::BootMetadataStore::DefaultOta();
    ota.active_slot = bl::BootSlotId::SlotB;
    ota.slots[1].health_state = bl::BootSlotHealthState::PendingVerify;
    ota.slots[1].image_size_bytes = 4096U;
    ota.slots[1].rollback_counter = 23U;
    auto bcb = bl::BootMetadataStore::DefaultControlBlock();
    bcb.lock_state = bl::BootloaderLockState::ProductionLockdown;
    Check(env.bootStore.CommitOta(ota).is_ok() && env.bootStore.CommitControlBlock(bcb).is_ok(),
          "seed slot B telemetry");
    return ota;
}

void CheckRefresh(sys::TDeckRuntimeAssembly& assembly, sys::TDeckStorageClock& clock,
                  const ui_apps::DesktopShellLiveContext& liveCtx) noexcept
{
    clock.SdFs().Unmount();
    assembly.TickCore0(1000000ULL);
    Check(!liveCtx.telemetry.sd.totalBytes && liveCtx.telemetry.flash.totalBytes,
          "lost SD capacity clears independently of internal flash");
    Check(liveCtx.telemetry.boot.confirmed && !liveCtx.telemetry.boot.pending,
          "OTA status refreshed after confirmation");
}

void CheckHotFrames(SoakEnv& env, sys::TDeckRuntimeAssembly& assembly,
                    const ui_apps::DesktopShellLiveContext& liveCtx) noexcept
{
    const auto reads = env.rtcPort.m_counterReads;
    for (unsigned now = 502; now < 520; ++now)
    {
        assembly.TickCore0(now, false);
    }
    Check(env.rtcPort.m_counterReads == reads && liveCtx.telemetry.boot.pending,
          "hot frames reuse RTC and boot telemetry");
}

void CheckCartridge(SoakEnv& env, sys::TDeckStorageClock& clock, sys::TDeckLiveServices& svc,
                    ui_apps::DesktopShell& shell) noexcept
{
    using namespace ui_apps;
    using gbx::apps::emulators::GameBoyVm;
    const auto pages = env.kernel.PsramPool().Stats().usedPages;
    const auto caller = sys::VfsStorageFileAdapter::SystemCaller();
    auto& fs = clock.Vfs();
    std::array<std::uint8_t, 32768U> rom{};
    rom[0x100] = 0x76;
    rom[0x147] = 3;
    rom[0x149] = 2;
    Check(fs.Mkdir("/sd/roms", caller) && fs.Mkdir("/sd/roms/gb", caller) &&
              fs.WriteFileAtomic("/sd/roms/gb/cave.gb", rom, caller),
          "ROM written to FAT32");
    const auto launch = [&]()
    {
        shell.OpenApp(ActiveAppId::Emulators, 1000);
        shell.SetActiveCursor(2);
        shell.HandleInput({ShellKey::Enter, 0, true}, 1001);
        return shell.ActiveEmulatorCore() == 1 ? shell.ActiveStateAs<GameBoyVm>() : nullptr;
    };
    auto* vm = launch();
    Check(vm && env.kernel.PsramPool().Stats().usedPages > pages, "ROM in PSRAM");
    if (!vm)
        return shell.ReturnHome();
    vm->WriteByte(0, 10);
    vm->WriteByte(0xA000, 71);
    vm->WriteByte(0xC000, 27);
    vm->WriteByte(0xFF26, 128);
    vm->WriteByte(0xFF12, 240);
    vm->WriteByte(0xFF14, 128);
    shell.Tick(1020);
    Check(!svc.AudioOut().is_amplifier_muted() && svc.AudioOut().PendingTxBytes() > 0,
          "APU submitted through T-Deck I2S");
    shell.HandleInput({ShellKey::Char, 'm', true}, 1021);
    Check(svc.AudioOut().is_amplifier_muted(), "hardware mute");
    shell.HandleInput({ShellKey::Char, 's', true}, 1022);
    shell.ReturnHome();
    Check(env.kernel.PsramPool().Stats().usedPages == pages, "ROM lease released");
    vm = launch();
    if (vm)
    {
        vm->WriteByte(0, 10);
        Check(vm->ReadByte(0xA000) == 71, "SRAM reloaded from FAT32");
        shell.HandleInput({ShellKey::Char, 'l', true}, 1040);
    }
    Check(vm && vm->ReadByte(0xC000) == 27, "slot reloaded from FAT32");
    shell.ReturnHome();
}

bool CheckRuntimeBindings(SoakEnv& env, sys::TDeckStorageClock& clock, sys::TDeckLiveServices& svc,
                          sys::SystemPsramWorkspace& ws, sys::TDeckRuntimeAssembly& assembly,
                          ui_apps::DesktopShellLiveContext& liveCtx) noexcept
{
    auto ota = SeedTelemetry(env);
    const auto rep = assembly.Initialize(env.kernel, clock, svc, ws, liveCtx, &env.bootStore);
    if (!rep.psramLayoutOk || !rep.shellBridgeOk || !rep.all18Bound || !liveCtx.persistSettings ||
        !liveCtx.launchGbxPackage || !liveCtx.setUsbMode || !liveCtx.configureBridge)
    {
        Check(false, "PSRAM shell bridge, 18 live bindings and callbacks");
        return false;
    }
    CheckTelemetry(env, clock, liveCtx.telemetry);
    CheckSdBooks(clock, liveCtx);
    CheckSdMaps(clock, liveCtx);
    Check(ota.confirm_active_slot().is_ok() && env.bootStore.CommitOta(ota).is_ok(),
          "persist confirmation after assembly startup");
    const auto* bridge = assembly.BridgeSync();
    const bool restored = rep.bridgeSyncOk && bridge && bridge->HasAuthToken() &&
                          bridge->EndpointText() == "198.244.165.114:8443";
    Check(restored, "Bridge credentials and endpoint restored");
    const auto boot = svc.StartAll(500ULL);
    const bool running = rep.daemonExecReady &&
                         boot.daemonsStarted == sys::TDeckLiveServices::kDaemonCount &&
                         assembly.DaemonExecutor()->Stats().daemonsRunning == 14U;
    Check(running, "14 daemons running");
    return restored && running;
}

std::uint64_t CheckRadioStep(SoakEnv& env, sys::TDeckRuntimeAssembly& assembly) noexcept
{
    Check(assembly.StartRadioCore1(env.kernel), "Radio and capture ready on startup");
    const auto before = assembly.Core1RadioTicks();
    const auto nextHeartbeat = env.kernel.Watchdog().LastHeartbeatMs(1U) + 100U;
    env.kernel.RunCore1Step(nextHeartbeat);
    assembly.TickCore0(600ULL);
    Check(assembly.Core1RadioTicks() == before + 1U, "Core 1 pumped SX1262");
    return nextHeartbeat;
}

void CheckBridgeSession(BridgeWire& wirePeer, ui_apps::DesktopShell& shell,
                        ui_apps::DesktopShellLiveContext& liveCtx, sys::TDeckStorageClock& clock,
                        sys::TDeckLiveServices& svc) noexcept
{
    CheckBridgeAuth(wirePeer);
    CheckStreamBoundaries(wirePeer);
    CheckBridgePulls(wirePeer, liveCtx);
    CheckCommsActions(wirePeer, {shell}, liveCtx, clock);
    CheckSubscriptions(wirePeer, {shell}, liveCtx);
    CheckAiActions(wirePeer, {shell}, liveCtx);
    CheckBridgeCaches(clock);
    CheckBridgeFailures(wirePeer, liveCtx, svc);
    VerifyBridgeRecovery(wirePeer, svc, liveCtx);
    VerifyLeaseRecovery();
    VerifyOutboxRecovery(wirePeer, svc, liveCtx, clock, shell);
}

void TestWave5RuntimeAssembly(SoakEnv& env) noexcept
{
    auto* ws = sys::detail::ResolveSystemPsramWorkspace();
    // A temporary FAT image large enough to exercise the production free-space guard.
    static std::array<std::uint8_t, 2U * 1024U * 1024U> image{};
    tw::MockSdDevice sd{true, image};
    sys::TDeckStorageClock clock(env.rawFlash);
    ui_apps::DesktopShellLiveContext temp{};
    auto snap = SyntheticWifi();
    Check(sys::detail::SavePersistedSettingsSnapshot(env.storageClock, temp, snap),
          "Save Wi-Fi to flash");
    Check(vfs::Fat32FileSystem::FormatVolume(sd, "GBXSD", 1U).is_ok() &&
              clock.MountAll({&env.norPort, &env.rtcPort, &sd, {}, nullptr, true}).sdMounted,
          "Remount flash and FAT");
    sys::TDeckLiveServices svc(env.kernel, clock, *ws);
    auto radio = std::make_unique<hr::Esp32S3WifiBlobBridge>();
    Check(radio->Initialize(hr::BuildDefaultWifiInitConfig()).is_ok(), "Radio init");
    ui_apps::DesktopShellLiveContext liveCtx{};
    sys::TDeckRuntimeAssembly assembly{};
    const auto usedBefore = env.kernel.PsramPool().Stats().usedPages;
    if (!CheckRuntimeBindings(env, clock, svc, *ws, assembly, liveCtx))
        return assembly.Destroy();
    CheckSdFiles(clock, *liveCtx.files, sd);
    auto* shell = new (ws->shellStorage.data()) ui_apps::DesktopShell();
    Check(!assembly.WifiLink(), "No STA before blob attachment");
    svc.SetWifiBlobBridge(radio.get());
    assembly.TickCore0(501U);
    CheckHotFrames(env, assembly, liveCtx);
    Check(assembly.WifiLink() && radio->ConfiguredPassphrase() == snap.wifiPassword.view(),
          "Late STA loads persisted profile");
    shell->BindLiveContext(&liveCtx);
    sys::detail::LoadPersistedSettingsIntoShell(clock, *shell, liveCtx, 500U);
    auto pSnap = shell->BuildSettingsSnapshot();
    Check(pSnap.wifiPassword.size() == 64U && pSnap.wifiSsid.size() == 32U,
          "Full-width flash profile remount");
    Check(pSnap.pins.Enroll("7391", {}), "Enroll live device verifier");
    pSnap.oobeCompleted = true;
    auto* p = liveCtx.hostCtx;
    liveCtx.persistSettings(p, pSnap);
    CheckVerifier(clock, "7391");
    const auto nextHeartbeat = CheckRadioStep(env, assembly);
    CheckShellIntegration(assembly, *shell, *radio, clock);
    sys::detail::LoadPersistedSettingsIntoShell(clock, *shell, liveCtx, 730U);
    VerifySetup(*shell, liveCtx, svc, assembly);
    VerifySavedSetup(*shell, liveCtx, clock);
    CheckVerifier(clock, "2468");
    VerifySerial(*shell, svc, sd);
    CheckCartridge(env, clock, svc, *shell);
    VerifyLaunch(assembly, liveCtx, clock, svc.ImageLoader());
    VerifyMedia(assembly, liveCtx, clock, *shell);
    VerifyMesh(assembly, liveCtx, svc, *shell);
    svc.Outbox().Clear();
    // The refresh tick still uses the wire callback. Keep its owner alive through teardown.
    BridgeWire wirePeer{*assembly.BridgeSync()};
    CheckBridgeSession(wirePeer, *shell, liveCtx, clock, svc);
    VerifyVaultBridge(*shell, liveCtx, svc, clock);
    CheckRefresh(assembly, clock, liveCtx);
    wirePeer.pump.AttachLinkTxCallback(nullptr, nullptr);
    shell->~DesktopShell();
    assembly.Destroy();
    Check(env.kernel.PsramPool().Stats().usedPages == usedBefore, "Assembly releases PSRAM leases");
    Check(!liveCtx.mesh && !liveCtx.launchGbxPackage, "Assembly clears bindings");
    env.kernel.RunCore1Step(nextHeartbeat + 100U);
}
} // namespace
int RunWorld1Lifecycle(int argc, char** argv);
int main(int argc, char** argv)
{
    gbx::tests::SetupEntropy entropy;
    if (argc > 1)
        return RunWorld1Lifecycle(argc, argv);
    auto env = std::make_unique<SoakEnv>();
    TestBootSequencePsram(*env);
    if (!env->kernel.QueryStatus().booted)
        return 1;
    TestDelayedOtaConfirmation(*env);
    TestSoakLiveServices(*env);
    TestWave5UsbPowerImePersistence(*env);
    CheckRadioWithoutMicrophone(*env);
    TestWave5RuntimeAssembly(*env);
    // The power-cut fixture performs a fresh boot using the same global vector table.
    env.reset();
    TestPowerCutSdRoundTrip();
    if (g_failures != 0)
        return (void)std::fprintf(stderr, "TestWave3IntegrationSoak: %d fail\n", g_failures), 1;
    return (void)std::printf("TestWave3IntegrationSoak: ALL CHECKS PASSED\n"), 0;
}
