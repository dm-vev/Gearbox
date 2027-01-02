/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Verification — Host ASan/UBSan Integration Test
 * Module: TestOsFullWiring
 * File:   TestOsFullWiring.cpp
 *
 * End-to-end verification of ALL 5 wired OS pillars through the exact same
 * `TDeckKernelRuntime` + `TDeckStorageClock` + `TDeckLiveServices` +
 * `TDeckRuntimeAssembly` boot sequence used by `gbx_tdeck_os.elf`:
 *   1. `LilygoTDeckPlusDevice` + populated `HardwareInventory`
 *   2. `LiveCompositorRuntime` + `LiveNotificationHub` banner compositing
 *   3. `KeymasterStore` PIN provision / flash persistence / reload / wipe
 *   4. `DualCoreScheduler` tasks + `PubSubBroker` + `RpcChannelBroker` live RPC
 *   5. `TDeckSyscallDispatcher` via `WorldCallGate` + auth denials
 *   6. Real `InImageServiceHooks` for all 14 supervised daemons
 *   7. Real `TDeckNetToolClient` HTTP GET (loopback), DNS cache & ICMP codec
 */

#include <arpa/inet.h>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include "TDeckKernelRuntime.hpp"
#include "TDeckLiveServices.hpp"
#include "TDeckPsramWorkspace.hpp"
#include "TDeckRuntimeAssembly.hpp"
#include "TDeckStorageClock.hpp"
#include "Wave3SoakMocks.hpp"
#include "gbx/Api/Networking/BareMetalNetif.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellLiveContext.hpp"
#include "gbx/Applications/FileManager/FileBrowserLiveVfs.hpp"
#include "gbx/Bootloader/BootPartitionTable.hpp"
#include "gbx/Bootloader/Esp32S3/FlashStorage.hpp"
#include "gbx/Hardware/Realizations/Esp32S3FlashBlockDevice.hpp"

