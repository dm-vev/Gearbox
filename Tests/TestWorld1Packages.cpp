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
    std::size_t pages = 0;
    XipMmuBridge bridge{
        &pages,
        [](void* p, GbxProcessId, std::uint64_t, std::uint16_t, std::uint16_t, std::uintptr_t,
           std::size_t, GbxXipPlacement, GbxMemoryProtection) noexcept -> Status
        {
            ++*static_cast<std::size_t*>(p);
            return {};
        },
        [](void* p, GbxProcessId) noexcept { *static_cast<std::size_t*>(p) = 0; }, nullptr};
    GbxImageLoader loader{bridge, reloc, pool};
    GbxSystemCallTableV1 table{
        sizeof(GbxSystemCallTableV1),
        {1, 0, 0, 0},
        nullptr,
        [](void*, const GbxSystemCallFrame*, std::uintptr_t*, std::uintptr_t*) -> GbxStatus
        { return static_cast<GbxStatus>(StatusCode::NotSupported); }};
    std::array<char, GbxImageLoader::kManifestScratchBytes> scratch{};
    std::int32_t code = -1;
    auto load = [&]()
    {
        return loader.LoadFromSd(parsed->appId.view(), 42, 0, {nullptr, &Input}, image, scratch,
                                 table, GBX_CAP_VFS_READ, {}, nullptr, code, 0);
    };
    auto loaded = load();
    if (!loaded)
        std::fprintf(stderr, "%s failed with %d\n", manifest, loaded.error().raw());
    assert(loaded && code == 0 && pages >= 2 && loaded->active &&
           manager.FindArena(42)->VerifyIntegrity());
    loader.TeardownProcess(42);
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
