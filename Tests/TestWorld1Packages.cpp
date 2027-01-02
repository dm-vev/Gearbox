// Verification — load every shipped manifest through the storage entrypoint.
#include "SyntheticGbxPackage.hpp"
#include "gbx/Kernel/Architecture/Isa/Xtensa/XtensaRelocator.hpp"
#include "gbx/Kernel/ImageLoader/GbxImageLoader.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>

namespace
{
using namespace gbx::kernel;
using namespace gbx::foundation;
using namespace gbx::kernel::loader;
struct Fixture
{
    std::array<std::uint8_t, 512U * 1024U> image{};
    std::array<std::uint8_t, GbxImageLoader::kManifestScratchBytes> manifest{};
    std::size_t size{}, length{};
};
static Fixture files;
static std::array<std::uint8_t, 4U * 1024U * 1024U> arena;
static std::array<std::uint8_t, 512U * 1024U> image;
std::size_t Read(const char* path, std::span<std::uint8_t> dst)
{
    auto* stream = std::fopen(path, "rb");
    assert(stream);
    const auto n = std::fread(dst.data(), 1, dst.size(), stream);
    assert(n && std::fgetc(stream) == EOF && !std::ferror(stream));
    std::fclose(stream);
    return n;
}
Expected<std::size_t> Input(void*, std::string_view name, std::span<std::uint8_t> out) noexcept
{
    const bool meta = name.ends_with("/manifest.json");
    const auto size = meta ? files.length : files.size;
    if (out.size() < size)
        return Status{StatusCode::BufferTooSmall};
    std::memcpy(out.data(), meta ? files.manifest.data() : files.image.data(), size);
    return size;
}
void Synthetic(const ParsedAppManifest& parsed)
{
    files.size = gbx::test_wave3::BuildValidGbxPackage(files.image, GBX_CAP_NONE);
    GbxPackageHeader h{};
    std::memcpy(&h, files.image.data(), sizeof(h));
    std::memset(h.manifest.image_identifier, 0, sizeof(h.manifest.image_identifier));
    std::memcpy(h.manifest.image_identifier, parsed.appId.view().data(), parsed.appId.size());
    h.manifest.main_stack_bytes = parsed.stackBytes;
    h.header_crc32 = PackageVerifier::ComputeHeaderCrc32(h);
    std::memcpy(files.image.data(), &h, sizeof(h));
}
void CheckManifest()
{
    for (const auto invalid :
         {R"({"id":"app","stack_bytes":4})", R"({"id":"app","psram_quota_bytes":65536})",
          R"({"id":"app","psram_quota_bytes":0,"stack_bytes":8192})",
          R"({"id":"app","psram_quota_bytes":65536,"stack_bytes":-1})",
          R"({"id":"app","psram_quota_bytes":65536,"stack_bytes":"bad"})",
          R"({"id":"app","psram_quota_bytes":65536,"stack_bytes":18446744073709551616})",
          R"({"id":"app","psram_quota_bytes":4294967296,"stack_bytes":8192})",
          R"({"id":"app","psram_quota_bytes":4194305,"stack_bytes":8192})",
          R"({"id":"app","psram_quota_bytes":65536,"stack_bytes":65537})",
          R"({"id":"app","psram_quota_bytes":65536,"stack_bytes":1,"main_thread_stack_bytes":2})",
          R"({"id":"app","psram_quota_bytes":65536,"stack_bytes":8192,"capabilities":[4]})",
          R"({"id":"app","psram_quota_bytes":65536,"stack_bytes":8192,"capabilities":["a",]})",
          R"({"id":"app","psram_quota_bytes":65536,"stack_bytes":8192,"capabilities":["a" "b"]})",
          R"({"id":"app","psram_quota_bytes":65536,"stack_bytes":8192,"capabilities":[1,"a"]})",
          R"({"id":"app","meta":{"psram_quota_bytes":65536},"stack_bytes":8192})",
          R"({"id":"app","id":"other","psram_quota_bytes":65536,"stack_bytes":8192})",
          R"({"id":"../app","psram_quota_bytes":65536,"stack_bytes":8192})"})
        assert(!GbxImageLoader::ParseManifestJson(invalid));
    const auto noScope = GbxImageLoader::ParseManifestJson(
        R"({"id":"x","psram_quota_bytes":65536,"stack_bytes":8192,"label":"read_write","capabilities":[]})");
    assert(noScope && !noScope->capabilities);
    const auto read = GbxImageLoader::ParseManifestJson(
        R"({"app_id":"x","psram_quota_bytes":4194304,"main_thread_stack_bytes":262144,
            "capabilities":["service"],"directory_scopes":[{"access":"read_only","path":"/sd/x"}]})");
    assert(read && read->capabilities == GBX_CAP_VFS_READ);
    GbxCapabilityProfile profile{};
    profile.mask = GBX_CAP_VFS_READ;
    assert(!read->Allows(profile));
    profile.rule_count = 1;
    profile.rules[0] = read->scopes[0];
    assert(read->Allows(profile));
    profile.rules[0].pattern[4] = 'y';
    assert(!read->Allows(profile));
}

