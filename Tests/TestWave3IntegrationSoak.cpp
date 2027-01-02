/* Layer: Verification — Host ASan/UBSan Integration & Soak Suite (TestWave3IntegrationSoak.cpp) */

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <span>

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
#include "gbx/Applications/BookReader/BookStreamSession.hpp"
#include "gbx/Applications/MediaPlayer/MediaLiveAudioBinding.hpp"
#include "gbx/Applications/MeshCommunicator/MeshLiveBinding.hpp"
#include "gbx/Applications/OfflineMaps/GpxTrackBrowser.hpp"
#include "gbx/Applications/OfflineMaps/MapLiveOverlay.hpp"
#include "gbx/Applications/Terminal/TerminalLiveSession.hpp"
#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Bootloader/Esp32S3/BatteryAdcEsp32S3.hpp"
#include "gbx/Bootloader/Esp32S3/FlashStorage.hpp"
#include "gbx/Bootloader/Esp32S3/PowerControlEsp32S3.hpp"
#include "gbx/Bootloader/Esp32S3/SocBringup.hpp"
#include "gbx/Hardware/Realizations/Esp32S3FlashBlockDevice.hpp"
#include "gbx/Kernel/Abi/Core/SystemCallGate.h"
#include "gbx/Kernel/VirtualFileSystem/Fat32FileSystem.hpp"

