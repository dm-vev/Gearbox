// Verification — exercise real Xtensa packages with a deterministic host entry callback.
#include "TDeckDaemonExecutor.hpp"
#include "TDeckShellBridge.hpp"
#include "Wave3SoakMocks.hpp"
#include "gbx/Bootloader/Esp32S3/SocBringup.hpp"
#include "gbx/Hardware/Realizations/Esp32S3FlashBlockDevice.hpp"
#include "gbx/Kernel/Architecture/Isa/Xtensa/XtensaRelocator.hpp"
#include "gbx/Kernel/VirtualFileSystem/Fat32FileSystem.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>

namespace
{
namespace sys = gbx::system_image;
namespace esp = gbx::bootloader::esp32s3;
namespace k = gbx::kernel;
namespace msg = k::messaging;
namespace fnd = gbx::foundation;
namespace mock = gbx::test_wave3;
using fnd::StatusCode;
using AppId = fnd::StaticString<31>;
using Loader = k::loader::GbxImageLoader;
constexpr std::size_t kApps = 18;
constexpr std::size_t kRounds = 256;
constexpr auto kRead = GBX_CAP_VFS_READ;
struct Arguments
{
    GbxSystemCallFrame frame{};
    std::uintptr_t lo{}, hi{};
    GbxHandleInfo info{};
    std::uintptr_t left{}, right{};
};
struct Fixture
{
    alignas(16) std::array<std::uint8_t, 7 * 1024 * 1024> pool{};
    std::array<std::uint8_t, 4 * 1024 * 1024> disk{};
    std::array<std::uint8_t, 64 * 4096> flash{};
    std::array<std::uint8_t, 512 * 1024 + Loader::kManifestScratchBytes> scratch{};
    std::array<std::uint8_t, k::core::kPanicSlotBytes> panic{};
    mock::MockSdDevice sd{true, disk};
    mock::MockRtcPort rtc{};
    gbx::hardware::realizations::MemoryNorFlashPort nor{flash, 4096, 0x520000};
    esp::FlashStorage raw{false};
    sys::TDeckStorageClock clock{raw};
    sys::TDeckKernelRuntime kernel{};
    std::array<AppId, kApps> ids{};
    std::size_t launches{};
    Loader* loader{};
    GbxSystemCallTableV1 last{};
    GbxProcessId lastPid{};
    enum class Mode
    {
        Run,
        Fault,
        Exit,
        Fail
    } mode{};
};
Fixture env;

std::span<std::uint8_t> Read(const char* filename)
{
    auto* file = std::fopen(filename, "rb");
    assert(file);
    auto n = std::fread(env.scratch.data(), 1, env.scratch.size(), file);
    assert(n && std::fgetc(file) == EOF && !std::ferror(file));
    std::fclose(file);
    return std::span{env.scratch}.first(n);
}
void Install(std::size_t index, const char* manifest, const char* binary)
{
    const auto json = Read(manifest);
    const auto parsed =
        Loader::ParseManifestJson({reinterpret_cast<const char*>(json.data()), json.size()});
    assert(parsed);
    const auto id = parsed->appId.view();
    for (std::size_t i = 0; i < index; ++i)
        assert(env.ids[i].view() != id);
    env.ids[index] = parsed->appId;
    auto store = [&](const char* leaf, std::span<const std::uint8_t> contents)
    {
        std::array<char, 96> path{};
        auto n =
            std::snprintf(path.data(), path.size(), "/sd/apps/%s/%s", parsed->appId.c_str(), leaf);
        assert(n > 0 && static_cast<std::size_t>(n) < path.size());
        assert(sys::detail::WriteVfsFileHelper(env.clock, path.data(), contents));
    };
    store("manifest.json", json);
    auto bytes = Read(binary);
    GbxPackageHeader header{};
    assert(bytes.size() >= sizeof(header));
    std::memcpy(&header, bytes.data(), sizeof(header));
    assert(header.manifest.user_heap_quota_bytes == parsed->psramQuotaBytes);
    store("app.gbx", bytes);
}
sys::SystemPsramWorkspace& Boot()
{
    esp::SocBringup::ResetHostState();
    esp::SocBringup::SetHostMockPsramBytes(8U * 1024U * 1024U);
    assert(esp::SocBringup::ConfigureCpuPll240Mhz() && esp::SocBringup::ConfigureExtMemCaches());
    auto* workspace = sys::InitSystemPsramWorkspace();
    assert(workspace);
    sys::KernelRuntimeConfig config{};
    config.psramWorkspace = workspace;
    config.psramAppBaseOverride = env.pool.data();
    config.psramAppBytesOverride = env.pool.size();
    config.minidumpHooks = env.clock.MakeMinidumpHooks(env.panic);
    assert(env.kernel.Boot(config));
    env.nor.ResetErased();
    assert(k::virtual_file_system::Fat32FileSystem::FormatVolume(env.sd, "GBXSD", 1U));
    assert(env.clock.MountAll({&env.nor, &env.rtc, &env.sd, {}, nullptr, true}).sdMounted);
    (void)env.clock.Vfs().Mkdir("/sd/apps", sys::VfsStorageFileAdapter::SystemCaller());
    return *workspace;
}
void Fault(GbxProcessId pid)
{
    k::core::FaultRecord fault{};
    fault.processId = pid;
    fault.reason = GBX_FAULT_MEMORY_PROTECTION_VIOLATION;
    // A failed dump write must not prevent retirement.
    assert(!env.kernel.HandleWorld1Fault(fault, "app", {}));
}
fnd::Status Call(const GbxSystemCallTableV1& table, Arguments& args, std::uint32_t op,
                 std::uintptr_t arg0 = 0, std::uintptr_t arg1 = 0)
{
    args.frame = {op, 0, arg0, arg1, 0, 0, 0, 0};
    return fnd::Status{table.invoke(table.gate_context, &args.frame, &args.lo, &args.hi)};
}
void OccupyResources(GbxProcessId pid)
{
    auto caller = sys::VfsStorageFileAdapter::SystemCaller();
    caller.processId = pid;
    assert(env.clock.Vfs().Open("/sd/apps/gbx.ai/manifest.json", GBX_OPEN_READ, caller));
    caller.securityDomainId = 2;
    caller.capabilities.mask = GBX_CAP_IPC_ENDPOINT_BIND | GBX_CAP_IPC_ENDPOINT_CONNECT;
    caller.capabilities.rule_count = 1;
    caller.capabilities.rules[0] = {GBX_SCOPE_IPC_ENDPOINT_NAME,
                                    GBX_CAP_SCOPE_ACCESS_BIND | GBX_CAP_SCOPE_ACCESS_CONNECT, 4,
                                    "soak"};
    const msg::RpcEndpointConfig rpc{2, GBX_CAP_IPC_ENDPOINT_BIND, GBX_CAP_IPC_ENDPOINT_CONNECT,
                                     true};
    auto& broker = env.kernel.Rpc();
    const auto ep = broker.RegisterEndpoint("soak", rpc, caller);
    const std::array<std::uint8_t, 3> bytes{1, 2, 3};
    assert(ep && broker.BeginCall(*ep, caller, 1, 1, bytes, fnd::Deadline{5000}));
    const msg::TopicConfig config{42,
                                  2,
                                  GBX_CAP_IPC_ENDPOINT_BIND,
                                  GBX_CAP_IPC_ENDPOINT_CONNECT,
                                  true,
                                  msg::BackpressurePolicy::DropNewest};
    auto& bus = env.kernel.PubSub();
    const auto topic = bus.RegisterTopic("soak", config, caller);
    assert(topic && bus.Subscribe(*topic, caller));
    assert(bus.PublishSlab(*topic, caller, bytes, fnd::MonotonicTime{1}));
}
void Rollover(const GbxSystemCallTableV1& table, Arguments& args)
{
    assert(Call(table, args, GBX_SYSCALL_CHANNEL_CREATE_PAIR));
    const auto first = args.lo;
    auto next = first;
    for (unsigned i = 0; i < GBX_HANDLE_GEN_MASK + 2U; ++i)
    {
        assert(Call(table, args, GBX_SYSCALL_HANDLE_REPLACE, next, GBX_RIGHT_SAME_RIGHTS));
        next = args.lo;
        assert(next != first);
    }
    assert(Call(table, args, GBX_SYSCALL_HANDLE_CLOSE, first).code() == StatusCode::StaleHandle);
    for (int i = 0; i < 7; ++i)
        assert(Call(table, args, GBX_SYSCALL_CHANNEL_CREATE_PAIR));
    assert(Call(table, args, GBX_SYSCALL_CHANNEL_CREATE_PAIR).code() ==
           StatusCode::HandleTableExhausted);
}
std::int32_t Entry(std::uintptr_t entry, const GbxSystemCallTableV1* table, GbxProcessId pid,
                   GbxHandle) noexcept
{
    const auto* image = env.loader->FindLoaded(pid);
    assert(image && image->entryVirtualAddress == entry && image->stackBytes >= sizeof(Arguments));
    auto& args = *new (reinterpret_cast<void*>(image->stackBase)) Arguments{};
    if (env.last.invoke && !env.loader->FindLoaded(env.lastPid))
        assert(fnd::Status{env.last.invoke(env.last.gate_context, &args.frame, &args.lo, nullptr)}
                   .code() == StatusCode::InvalidState);
    env.last = *table;
    env.lastPid = pid;
    ++env.launches;
    auto* arena = env.kernel.Arenas().FindArena(pid);
    assert(arena && arena->QueryStats().used_bytes >= image->stackBytes &&
           arena->VerifyIntegrity());
    assert(arena->Allocate(96) && !arena->Allocate(arena->QueryStats().quota_bytes));
    assert(Call(*table, args, GBX_SYSCALL_CLOCK_READ));
    std::uintptr_t outside{};
    assert(fnd::Status{table->invoke(table->gate_context, &args.frame, &outside, nullptr)}.code() ==
           StatusCode::InvalidVirtualAddress);
    assert(Call(*table, args, GBX_SYSCALL_VFS_WRITEV).code() == StatusCode::CapabilityMissing);
    assert(Call(*table, args, GBX_SYSCALL_CHANNEL_CREATE_PAIR));
    auto handle = args.lo;
    const auto peer = args.hi;
    if constexpr (sizeof(std::uintptr_t) > sizeof(GbxHandle))
    {
        const auto tooWide = handle | (std::uintptr_t{1} << 32U);
        assert(Call(*table, args, GBX_SYSCALL_CHANNEL_RECEIVE, tooWide).code() ==
               StatusCode::InvalidHandle);
    }
    args.left = handle;
    args.right = peer;
    assert(Call(*table, args, GBX_SYSCALL_HANDLE_INFO, handle,
                image->stackBase + image->stackBytes - 1)
               .code() == StatusCode::InvalidVirtualAddress);
    assert(Call(*table, args, GBX_SYSCALL_HANDLE_INFO, handle,
                reinterpret_cast<std::uintptr_t>(&args.info)));
    if (env.mode == Fixture::Mode::Run)
        return 0;
    OccupyResources(pid);
    if (env.mode == Fixture::Mode::Fault)
        Fault(pid);
    if (env.mode == Fixture::Mode::Exit)
        assert(Call(*table, args, GBX_SYSCALL_PROCESS_EXIT));
    return env.mode == Fixture::Mode::Fail ? 1 : 0;
}
struct Soak
{
    sys::TDeckLiveServices& services;
    sys::TDeckDaemonExecutor& exec;
    k::memory::PsramPoolStats baseline = env.kernel.PsramPool().Stats();
    std::size_t used = env.kernel.Arenas().TotalUsedBytes();
    std::size_t descriptors = env.clock.Vfs().OpenDescriptorCount();
    std::size_t endpoints = env.kernel.Rpc().ActiveEndpointCount();