#if !defined(__XTENSA__)
namespace gbx::bootloader::esp32s3
{
foundation::Status FlashStorage::Init() noexcept
{
    m_initialized = true;
    return foundation::Status::ok();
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
namespace ncs = gbx::environment::notification_center_service;
namespace svs = gbx::environment::security_vault_service;
namespace msg = gbx::kernel::messaging;
namespace net = gbx::api::networking;
namespace fnd = gbx::foundation;

int g_failures = 0;

void Check(bool cond, const char* label) noexcept
{
    if (!cond)
    {
        (void)std::fprintf(stderr, "FAIL: %s\n", label);
        ++g_failures;
    }
}

struct WiredEnv
{
    std::array<std::uint8_t, 64U * 4096U> flashMem{};
    std::array<std::uint8_t, 8U * 65536U> appPsram{};
    std::array<std::uint8_t, gbx::kernel::core::kPanicSlotBytes> panicSlot{};
    gbx::hardware::realizations::MemoryNorFlashPort norPort{flashMem, 4096U, 0x520000U};
    gbx::test_wave3::MockRtcPort rtc{};
    gbx::bootloader::esp32s3::FlashStorage rawFlash{false};
    sys::TDeckKernelRuntime kernel{};
    sys::TDeckStorageClock storageClock{rawFlash};
    sys::SystemPsramWorkspace* ws{nullptr};
    std::unique_ptr<sys::TDeckLiveServices> services{};
    gbx::apps::desktop_shell::DesktopShellLiveContext liveCtx{};
    sys::TDeckRuntimeAssembly assembly{};

    WiredEnv() noexcept { norPort.ResetErased(); }

    bool Boot() noexcept
    {
        ws = sys::InitSystemPsramWorkspace();
        sys::KernelRuntimeConfig kCfg{};
        kCfg.psramWorkspace = ws;
        kCfg.psramAppBaseOverride = appPsram.data();
        kCfg.psramAppBytesOverride = appPsram.size();
        kCfg.bootNowMs = 1000ULL;
        kCfg.launchHardwareCore1 = false;
        kCfg.minidumpHooks = storageClock.MakeMinidumpHooks(panicSlot);
        if (!kernel.Boot(kCfg).is_ok())
        {
            return false;
        }
        sys::StorageClockConfig sCfg{
            &norPort, &rtc, nullptr, kernel.MakeFlashCoreParkHooks(), &kernel.Minidump(), false};
        if (!storageClock.MountAll(sCfg).flashMounted)
        {
            return false;
        }
        services = std::make_unique<sys::TDeckLiveServices>(kernel, storageClock, *ws);
        const auto rep = assembly.Initialize(kernel, storageClock, *services, *ws, liveCtx);
        const auto lRep = services->StartAll(1000ULL);
        return rep.osServicesOk && rep.shellBridgeOk && rep.all18Bound &&
               lRep.daemonsStarted == sys::TDeckLiveServices::kDaemonCount;
    }
};

void TestDeviceDaemons(WiredEnv& env) noexcept
{
    auto* os = env.assembly.OsServices();
    Check(os != nullptr && os->IsReady(), "OsServices initialized");
    auto& dev = os->Device();
    Check(dev.device_name() == "LilyGO T-Deck Plus", "Device variant name");
    Check(dev.hardware_inventory().internal_flash_storage != nullptr &&
              dev.hardware_inventory().audio_output != nullptr &&
              dev.hardware_inventory().audio_input != nullptr &&
              dev.hardware_inventory().gnss_receiver != nullptr &&
              dev.hardware_inventory().components().size() >= 4U,
          "HardwareInventory populated with >= 4 peripherals");

    auto* exec = env.assembly.DaemonExecutor();
    Check(exec != nullptr && exec->Stats().daemonsRunning == 14U, "All 14 daemons running");
    for (std::size_t i = 0U; i < sys::TDeckDaemonExecutor::kDaemonCount; ++i)
    {
        const auto id = static_cast<sys::DaemonId>(i);
        Check(exec->PollHeartbeat(sys::TDeckDaemonExecutor::CanonicalDaemonName(id), 1000ULL),
              "Daemon heartbeat alive via real InImageServiceHooks");
    }
}

void TestNotificationsCompositor(WiredEnv& env) noexcept
{
    auto* os = env.assembly.OsServices();
    std::fill(env.ws->FramebufferPixels().begin(), env.ws->FramebufferPixels().end(), 0U);
    os->PublishNotification("telegram", "Alice", "Hello Gearbox!",
                            ncs::AlertPriority::PriorityDirect, 1200ULL);
    Check(os->Notifications().Stats().publishedCount >= 1U &&
              os->Notifications().Stats().bannersShown >= 1U &&
              os->Compositor().ActiveBanner().visible,
          "Notification routed to banner sink");
    os->CompositeOverlay(env.ws->FramebufferPixels(), 1250ULL);
    std::size_t bannerLit = 0U;
    const auto px = env.ws->FramebufferPixels();
    for (std::size_t y = 204U; y < 222U; ++y)
    {
        for (std::size_t x = 6U; x < 314U; ++x)
        {
            bannerLit += (px[(y * 320U) + x] != 0U) ? 1U : 0U;
        }
    }
    Check(bannerLit > 500U, "LiveCompositorRuntime drew notification banner pixels");
}

void TestKeymasterPersistence(WiredEnv& env) noexcept
{
    auto* os = env.assembly.OsServices();
    os->SyncUnlockPin("4829", "9119");
    Check(os->Keymaster().Mode() != svs::KeymasterMode::Unprovisioned,
          "KeymasterStore provisioned");
    Check(
        env.storageClock.Vfs()
            .Stat(sys::TDeckOsServices::kKeymasterPath, sys::VfsStorageFileAdapter::SystemCaller())
            .has_value(),
        "KeymasterStore checkpoint persisted to /flash/sys/keymaster.ckpt");

    svs::KeymasterStore reloaded{};
    svs::KeymasterStorageHooks hooks{};
    hooks.userContext = &env.storageClock;
    hooks.readFile = [](void* ctx, std::string_view p,
                        std::span<std::uint8_t> dst) noexcept -> fnd::Expected<std::size_t>
    {
        std::size_t n = 0U;
        const auto st =
            sys::detail::ReadVfsFileHelper(*static_cast<sys::TDeckStorageClock*>(ctx), p, dst, n);
        return st.is_ok() ? fnd::Expected<std::size_t>{n} : fnd::unexpected(st);
    };
    reloaded.SetStorageHooks(hooks);
    Check(reloaded.LoadFromFlash(sys::TDeckOsServices::kKeymasterPath).is_ok(),
          "KeymasterStore reloaded from flash checkpoint");
    os->ExecutePanicWipe();
    Check(
        !env.storageClock.Vfs()
             .Stat(sys::TDeckOsServices::kKeymasterPath, sys::VfsStorageFileAdapter::SystemCaller())
             .has_value(),
        "KeymasterStore panic wipe scrubbed checkpoint");
}

void TestSchedulerPubSubRpc(WiredEnv& env) noexcept
{
    auto* os = env.assembly.OsServices();
    auto& ipc = os->IpcBridge();
    const auto st0 = ipc.Stats();
    Check(st0.tasksCreated == sys::TDeckKernelIpcBridge::kTotalTasks &&
              st0.topicsRegistered == sys::TDeckKernelIpcBridge::kTopicCount &&
              st0.endpointsRegistered == sys::TDeckKernelIpcBridge::kEndpointCount,
          "Scheduler tasks, PubSub topics, and RPC endpoints registered");
    ipc.PublishNetLinkEvent("wifi:up", 1300ULL);
    env.assembly.TickCore0(1320ULL);
    env.kernel.RunCore1Step(1320ULL);
    const auto st1 = ipc.Stats();
    Check(st1.schedulerDispatches >= 1U && st1.pubSubDelivered >= 1U,
          "DualCoreScheduler dispatched and PubSub delivered event");

    const auto caller = sys::TDeckKernelIpcBridge::KernelServerIdentity();
    const auto pkgEp = env.kernel.Rpc().FindEndpoint("sys.pkg", caller);
    Check(pkgEp.has_value(), "RPC sys.pkg endpoint found");
    const auto now = fnd::MonotonicTime{1350ULL * 1000000ULL};
    const auto tok = env.kernel.Rpc().BeginCall(
        pkgEp.value(), caller, 7U, 0U, {},
        fnd::Deadline::after(now, fnd::Duration::from_milliseconds(500)));
    Check(tok.has_value(), "RPC BeginCall succeeded");
    ipc.ServicePendingRpc(1350ULL);
    const auto rep = env.kernel.Rpc().PollReply(tok.value(), caller.processId, now);
    Check(rep.has_value() && rep->status.is_ok() && rep->payloadLength == 4U,
          "RPC sys.pkg reply served live");
}

void TestSyscallDispatcher(WiredEnv& env) noexcept
{
    auto* os = env.assembly.OsServices();
    const auto backend = os->Syscalls().MakeBackend();
    gbx::kernel::core::WorldCallGate gate{};
    gbx::kernel::core::CallerContext fullCaller{
        301U, 301U, gbx::kernel::core::ExecutionWorld::kWorld1User,
        GBX_CAP_VFS_READ | GBX_CAP_VFS_WRITE | GBX_CAP_IPC_ENDPOINT_CONNECT};
    gbx::kernel::core::CallerContext lowCaller{
        302U, 302U, gbx::kernel::core::ExecutionWorld::kWorld1User, GBX_CAP_NONE};

    std::uintptr_t v0 = 0U;
    std::uintptr_t v1 = 0U;
    GbxSystemCallFrame f{};
    f.syscall_number = GBX_SYSCALL_SYSTEM_INFO;
    Check(gate.DispatchCall(fullCaller, f, backend.invoke, backend.context, &v0, &v1).is_ok() &&
              (v0 & 0xFFFFU) == 2U && v1 == 0x54444B50U,
          "Syscall SYSTEM_INFO returned 2 cores and TDKP");

    f = {};
    f.syscall_number = GBX_SYSCALL_SYSTEM_MEMORY_STATS;
    Check(gate.DispatchCall(fullCaller, f, backend.invoke, backend.context, &v0, &v1).is_ok() &&
              v1 > 0U,
          "Syscall SYSTEM_MEMORY_STATS returned real PSRAM pages");

    const char* path = "/flash/sc_test.txt";
    const char* msg = "GBX6!";
    f = {};
    f.syscall_number = GBX_SYSCALL_VFS_OPEN;
    f.arg0 = reinterpret_cast<std::uintptr_t>(path);
    f.arg1 = std::strlen(path);
    f.arg2 = GBX_OPEN_WRITE | GBX_OPEN_CREATE | GBX_OPEN_TRUNCATE;
    Check(!gate.DispatchCall(lowCaller, f, backend.invoke, backend.context, &v0, &v1).is_ok(),
          "Syscall VFS_OPEN denied without GBX_CAP_VFS_READ");
    Check(gate.DispatchCall(fullCaller, f, backend.invoke, backend.context, &v0, &v1).is_ok(),
          "Syscall VFS_OPEN succeeded with caps");
    const std::uintptr_t fd = v0;

    f = {};
    f.syscall_number = GBX_SYSCALL_VFS_WRITEV;
    f.arg0 = fd;
    f.arg1 = reinterpret_cast<std::uintptr_t>(msg);
    f.arg2 = 5U;
    Check(gate.DispatchCall(fullCaller, f, backend.invoke, backend.context, &v0, &v1).is_ok() &&
              v0 == 5U,
          "Syscall VFS_WRITEV wrote 5 bytes");

    f = {};
    f.syscall_number = GBX_SYSCALL_VFS_CLOSE_FD;
    f.arg0 = fd;
    Check(gate.DispatchCall(fullCaller, f, backend.invoke, backend.context, &v0, &v1).is_ok(),
          "Syscall VFS_CLOSE_FD succeeded");

    const char* epName = "sys.clock";
    f = {};
    f.syscall_number = GBX_SYSCALL_BOOTSTRAP_ENDPOINT_LOOKUP;
    f.arg0 = reinterpret_cast<std::uintptr_t>(epName);
    f.arg1 = std::strlen(epName);
    Check(gate.DispatchCall(fullCaller, f, backend.invoke, backend.context, &v0, &v1).is_ok() &&
              v0 != 0U,
          "Syscall BOOTSTRAP_ENDPOINT_LOOKUP resolved sys.clock");
}

void TestNetTools(WiredEnv& env) noexcept
{
    auto* os = env.assembly.OsServices();
    std::array<char, 256U> out{};
    const auto dnsRes = os->NetTools().ResolveDns("127.0.0.1", out);
    Check(dnsRes.has_value() && std::string_view{out.data(), dnsRes.value()}.find("127.0.0.1") !=
                                    std::string_view::npos,
          "NetTool ResolveDns literal IPv4");

    std::array<std::uint8_t, 32U> icmpWire{};
    const net::IcmpEchoPacket echo{net::IcmpEchoPacket::kTypeEchoRequest, 0U, 1U, 2U, {}};
    Check(net::BareMetalNetif::EncodeIcmpEcho(echo, icmpWire).has_value(),
          "BareMetalNetif ICMP encode linked and valid");

    const int srv = ::socket(AF_INET, SOCK_STREAM, 0);
    Check(srv >= 0, "Loopback HTTP socket created");
    if (srv >= 0)
    {
        struct sockaddr_in sin
        {
        };
        sin.sin_family = AF_INET;
        sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t slen = sizeof(sin);
        if (::bind(srv, reinterpret_cast<const struct sockaddr*>(&sin), sizeof(sin)) == 0 &&
            ::listen(srv, 1) == 0 &&
            ::getsockname(srv, reinterpret_cast<struct sockaddr*>(&sin), &slen) == 0)
        {
            const std::uint16_t port = ntohs(sin.sin_port);
            const pid_t child = ::fork();
            if (child == 0)
            {
                const int c = ::accept(srv, nullptr, nullptr);
                if (c >= 0)
                {
                    char req[256]{};
                    (void)::recv(c, req, sizeof(req), 0);
                    constexpr const char* kResp =
                        "HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\nGBX6";
                    (void)::send(c, kResp, std::strlen(kResp), 0);
                    (void)::close(c);
                }
                (void)::close(srv);
                _exit(0);
            }
            std::array<char, 64U> url{};
            (void)std::snprintf(url.data(), url.size(), "http://127.0.0.1:%u/test",
                                static_cast<unsigned>(port));
            const auto httpRes = os->NetTools().HttpGet(url.data(), out);
            const std::string_view text = httpRes.has_value()
                                              ? std::string_view{out.data(), httpRes.value()}
                                              : std::string_view{};
            Check(text.find("HTTP 200 OK") != std::string_view::npos &&
                      text.find("GBX6") != std::string_view::npos,
                  "NetTool HttpGet fetched loopback HTTP 200 GBX6");
            if (child > 0)
            {
                int wstatus = 0;
                (void)::waitpid(child, &wstatus, 0);
            }
        }
        (void)::close(srv);
    }
}

void TestUiSettingsWiring(WiredEnv& env) noexcept
{
    using gbx::apps::desktop_shell::ActiveAppId;
    using gbx::apps::desktop_shell::DesktopShell;
    using gbx::apps::desktop_shell::ShellKey;
    static int s_persists = 0, s_scans = 0, s_connects = 0;
    s_persists = s_scans = s_connects = 0;
    auto shell = std::make_unique<DesktopShell>();
    env.liveCtx.persistSettings =
        [](void*, const gbx::apps::desktop_shell::LiveSettingsSnapshot&) noexcept { ++s_persists; };
    env.liveCtx.scanWifiNetworks = [](void*, gbx::apps::desktop_shell::LiveWifiScanEntry* out,
                                      std::size_t max, std::size_t& cnt) noexcept -> bool
    {
        ++s_scans;
        if (max == 0U)
            return false;
        (void)out[0].ssid.assign("FieldAP");
        out[0].rssiDbm = -58;
        cnt = 1U;
        return true;
    };
    env.liveCtx.connectWifi = [](void*, std::string_view ssid, std::string_view) noexcept -> bool
    {
        ++s_connects;
        return ssid == "FieldAP";
    };
    shell->BindLiveContext(&env.liveCtx);
    shell->Render(env.ws->FramebufferPixels());
    // 1. Animation completion MUST mark shell dirty so the final settled frame renders.
    shell->HandleInput({ShellKey::Menu, '\0', true}, 100ULL);
    Check(shell->IsAnimating(), "Menu open starts animation");
    shell->Render(env.ws->FramebufferPixels());
    shell->Tick(100ULL + 500ULL);
    Check(!shell->IsAnimating() && shell->NeedsRender(600ULL),
          "Animation completion marks final frame dirty");
    // 2. Live FileManager falls back to /flash when /sd is absent (no fake seed files).
    shell->OpenApp(ActiveAppId::FileManager, 700ULL);
    shell->Render(env.ws->FramebufferPixels());
    Check(env.liveCtx.files != nullptr && env.liveCtx.files->CurrentPath() == "/flash",
          "FileManager falls back to live /flash when /sd absent");
    // 3. Profiles Wi-Fi tab (subTab 4) scans, picks AP, connects, and persists settings.
    shell->OpenApp(ActiveAppId::Profiles, 800ULL);
    shell->SetActiveSubTab(4U);
    shell->HandleInput({ShellKey::Enter, '\0', true}, 810ULL); // Scan WLAN
    shell->HandleInput({ShellKey::Down, '\0', true}, 820ULL);  // FieldAP
    shell->HandleInput({ShellKey::Enter, '\0', true}, 830ULL); // Select FieldAP -> focuses Pass
    shell->HandleInput({ShellKey::Down, '\0', true}, 840ULL);  // Connect & Save
    shell->HandleInput({ShellKey::Enter, '\0', true}, 850ULL);
    Check(s_scans == 1 && s_connects == 1 && s_persists >= 1,
          "Wi-Fi tab scans, connects, and persists settings");
    // 4. Control panel theme toggle persists settings.
    const int before = s_persists;
    shell->SetActiveSubTab(1U);
    shell->SetActiveCursor(1U);
    shell->HandleInput({ShellKey::Enter, '\0', true}, 900ULL);
    Check(s_persists > before, "Control panel theme change persists settings");
}

} // namespace

int main()
{
    auto env = std::make_unique<WiredEnv>();
    Check(env->Boot(), "Full OS runtime boot");
    if (g_failures == 0)
    {
        TestDeviceDaemons(*env);
        TestNotificationsCompositor(*env);
        TestKeymasterPersistence(*env);
        TestSchedulerPubSubRpc(*env);
        TestSyscallDispatcher(*env);
        TestNetTools(*env);
        TestUiSettingsWiring(*env);
    }
    if (g_failures > 0)
    {
        (void)std::fprintf(stderr, "TestOsFullWiring: %d FAILED\n", g_failures);
        return 1;
    }
    (void)std::printf("TestOsFullWiring: ALL CHECKS PASSED\n");
    return 0;
}
