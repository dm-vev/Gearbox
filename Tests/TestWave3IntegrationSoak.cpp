/* Layer: Verification — Host ASan/UBSan Integration & Soak Suite (TestWave3IntegrationSoak.cpp) */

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
void TestSoakLiveServices(SoakEnv& env) noexcept
{
    auto* ws = sys::detail::ResolveSystemPsramWorkspace();
    sys::TDeckLiveServices services(env.kernel, env.storageClock, *ws);
    const auto lRep = services.StartAll(5000ULL);
    Check(lRep.daemonsStarted == sys::TDeckLiveServices::kDaemonCount && lRep.xipMmuReady &&
              lRep.meshReady && lRep.audioReady && lRep.gnssReady && lRep.usbReady,
          "14 daemons + subsystems ready");
    auto& sets = env.storageClock.Settings();
    auto& clk = env.storageClock.Clock();
    Check(sets.SetTheme("daylight").is_ok() && sets.SetLanguage("ru").is_ok() &&
              sets.SaveFlashState(env.storageClock.Storage()).is_ok() &&
              clk.SetManualUtcSeconds(1767225600LL, &env.storageClock.RtcAdapter()).is_ok() &&
              clk.AddAlarm(7U, 30U, 0x7FU, "Wake").has_value() &&
              env.storageClock.NowLocal().year == 2026,
          "Saved settings + WallClock 2026");
    services.Ime().ToggleLayout();
    Check(services.Ime().ActiveLayout() == gbx::api::input::KeyboardLayoutId::RussianJcuken,
          "IME JCUKEN");
    std::array<std::uint8_t, 512U> dumpBuf{};
    gbx::kernel::core::FaultRecord fault{};
    fault.processId = 42U, fault.reason = GBX_FAULT_MEMORY_PROTECTION_VIOLATION,
    fault.instructionPointer = 0x42400100ULL;
    Check(env.kernel.HandleWorld1Fault(fault, "test_app", dumpBuf).has_value(), "World1 fault");
    env.powerSup.Initialize();
    std::uint64_t nowMs = 10000ULL;
    for (int hour = 0; hour < 72; ++hour)
    {
        nowMs += 3600000ULL;
        env.rtcPort.m_nowUs = nowMs * 1000ULL;
        const std::uint64_t hbBefore = env.kernel.Watchdog().LastHeartbeatMs(1U);
        env.kernel.RunCore1Step(nowMs);
        Check(env.kernel.Watchdog().LastHeartbeatMs(1U) >= hbBefore &&
                  env.kernel.Watchdog().LastHeartbeatMs(1U) == nowMs &&
                  env.kernel.FeedCore0Watchdog(nowMs).is_ok() &&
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
          "72h soak: WakeLock, Light Sleep, 0 WDT, 0 leaks");
    esp::BatteryAdcEsp32S3::Instance().Init();
    esp::BatteryAdcEsp32S3::Instance().InjectHostSampleMv(3200U);
    for (int i = 0; i < 8; ++i)
    {
        (void)esp::BatteryAdcEsp32S3::Instance().Sample();
    }
    Check(env.powerSup.PreCutoffFlushCount() >= 1U, "3.30 V cutoff flushed mounted FS");
}
void TestPowerCutSdRoundTrip() noexcept
{
    std::array<std::uint8_t, kTestFlashBytes> mem{};
    hr::MemoryNorFlashPort port{mem, 4096U, 0x520000U};
    port.ResetErased();
    esp::FlashStorage rawFlash{false};
    sys::TDeckStorageClock sc{rawFlash};
    tw::MockSdDevice sdDev{true};
    Check(vfs::Fat32FileSystem::FormatVolume(sdDev, "GBXSD", 1U).is_ok(), "Formatted FAT32 SD");
    const auto rep = sc.MountAll({&port, nullptr, &sdDev, {}, nullptr, true});
    auto asBytes = [](std::string_view s) noexcept
    {
        return std::span<const std::uint8_t>{reinterpret_cast<const std::uint8_t*>(s.data()),
                                             s.size()};
    };
    Check(rep.flashMounted && rep.sdMounted &&
              sc.Storage().WriteFlashAtomic("cfg.txt", asBytes("version=1;theme=obsidian")).is_ok(),
          "Mounted /flash+/sd and wrote cfg.txt");
    port.ArmPowerCutAfterOps(1U);
    Check(!sc.Storage().WriteFlashAtomic("cfg.txt", asBytes("version=2;partial")).is_ok() &&
              port.WasPowerCutTriggered(),
          "Power cut triggered mid-write");
    port.ClearPowerCut();
    const std::string_view note = "Hello Gearbox6 Wave3 SD";
    std::array<std::uint8_t, 64U> rb{};
    const bool noteOk = sc.Settings().SaveNote(sc.Storage(), "note.txt", note).is_ok();
    const auto rd = sc.Settings().LoadNote(sc.Storage(), "note.txt", rb);
    std::array<std::uint8_t, 128U> appBin{};
    appBin.fill(0x5AU);
    Check(noteOk && rd.has_value() && *rd == note.size() &&
              std::memcmp(rb.data(), note.data(), note.size()) == 0 &&
              sc.Storage().EnsureFlashDirectory("apps").is_ok() &&
              sc.Storage().WriteFlashAtomic("apps/demo.gbx", appBin).is_ok(),
          "SD note + /flash/apps/demo.gbx");
    auto* ws = sys::detail::ResolveSystemPsramWorkspace();
    std::array<std::uint8_t, 8U * 65536U> poolMem{};
    sys::TDeckKernelRuntime kRuntime{};
    Check(kRuntime.Boot({poolMem.data(), poolMem.size(), ws, 5000U, 0ULL, false, {}}).is_ok(),
          "Booted local kernel");
    sys::TDeckLiveServices svc(kRuntime, sc, *ws);
    Check(svc.StartAll(0ULL).packagesRegistered >= 1U && svc.EnableUsbMassStorageSd().is_ok(),
          "ScanPackages + USB-MSC LUN bound");
}
void TestWave5UsbPowerImePersistence(SoakEnv& env) noexcept
{
    auto* ws = sys::detail::ResolveSystemPsramWorkspace();
    tw::MockSdDevice sdDev{true};
    Check(vfs::Fat32FileSystem::FormatVolume(sdDev, "GBXSD", 1U).is_ok(), "Formatted Wave5 SD");
    sys::TDeckLiveServices svc(env.kernel, env.storageClock, *ws);
    auto& usb = svc.Usb();
    ha::UsbMassStorageLunBinding lun{&sdDev, false, 1U};
    Check(svc.StartAll(0ULL).usbReady &&
              usb.configure_mode(ha::UsbDeviceMode::MassStorageBlockBridge, &lun).is_ok(),
          "Wave 5 MSC LUN attached");
    std::array<std::uint8_t, 128U> resp{};
    std::size_t rLen = 0U;
    bool stall = false;
    using S8 = std::array<std::uint8_t, 8U>;
    const S8 getCfg{0x80U, 6U, 0U, 2U, 0U, 0U, 0xFFU, 0U}, setAddr{0U, 5U, 7U, 0U, 0U, 0U, 0U, 0U};
    const S8 setCfg{0U, 9U, 1U, 0U, 0U, 0U, 0U, 0U}, maxLun{0xA1U, 0xFEU, 0U, 0U, 0U, 0U, 1U, 0U};
    std::array<std::uint8_t, 31U> cbw{0x55U, 0x53U, 0x42U, 0x43U, 0x34U, 0x12U, 0U, 0U, 36U, 0U,
                                      0U,    0U,    0x80U, 0U,    6U,    0x12U, 0U, 0U, 0U,  36U};
    std::array<std::uint8_t, 64U> bi{};
    Check(usb.ProcessEp0Setup(getCfg, resp, rLen, stall) && !stall && rLen == 32U &&
              usb.ProcessEp0Setup(setAddr, resp, rLen, stall) && usb.DeviceAddress() == 7U &&
              usb.ProcessEp0Setup(setCfg, resp, rLen, stall) && usb.IsConfigured() &&
              usb.ProcessEp0Setup(maxLun, resp, rLen, stall) && rLen == 1U && resp[0] == 0U &&
              usb.FeedMscBulkOut(cbw).is_ok() && usb.DrainMscBulkIn(bi) == 36U &&
              std::memcmp(bi.data() + 8U, "GBXOS", 5U) == 0 && usb.DrainMscBulkIn(bi) == 13U &&
              bi[12] == 0U,
          "DWC2 EP0 MSC + BOT INQUIRY/CSW");
    Check(usb.configure_mode(ha::UsbDeviceMode::CdcAcmSerial).is_ok() &&
              usb.ProcessEp0Setup(getCfg, resp, rLen, stall) && rLen == 67U &&
              usb.configure_mode(ha::UsbDeviceMode::CompositeConsoleMassStorage, &lun).is_ok() &&
              usb.BuildConfigurationDescriptor(resp) == 98U && resp[66] == 1U && resp[67] == 2U,
          "CDC-ACM (67 B) and Composite (98 B)");
    std::uint32_t hits = 0U;
    auto cb = [](std::uint64_t, void* c) noexcept { ++(*static_cast<std::uint32_t*>(c)); };
    env.kernel.SetCore1WorkCallback(cb, &hits);
    env.kernel.RunCore1Step(100ULL);
    const bool parked =
        env.kernel.ParkCore1ForSleep().is_ok() && env.kernel.IsCore1ParkedForSleep();
    env.kernel.RunCore1Step(101ULL);
    env.kernel.ResumeCore1AfterSleep();
    Check(hits == 1U && parked && !env.kernel.IsCore1ParkedForSleep(), "Core 1 cb + sleep park");
    auto* shell = new (ws->shellStorage.data()) ui_apps::DesktopShell();
    ui_apps::DesktopShellLiveContext liveCtx{};
    ui_apps::LiveSettingsSnapshot snap{};
    // Save/restore theme, locale, PIN, OOBE, bridge host, IME backlight, and panic wipe.
    (void)snap.theme.assign("daylight");
    (void)snap.language.assign("ru");
    (void)snap.unlockPin.assign("4242");
    (void)snap.bridgeHost.assign("198.244.165.114:8443");
    snap.oobeCompleted = true;
    sys::detail::SavePersistedSettingsSnapshot(env.storageClock, &liveCtx, snap);
    sys::detail::LoadPersistedSettingsIntoShell(env.storageClock, *shell, liveCtx, 100ULL);
    sys::detail::PushLiveClockGnss(env.storageClock, svc, *shell);
    sys::detail::RouteKeyboardByteThroughIme('q', svc, *shell, 200ULL);
    Check(shell->CurrentLocale() == ui_apps::DesktopShell::Locale::Russian &&
              !shell->IsOobeActive() &&
              liveCtx.bridgeStatus.endpoint.view() == "198.244.165.114:8443" &&
              svc.KeyboardBacklight().IsLit(),
          "Settings, OOBE, bridge, IME backlight");
    sys::detail::WipeFlashSecrets(env.storageClock, liveCtx);
    Check(env.storageClock.Settings().Store().Count() == 0U &&
              liveCtx.bridgeStatus.endpoint.view().empty(),
          "PanicWipe cleared");
    shell->~DesktopShell();
}

void InjectEth(hr::Esp32S3WifiBlobBridge& r, net::EtherType t,
               std::span<const std::uint8_t> pl) noexcept
{
    std::array<std::uint8_t, 512U> eth{};
    const auto n = net::BareMetalNetif::EncodeEthernetFrame(kMeMac, kGwMac, t, pl, eth);
    Check(n.has_value() && r.InjectRxFrameForTest({eth.data(), *n}), "Injected ETH");
}
void InjectIpv4(hr::Esp32S3WifiBlobBridge& r, net::IpProtocol proto, net::Ipv4Address src,
                net::Ipv4Address dst, std::span<const std::uint8_t> l4) noexcept
{
    net::Ipv4Header ih{};
    ih.protocol = proto;
    ih.srcIp = src;
    ih.dstIp = dst;
    std::array<std::uint8_t, 440U> ip{};
    const auto n = net::BareMetalNetif::EncodeIpv4Packet(ih, l4, ip);
    Check(n.has_value(), "Encoded IPv4");
    InjectEth(r, net::EtherType::Ipv4, {ip.data(), *n});
}
void InjectDhcp(hr::Esp32S3WifiBlobBridge& r, std::uint32_t xid, std::uint8_t type) noexcept
{
    std::array<std::uint8_t, 280U> bp{2U, 1U, 6U};
    fnd::write_big_endian_u32(bp.data() + 4U, xid);
    std::memcpy(bp.data() + 16U, kLanIp.octets().data(), 4U);
    std::memcpy(bp.data() + 28U, r.StaMac().data(), 6U);
    const std::uint8_t opts[32]{99U,  130U, 83U, 99U, 53U,  1U,   type, 1U, 4U, 255U, 255U,
                                255U, 0U,   3U,  4U,  192U, 168U, 1U,   1U, 6U, 4U,   1U,
                                1U,   1U,   1U,  54U, 4U,   192U, 168U, 1U, 1U, 255U};
    std::memcpy(bp.data() + 236U, opts, 32U);
    std::array<std::uint8_t, 360U> udp{};
    const net::Ipv4Address bcast{255U, 255U, 255U, 255U};
    const auto n =
        net::BareMetalNetif::EncodeUdp(kLanGw, bcast, {67U, 68U, {bp.data(), 268U}}, udp);
    InjectIpv4(r, net::IpProtocol::Udp, kLanGw, bcast, {udp.data(), *n});
}
void VerifyWifiLinkEndToEnd(sys::TDeckRuntimeAssembly& a, hr::Esp32S3WifiBlobBridge& r) noexcept
{
    auto* lnk = a.WifiLink();
    Check(lnk != nullptr && lnk->Phase() != sys::WifiLinkPhase::Idle, "WifiLink armed");
    r.MarkStaConnected(true, -52);
    a.TickCore0(610ULL);
    std::array<std::uint8_t, 1536U> tx{};
    Check(r.PopLoopbackTxForTest(tx) > 240U && lnk->Phase() == sys::WifiLinkPhase::DhcpDiscover,
          "DHCP DISCOVER TX");
    const std::uint32_t xid = fnd::read_big_endian_u32(tx.data() + 46U);
    InjectDhcp(r, xid, net::BareMetalDhcpClient::kMsgOffer);
    a.TickCore0(620ULL);
    Check(r.PopLoopbackTxForTest(tx) > 240U && lnk->Phase() == sys::WifiLinkPhase::DhcpRequest,
          "DHCP REQUEST TX");
    InjectDhcp(r, xid, net::BareMetalDhcpClient::kMsgAck);
    a.TickCore0(630ULL);
    Check(lnk->IsDhcpBound() && lnk->Phase() == sys::WifiLinkPhase::ResolvingGateway &&
              lnk->ArpRequestsSent() >= 1U && r.PopLoopbackTxForTest(tx) == 42U,
          "DHCP Bound + ARP req TX");
    std::array<std::uint8_t, 28U> aw{};
    const net::ArpPacket rep{net::ArpPacket::kOpReply, kGwMac, kLanGw, kMeMac, kLanIp};
    InjectEth(r, net::EtherType::Arp, {aw.data(), *net::BareMetalNetif::EncodeArp(rep, aw)});
    a.TickCore0(640ULL);
    Check(lnk->HasGatewayMac() && lnk->Phase() == sys::WifiLinkPhase::Ready &&
              a.BridgeSync()->IsWifiConnected() &&
              a.BridgeSync()->QueueAiPrompt(1U, 0U, "ping", 650ULL).is_ok(),
          "WifiLink Ready + AI queued");
    a.TickCore0(660ULL);
    Check(r.PopLoopbackTxForTest(tx) >= 54U && tx[12] == 0x08U && tx[13] == 0x00U && tx[23] == 6U,
          "L2 TCP SYN TX");
    const net::TcpSegment sa{8443U, fnd::read_big_endian_u16(tx.data() + 34U), 0x2222U,
                             fnd::read_big_endian_u32(tx.data() + 38U) + 1U,
                             net::TcpFlags::kSyn | net::TcpFlags::kAck};
    std::array<std::uint8_t, 20U> sw{};
    InjectIpv4(r, net::IpProtocol::Tcp, kSrvIp, kLanIp,
               {sw.data(), *net::BareMetalTcpConnection::EncodeSegment(kSrvIp, kLanIp, sa, sw)});
    a.TickCore0(670ULL);
    Check(lnk->TcpSegmentsForwarded() == 1U && r.PopLoopbackTxForTest(tx) >= 54U &&
              a.BridgeSync()->Tcp().State() == net::TcpState::Established,
          "L2 TCP SYN-ACK -> Established + ACK TX");
}

void TestWave5RuntimeAssembly(SoakEnv& env) noexcept
{
    auto* ws = sys::detail::ResolveSystemPsramWorkspace();
    sys::TDeckLiveServices svc(env.kernel, env.storageClock, *ws);
    auto radio = std::make_unique<hr::Esp32S3WifiBlobBridge>();
    Check(radio->Initialize(hr::BuildDefaultWifiInitConfig()).is_ok(), "Radio init");
    svc.SetWifiBlobBridge(radio.get());
    auto& st = env.storageClock.Settings().Store();
    const auto sc = gbx::environment::settings_broker_service::SettingsScope::System;
    Check(st.Set(sc, "wifi.ssid", "GearboxTest").is_ok() &&
              st.Set(sc, "wifi.password", "TestPass123!").is_ok(),
          "Wi-Fi creds");
    ui_apps::DesktopShellLiveContext liveCtx{};
    sys::TDeckRuntimeAssembly assembly{};
    const auto rep = assembly.Initialize(env.kernel, env.storageClock, svc, *ws, liveCtx);
    Check(rep.psramLayoutOk && rep.bridgeSyncOk && rep.daemonExecReady && rep.shellBridgeOk &&
              rep.all18Bound && liveCtx.persistSettings && liveCtx.launchGbxPackage &&
              liveCtx.setUsbMode && liveCtx.configureBridge &&
              assembly.BridgeSync()->EndpointText() == "198.244.165.114:8443" &&
              svc.StartAll(500ULL).daemonsStarted == sys::TDeckLiveServices::kDaemonCount &&
              assembly.DaemonExecutor()->Stats().daemonsRunning == 14U,
          "Assembly 18 bindings + 14 daemons + 198.244.165.114:8443");
    ui_apps::LiveSettingsSnapshot pSnap{};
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
        return (void)std::fprintf(stderr, "TestWave3IntegrationSoak: %d fail\n", g_failures), 1;
    }
    return (void)std::printf("TestWave3IntegrationSoak: ALL CHECKS PASSED\n"), 0;
}