#if !defined(__XTENSA__)
namespace gbx::bootloader::esp32s3
{
void FlashStorage::Init() noexcept
{
    m_initialized = true;
} // clang-format off
u32 FlashStorage::TotalBytes() const noexcept { return kInternalFlashTotalBytes; }
u32 FlashStorage::SectorBytes() const noexcept { return kDefaultFlashSectorBytes; }
foundation::Status FlashStorage::Read(u32, u8*, usize) noexcept { return foundation::StatusCode::NotSupported; }
foundation::Status FlashStorage::EraseSector(u32) noexcept { return foundation::StatusCode::NotSupported; }
foundation::Status FlashStorage::Write(u32, const u8*, usize) noexcept { return foundation::StatusCode::NotSupported; } // clang-format on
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
    Check(env.kernel.Boot(kCfg).is_ok(), "TDeckKernelRuntime booted");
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
#include "Wave3PowerChecks.hpp"

#include "TDeckBridgeChecks.hpp"

#include "TDeckBridgeActions.hpp"

#include "TDeckMeshChecks.hpp"
#include "TDeckPeripheralChecks.hpp"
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

void CheckSdBooks(sys::TDeckStorageClock& clock, ui_apps::DesktopShellLiveContext& ctx) noexcept
{
    using namespace gbx::apps;
    std::array<std::uint8_t, 10000> text{};
    text.fill('a');
    text.back() = 'Z';
    // Unsupported files must not consume any of the available book slots.
    for (std::size_t i = 0; i < book_reader::BookLibrarySession::kMaxBooks; ++i)
    {
        fnd::StaticString<40> path{"/sd/books/cover"};
        Check(path.append_unsigned(i) && path.append(".jpg") &&
                  sys::detail::WriteVfsFileHelper(clock, path.view(), std::span{text}.first(1))
                      .is_ok(),
              "FAT cover art fixture");
    }
    Check(sys::detail::WriteVfsFileHelper(clock, "/sd/books/trip.txt", text).is_ok(),
          "FAT book fixture");
    auto& lib = *ctx.books;
    Check(lib.RefreshLibrary().is_ok() && lib.BookCount() == 1,
          "T-Deck catalog finds a book after 24 cover files");
    if (!lib.BookCount())
        return;
    book_reader::BookStreamSession stream{};
    book_reader::BookReaderEngine engine{};
    std::array<std::uint8_t, 640> state{};
    Check(lib.OpenBookAt(0, engine, stream, state).is_ok() && engine.GetPageCount() > 40 &&
              engine.GoToPage(engine.GetPageCount() - 1).is_ok() &&
              engine.GetPageText(engine.GetCurrentPageIndex()).find('Z') != std::string_view::npos,
          "T-Deck book seeks beyond 8 KiB");
    Check(engine.AddBookmark(engine.GetCurrentPageIndex(), "End") &&
              lib.SaveBookmarks(engine, state).is_ok() && engine.PrevPage() &&
              lib.SaveBookmarks(engine, state).is_ok() &&
              lib.OpenBookAt(0, engine, stream, state).is_ok() && engine.GetBookmarkCount() == 1 &&
              engine.GetCurrentPageIndex() + 2 == engine.GetPageCount(),
          "T-Deck checkpoint replacement and reload");
}

void CheckSdMaps(sys::TDeckStorageClock& clock, ui_apps::DesktopShellLiveContext& ctx) noexcept
{
    using namespace gbx::apps;
    auto& maps = *ctx.maps;
    auto& sd = *maps.Storage();
    offline_maps::MapPinStorage pins{};
    offline_maps::MapTileViewer fresh{};
    Check(maps.Viewer().SaveWaypoint("Camp", 23, 42, 14) && pins.Save(sd, maps.Viewer()).is_ok() &&
              pins.Load(sd, fresh).is_ok() && fresh.GetWaypointCount() == 1 &&
              fresh.WaypointAt(0).name == "Camp",
          "FAT pins.json");
    Check(maps.StartGpxRecording("test").is_ok(), "FAT GPX open");
    gbx::api::navigation::GnssFix fix{};
    fix.quality = gbx::api::navigation::FixQuality::Fix3D;
    fix.satellites_used = 8;
    fix.hdop_hundredths = 100;
    fix.coordinate.latitude_e7 = 510123456;
    fix.coordinate.longitude_e7 = -123456;
    maps.IngestGnssFix(fix, 10, false);
    fix.coordinate.latitude_e7 += 50;
    maps.IngestGnssFix(fix, 11, false);
    offline_maps::GpxTrackBrowser browser{};
    offline_maps::GpxTrack track{};
    Check(maps.StopGpxRecording().is_ok() && browser.Refresh(sd).is_ok() && browser.Count() == 1 &&
              browser.Load(sd, 0, track).is_ok() && track.total == 2 &&
              track.points[0].lon == -123456 && track.points[1].lat == 510123506,
          "T-Deck recorded decimal GPX round trip");
    const std::array<std::uint8_t, 640> tile{};
    Check(clock.Vfs().Mkdir("/sd/maps/osm", sys::VfsStorageFileAdapter::SystemCaller()).is_ok() &&
              sys::detail::WriteVfsFileHelper(clock, "/sd/maps/osm/14/1_2.gbt", tile).is_ok() &&
              offline_maps::TileCacheBytes(sd).value_or(0) == tile.size(),
          "FAT nested tile size");
}

void TestWave5RuntimeAssembly(SoakEnv& env) noexcept
{
    auto* ws = sys::detail::ResolveSystemPsramWorkspace();
    tw::MockSdDevice sd{true};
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
    auto& st = clock.Settings().Store();
    const auto sc = gbx::environment::settings_broker_service::SettingsScope::System;
    ui_apps::DesktopShellLiveContext liveCtx{};
    sys::TDeckRuntimeAssembly assembly{};
    auto ota = SeedTelemetry(env);
    const auto rep = assembly.Initialize(env.kernel, clock, svc, *ws, liveCtx, &env.bootStore);
    CheckTelemetry(env, clock, liveCtx.telemetry);
    CheckSdBooks(clock, liveCtx);
    CheckSdMaps(clock, liveCtx);
    Check(ota.confirm_active_slot().is_ok() && env.bootStore.CommitOta(ota).is_ok(),
          "persist confirmation after assembly startup");
    Check(assembly.BridgeSync()->HasAuthToken() && rep.psramLayoutOk && rep.bridgeSyncOk &&
              rep.daemonExecReady && rep.shellBridgeOk && rep.all18Bound &&
              liveCtx.persistSettings && liveCtx.launchGbxPackage && liveCtx.setUsbMode &&
              liveCtx.configureBridge &&
              assembly.BridgeSync()->EndpointText() == "198.244.165.114:8443" &&
              svc.StartAll(500ULL).daemonsStarted == sys::TDeckLiveServices::kDaemonCount &&
              assembly.DaemonExecutor()->Stats().daemonsRunning == 14U,
          "Assembly 18 bindings + 14 daemons + 198.244.165.114:8443");
    auto* shell = new (ws->shellStorage.data()) ui_apps::DesktopShell();
    Check(!assembly.WifiLink(), "No STA before blob attachment");
    svc.SetWifiBlobBridge(radio.get());
    assembly.TickCore0(501U);
    Check(assembly.WifiLink() && radio->ConfiguredPassphrase() == snap.wifiPassword.view(),
          "Late STA loads persisted profile");
    shell->BindLiveContext(&liveCtx);
    sys::detail::LoadPersistedSettingsIntoShell(clock, *shell, liveCtx, 500U);
    auto pSnap = shell->BuildSettingsSnapshot();
    Check(pSnap.wifiPassword.size() == 64U && pSnap.wifiSsid.size() == 32U,
          "Full-width flash profile remount");
    (void)pSnap.unlockPin.assign("7391");
    pSnap.oobeCompleted = true;
    auto* p = liveCtx.hostCtx;
    liveCtx.persistSettings(p, pSnap);
    Check(st.Get(sc, "sys.oobe_done").has_value() && *st.Get(sc, "sys.oobe_done") == "1" &&
              st.Get(sc, "auth.unlock_pin").has_value() && *st.Get(sc, "auth.unlock_pin") == "7391",
          "OOBE+PIN");
    (void)assembly.StartRadioCore1(env.kernel);
    const std::uint32_t before = assembly.Core1RadioTicks();
    env.kernel.RunCore1Step(600ULL);
    assembly.TickCore0(600ULL);
    Check(assembly.Core1RadioTicks() == before + 1U, "Core 1 pumped SX1262");
    VerifyWifiLinkEndToEnd(assembly, *radio);
    VerifyReconnect(assembly, liveCtx, *radio, clock);
    sys::detail::LoadPersistedSettingsIntoShell(clock, *shell, liveCtx, 730U);
    VerifySetup(*shell, liveCtx, svc, assembly);
    VerifySerial(*shell, svc, sd);
    VerifyLaunch(assembly, liveCtx, clock);
    VerifyAudio(assembly, liveCtx, clock);
    VerifyMesh(assembly, liveCtx, svc, *shell);
    svc.Outbox().Clear();
    BridgeWire wirePeer{*assembly.BridgeSync()};
    CheckBridgeAuth(wirePeer);
    CheckStreamBoundaries(wirePeer);
    CheckBridgePulls(wirePeer, liveCtx);
    CheckCommsActions(wirePeer, {*shell}, liveCtx, clock);
    CheckSubscriptions(wirePeer, {*shell}, liveCtx);
    CheckAiActions(wirePeer, {*shell}, liveCtx);
    CheckBridgeCaches(clock);
    CheckBridgeFailures(wirePeer, liveCtx, svc);
    CheckRefresh(assembly, clock, liveCtx);
    shell->~DesktopShell();
    assembly.Destroy();
    Check(!liveCtx.mesh && !liveCtx.launchGbxPackage, "Assembly clears bindings");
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
        return (void)std::fprintf(stderr, "TestWave3IntegrationSoak: %d fail\n", g_failures), 1;
    }
    return (void)std::printf("TestWave3IntegrationSoak: ALL CHECKS PASSED\n"), 0;
}