    void Clean() const
    {
        const auto stats = exec.Stats();
        const auto now = env.kernel.PsramPool().Stats();
        assert(!stats.appsRunning && !stats.appsSuspended && !stats.liveObjects &&
               !stats.openHandles);
        assert(!services.ImageLoader().ActiveCount() && !services.MappingStats().usedSlotCount);
        assert(now.usedPages == baseline.usedPages &&
               now.activeProcesses == baseline.activeProcesses);
        assert(env.kernel.Arenas().ActiveArenaCount() == baseline.activeProcesses &&
               env.kernel.Arenas().TotalUsedBytes() == used);
        assert(env.clock.Vfs().OpenDescriptorCount() == descriptors);
        assert(env.kernel.Rpc().ActiveEndpointCount() == endpoints &&
               !env.kernel.Rpc().PendingCallCount());
        assert(!env.kernel.PubSub().GetSlabTelemetry().active_blocks &&
               !env.kernel.PubSub().SlabReleaseErrors());
        assert(!env.kernel.PsramPool().FindLease(env.lastPid));
    }

    GbxProcessId Launch(std::size_t i, std::uint64_t tick)
    {
        auto app = exec.LaunchGbxApplication(env.ids[i].view(), tick);
        if (!app)
            std::fprintf(stderr, "launch %s status %d\n", env.ids[i].c_str(), app.error().raw());
        assert(app && app->processId && app->processId == env.lastPid &&
               !(app->effectiveCapabilities & ~kRead));
        return app->processId;
    }
    void RejectReplacement()
    {
        constexpr auto slots = sys::TDeckDaemonExecutor::kMaxAppSlots;
        std::array<GbxProcessId, slots> residents{};
        std::size_t count = 0;
        // Leave PSRAM available so that the slot limit alone determines eviction.
        std::size_t i = 0;
        for (; i < kApps && count < slots; ++i)
            if (env.ids[i].view() != "gbx.emulators")
            {
                residents[count] = Launch(i, i + 1);
                ++count;
            }
        const auto before = exec.Stats();
        const auto mappings = services.MappingStats().usedSlotCount;
        const auto pages = env.kernel.PsramPool().Stats().usedPages;
        const auto allocated = env.kernel.Arenas().TotalUsedBytes();
        assert(before.appsRunning == slots && before.openHandles == 2 * slots);
        auto reject = [&](StatusCode error)
        {
            const auto result = exec.LaunchGbxApplication("rejected", 100);
            assert(!result && result.error().code() == error);
            const auto after = exec.Stats();
            assert(after.appsRunning == slots && after.lruEvictions == before.lruEvictions);
            assert(after.openHandles == before.openHandles &&
                   after.liveObjects == before.liveObjects);
            assert(services.MappingStats().usedSlotCount == mappings);
            assert(env.kernel.PsramPool().Stats().usedPages == pages &&
                   env.kernel.Arenas().TotalUsedBytes() == allocated);
            for (const auto pid : residents)
            {
                const auto* image = env.loader->FindLoaded(pid);
                assert(image && exec.QueryApplication(pid) &&
                       env.kernel.PsramPool().FindLease(pid));
                auto& args = *reinterpret_cast<Arguments*>(image->stackBase);
                assert(Call(image->boundSyscallTable, args, GBX_SYSCALL_HANDLE_INFO, args.left,
                            reinterpret_cast<std::uintptr_t>(&args.info)));
            }
        };
        auto write = [](std::string_view path, std::string_view data)
        {
            assert(sys::detail::WriteVfsFileHelper(
                env.clock, path,
                {reinterpret_cast<const std::uint8_t*>(data.data()), data.size()}));
        };
        constexpr auto manifest = "/sd/apps/rejected/manifest.json";
        write("/sd/apps/rejected/app.gbx", "bad package");
        reject(StatusCode::NotFound);
        write(manifest, "{}");
        reject(StatusCode::MalformedPayload);
        write(manifest, R"({"id":"rejected","psram_quota_bytes":65536,"stack_bytes":8192})");
        reject(StatusCode::InvalidPackageMagic);
        assert(i < kApps);
        Launch(i, 101);
        assert(!exec.QueryApplication(residents.front()) &&
               exec.Stats().lruEvictions == before.lruEvictions + 1);
        for (std::size_t index = 0; index < slots; ++index)
            assert(exec.KillApplication(exec.ApplicationAt(index)->processId));
        Clean();
    }
    void Pressure()
    {
        const auto evictions = exec.Stats().lruEvictions;
        const auto first = Launch(0, 1);
        exec.SetApplicationPinned(first, true);
        for (std::size_t i = 1; i < kApps; ++i)
            Launch(i, i + 1);
        assert(exec.Stats().lruEvictions > evictions && exec.QueryApplication(first));
        for (std::size_t i = 0; i < sys::TDeckDaemonExecutor::kMaxAppSlots; ++i)
            if (auto pid = exec.ApplicationAt(i)->processId)
                assert(exec.KillApplication(pid));
        Clean();
    }
    void Run()
    {
        for (auto mode : {Fixture::Mode::Fault, Fixture::Mode::Fail, Fixture::Mode::Exit})
        {
            env.mode = mode;
            const auto app = exec.LaunchGbxApplication(env.ids[0].view(), 1);
            if (mode == Fixture::Mode::Exit)
                assert(app && app->state == sys::AppSlotState::Empty);
            else
                assert(!app && app.error().code() == StatusCode::ProcessFaulted);
            Clean();
        }
        env.mode = Fixture::Mode::Run;
        const auto first = Launch(0, 1);
        auto& args = *reinterpret_cast<Arguments*>(env.loader->FindLoaded(first)->stackBase);
        assert(Call(env.last, args, GBX_SYSCALL_HANDLE_CLOSE, args.left));
        // Release the remaining initial endpoint before filling the object pool.
        assert(Call(env.last, args, GBX_SYSCALL_HANDLE_CLOSE, args.right));
        Rollover(env.last, args);
        assert(exec.KillApplication(first));
        Clean();
        RejectReplacement();
        Pressure();
        const auto start = env.launches;
        for (std::size_t round = 0; round < kRounds; ++round)
            for (std::size_t i = 0; i < kApps; i += 2)
                Switch((round + i) % kApps, (round + i + 1) % kApps, round);
        assert(env.launches - start == kApps * kRounds);
    }
    void Switch(std::size_t a, std::size_t b, std::size_t round)
    {
        const auto first = Launch(a, 1);
        const auto table = env.last;
        auto& args = *reinterpret_cast<Arguments*>(env.loader->FindLoaded(first)->stackBase);
        const auto second = Launch(b, 2);
        assert(first != second && exec.Stats().appsRunning == 2 && exec.Stats().openHandles == 4);
        const auto back = exec.LaunchGbxApplication(env.ids[a].view(), 3);
        assert(back && back->processId == first);
        assert(Call(table, args, GBX_SYSCALL_CLOCK_READ));
        if (!round)
        {
            assert(exec.SuspendApplication(first, 4).code() == StatusCode::CheckpointUnsupported);
            OccupyResources(first);
        }
        assert(Call(table, args, GBX_SYSCALL_PROCESS_EXIT));
        assert(!exec.QueryApplication(first) && !env.kernel.PsramPool().FindLease(first));
        const auto* image = env.loader->FindLoaded(second);
        assert(image && services.MappingStats().usedSlotCount == image->mmuSlotsMapped);
        auto& peer = *reinterpret_cast<Arguments*>(image->stackBase);
        assert(Call(env.last, peer, GBX_SYSCALL_CLOCK_READ));
        if (round % 3 == 0)
            Fault(second);
        else
            assert(exec.KillApplication(second));
        Clean();
    }
};
} // namespace