std::int32_t ExitDuringEntry(std::uintptr_t, const GbxSystemCallTableV1* table, GbxProcessId pid,
                             GbxHandle) noexcept
{
    static_cast<GbxImageLoader*>(table->gate_context)->TeardownProcess(pid);
    return 0;
}

struct Mappings
{
    std::size_t pages{};
    bool reject{};

    XipMmuBridge Bridge() noexcept
    {
        return {
            this,
            [](void* p, GbxProcessId, std::uint64_t, std::uint16_t, std::uint16_t, std::uintptr_t,
               std::size_t, GbxXipPlacement, GbxMemoryProtection) noexcept -> Status
            {
                auto& state = *static_cast<Mappings*>(p);
                if (state.reject && state.pages)
                    return StatusCode::AddressSpaceExhausted;
                ++state.pages;
                return {};
            },
            [](void* p, GbxProcessId) noexcept { static_cast<Mappings*>(p)->pages = 0; }, nullptr};
    }
};
void Load(const char* manifest, const char* binary)
{
    files.length = Read(manifest, files.manifest);
    const auto parsed = GbxImageLoader::ParseManifestJson(
        {reinterpret_cast<const char*>(files.manifest.data()), files.length});
    assert(parsed && parsed->stackBytes && parsed->psramQuotaBytes);
    if (binary)
        files.size = Read(binary, files.image);
    else
        Synthetic(*parsed);
    memory::ArenaManager manager;
    memory::PsramPoolManager pool{manager};
    assert(pool.Initialize(arena.data(), arena.size()));
    architecture::isa::xtensa::XtensaRelocator reloc;
    Mappings mappings{};
    const auto& pages = mappings.pages;
    GbxImageLoader loader{mappings.Bridge(), reloc, pool};
    GbxSystemCallTableV1 table{
        sizeof(GbxSystemCallTableV1),
        {1, 0, 0, 0},
        nullptr,
        [](void*, const GbxSystemCallFrame*, std::uintptr_t*, std::uintptr_t*) -> GbxStatus
        { return static_cast<GbxStatus>(StatusCode::NotSupported); }};
    std::array<char, GbxImageLoader::kManifestScratchBytes> scratch{};
    std::int32_t code = -1;
    table.gate_context = &loader;
    auto load = [&](AppLaunchFn entry = nullptr, BindGateFn bind = {})
    {
        return loader.LoadFromSd(parsed->appId.view(), 42, 0, {nullptr, &Input}, image, scratch,
                                 table, GBX_CAP_VFS_READ, {}, entry, code, 0, bind);
    };
    auto loaded = load();
    if (!loaded)
        std::fprintf(stderr, "%s failed with %d\n", manifest, loaded.error().raw());
    assert(loaded && code == 0 && pages >= 2 && loaded->active &&
           manager.FindArena(42)->VerifyIntegrity());
    assert(!load() && loader.ActiveCount() == 1 && pool.Stats().activeProcesses == 1);
    loader.TeardownProcess(42);
    loader.TeardownProcess(42);
    bool called = false;
    auto deny = [&]() noexcept -> void*
    {
        called = true;
        return nullptr;
    };
    mappings.reject = true;
    assert(load(nullptr, deny).error().code() == StatusCode::AddressSpaceExhausted);
    assert(!called && !pages && !pool.FindLease(42) && !manager.ActiveArenaCount() &&
           !loader.ActiveCount());
    mappings.reject = false;
    assert(load(nullptr, deny).error().code() == StatusCode::QuotaExceeded);
    assert(called && !pages && !pool.FindLease(42) && !manager.ActiveArenaCount() &&
           !loader.ActiveCount());
    auto exited = load(&ExitDuringEntry);
    assert(exited && !exited->active && !exited->stackBase && !exited->boundSyscallTable.invoke);
    auto failed = load([](std::uintptr_t, const GbxSystemCallTableV1*, GbxProcessId,
                          GbxHandle) noexcept -> std::int32_t { return 7; });
    assert(!failed && failed.error().code() == StatusCode::ProcessFaulted && code == 7);
    assert(!pages && !pool.Stats().usedPages && !loader.ActiveCount());
    table.abi_version.major = 2;
    assert(load().error().code() == StatusCode::AbiVersionMismatch);
    table.abi_version.major = 1;
    files.image[files.size - 1] ^= 1;
    assert(load().error().code() == StatusCode::ChecksumMismatch);
    assert(!pages && !pool.Stats().usedPages);
}
} // namespace
int main(int argc, char** argv)
{
    CheckManifest();
    if (argc == 3)
        Load(argv[1], argv[2]);
    else
    {
        assert(argc == 19);
        for (int i = 1; i < argc; ++i)
            Load(argv[i], nullptr);
        std::puts("Loaded all 18 application manifests");
    }
}