int RunWorld1Lifecycle(int argc, char** argv)
{
    assert(argc == 1 + 2 * kApps);
    unsigned present = 0;
    for (int i = 2; i < argc; i += 2)
        if (auto* file = std::fopen(argv[i], "rb"))
        {
            ++present;
            std::fclose(file);
        }
    if (!present)
    {
        std::puts("Build the ESP32-S3 standalone packages for the real-image soak");
        return 77;
    }
    assert(present == kApps);
    auto& ws = Boot();
    k::architecture::isa::xtensa::XtensaRelocator relocator;
    sys::TDeckLiveServices services(env.kernel, env.clock, ws, &relocator);
    assert(services.StartAll(0).xipMmuReady);
    env.loader = &services.ImageLoader();
    for (std::size_t i = 0; i < kApps; ++i)
        Install(i, argv[2 * i + 1], argv[2 * i + 2]);
    auto before = env.kernel.PsramPool().Stats().usedPages;
    {
        sys::TDeckDaemonExecutor exec(env.kernel, env.clock, services, env.scratch);
        exec.BindProductionServices();
        exec.SetAppLaunchTrampoline(&Entry);
        exec.SetAppCapabilityCeiling(kRead);
        Soak{services, exec}.Run();
    }
    assert(env.kernel.PsramPool().Stats().usedPages == before);
    std::printf("World1: %zu real packages x %zu rounds, %zu host entries including regressions\n",
                kApps, kRounds, env.launches);
    return 0;
}
