/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer: Verification | Module: TestStage2GbxLoaderMmu | File: TestStage2GbxLoaderMmu.cpp
 */
#include "TestAssert.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string_view>

#include "gbx/Environment/DisplayCompositor/LiveCompositorRuntime.hpp"
#include "gbx/Environment/InitSupervisor/LiveDaemonSupervisor.hpp"
#include "gbx/Environment/NotificationCenterService/LiveNotificationHub.hpp"
#include "gbx/Environment/PackageRegistryService/LivePackageScanner.hpp"
#include "gbx/Foundation/Crc32.hpp"
#include "gbx/Kernel/Abi/Architecture/EspressifEsp32S3/Esp32S3SoC.h"
#include "gbx/Kernel/Abi/Architecture/Xtensa/XtensaIsa.h"
#include "gbx/Kernel/Abi/BinaryFormat/Elf32.h"
#include "gbx/Kernel/Abi/BinaryFormat/ExecutableImage.h"
#include "gbx/Kernel/Abi/Core/SystemCallGate.h"
#include "gbx/Kernel/Architecture/Isa/Xtensa/XtensaRelocator.hpp"
#include "gbx/Kernel/Architecture/Realizations/EspressifEsp32S3/Esp32S3MmuPmsRegs.hpp"
#include "gbx/Kernel/Architecture/Realizations/EspressifEsp32S3/HybridXipMmu.hpp"
#include "gbx/Kernel/ImageLoader/GbxImageLoader.hpp"
#include "gbx/Kernel/ImageLoader/PackageVerifier.hpp"
#include "gbx/Kernel/MemoryManagement/PsramPoolManager.hpp"

extern "C"
{
    // Verifies MMU/PMS, WCL, PSRAM LRU, loader, call gate, and live daemons.
    struct GbxCallGateDispatchHandlers
    {
        void* handlerContext;
        GbxCallGateInvokeFn coreClockHandler, entropyCryptoHandler, syncHandler, memoryHandler,
            processHandler, ipcHandler, vfsHandler, audioHandler, displayHandler, inputHandler;
    };
    void GbxWorldCallGateConfigure(GbxProcessId pid, GbxThreadId tid, std::uint8_t isW0,
                                   GbxCapabilityMask caps,
                                   const GbxCallGateDispatchHandlers* h) noexcept;
    GbxSystemCallTableV1 GbxWorldCallGateMakeTableV1(void) noexcept;
    std::uint64_t GbxWorldCallGateDeniedCount(void) noexcept;
    std::int32_t gbx_world1_entry(const GbxSystemCallTableV1* tbl, std::uint32_t pid,
                                  std::uint32_t ch) noexcept;
}

namespace
{

using namespace gbx::environment::display_compositor;
using namespace gbx::environment::init_supervisor;
using namespace gbx::environment::notification_center_service;
using namespace gbx::environment::package_registry_service;
using namespace gbx::foundation;
using namespace gbx::kernel::architecture;
using namespace gbx::kernel::architecture::isa::xtensa;
using namespace gbx::kernel::architecture::realizations::esp32s3;
using namespace gbx::kernel::loader;
using namespace gbx::kernel::memory;

struct FakeMmuHw
{
    std::array<std::uint32_t, GBX_ESP32S3_MMU_TABLE_ENTRY_COUNT> entries{};
    std::uint32_t iFlushes{0U}, dFlushes{0U}, pmsWrites{0U}, worldTransitions{0U};
};

void TestMmuLayoutPms()
{
    static_assert(Esp32S3MmuLayout::kWorld1IromBase == 0x42400000U &&
                  Esp32S3MmuLayout::kWorld1DromBase == 0x3C480000U &&
                  Esp32S3MmuLayout::kPsramWindowBase == 0x3C800000U &&
                  Esp32S3MmuLayout::kWclTriggerAddrOffset == 0x140U &&
                  Esp32S3MmuLayout::kWclWorldPrepareOffset == 0x144U &&
                  Esp32S3MmuLayout::kWclWorldUpdateOffset == 0x148U);
    static_assert(Esp32S3MmuLayout::IsKernelReservedEntry(0U) &&
                  Esp32S3MmuLayout::IsKernelReservedEntry(27U) &&
                  Esp32S3MmuLayout::IsWorld1CodeEntry(64U) &&
                  Esp32S3MmuLayout::IsWorld1DataEntry(72U) &&
                  Esp32S3MmuLayout::IsPsramEntry(128U) && Esp32S3MmuLayout::IsPsramEntry(255U));
    FakeMmuHw hw{};
    Esp32S3MmuRegisterOps ops{&hw,
                              [](void* c, std::uint16_t idx, std::uint32_t w) noexcept
                              { static_cast<FakeMmuHw*>(c)->entries[idx] = w; },
                              [](void* c, std::uint16_t idx) noexcept
                              { return static_cast<FakeMmuHw*>(c)->entries[idx]; },
                              [](void* c) noexcept { ++static_cast<FakeMmuHw*>(c)->iFlushes; },
                              [](void* c) noexcept { ++static_cast<FakeMmuHw*>(c)->dFlushes; },
                              [](void* c, std::uint8_t, const PmsRegionDescriptor&) noexcept
                              { ++static_cast<FakeMmuHw*>(c)->pmsWrites; },
                              [](void* c, std::uint8_t, std::uintptr_t, std::uint32_t) noexcept
                              { ++static_cast<FakeMmuHw*>(c)->worldTransitions; }};
    Esp32S3MmuPmsController pms{};
    pms.AttachRegisterOps(ops);
    assert(pms.ProgramEntry(24U, GBX_ESP32S3_MMU_ENTRY_VALID_BIT | 10U).code() ==
           StatusCode::AccessDenied);

    HybridXipMmu mmu{};
    assert(mmu.Initialize(8U).is_ok());
    mmu.AttachHardwareController(&pms, Esp32S3MmuLayout::kWorld1IromFirstEntry);
    assert(mmu.MapPage(7U, 0x1234ULL, 0U, 128U, XipBackingKind::kPsramXip,
                       GBX_MEM_PROT_READ | GBX_MEM_PROT_EXECUTE)
               .has_value());
    const std::uint32_t hwWord = pms.ReadHardwareEntry(64U);
    assert((hwWord & Esp32S3MmuLayout::kHwMmuInvalidBit) == 0U &&
           (hwWord & Esp32S3MmuLayout::kHwMmuTargetPsramBit) != 0U);
    assert(hw.iFlushes == 1U && hw.dFlushes == 1U);

    pms.SetActiveWorld1Owner(7U);
    assert(pms.ConfigureWorld1PmsRegion(0U, {GBX_ESP32S3_INTERNAL_DRAM_BASE, 4096U,
                                             GBX_MEM_PROT_READ | GBX_MEM_PROT_WRITE, 0x02U, false})
               .code() == StatusCode::AccessDenied);
    assert(
        pms.ConfigureWorld1PmsRegion(0U, {Esp32S3MmuLayout::kPsramWindowBase, 65536U,
                                          GBX_MEM_PROT_WRITE | GBX_MEM_PROT_EXECUTE, 0x02U, false})
            .code() == StatusCode::WriteXorExecuteViolation);
    assert(pms.ConfigureWorld1PmsRegion(0U, {Esp32S3MmuLayout::kPsramWindowBase, 65536U,
                                             GBX_MEM_PROT_READ | GBX_MEM_PROT_WRITE, 0x02U, false})
               .is_ok());
    assert(pms.CheckWorld1Access(Esp32S3MmuLayout::kPsramWindowBase, 64U, GBX_MEM_PROT_WRITE)
               .is_ok() &&
           pms.CheckWorld1Access(Esp32S3MmuLayout::kPsramWindowBase, 64U, GBX_MEM_PROT_EXECUTE)
                   .code() == StatusCode::AccessDenied);
    assert(pms.PrepareWorld1CallGate(1U, Esp32S3MmuLayout::kWorld1IromBase).is_ok());
    assert(hw.worldTransitions == 1U && mmu.EvictOwner(7U) == 1U &&
           (pms.ReadHardwareEntry(64U) & Esp32S3MmuLayout::kHwMmuInvalidBit) != 0U);
}

struct FakeSdSnapshot
{
    std::array<std::uint8_t, 200000> data{};
    std::size_t size{0U};
    std::array<char, 48> lastPath{};
};

void TestPsramPoolLru()
{
    static std::array<std::uint8_t, 4U * 65536U> psramBacking{};
    static std::array<std::uint8_t, 200000U> scratch{};
    psramBacking.fill(0U);

    ArenaManager arenas{};
    PsramPoolManager pool{arenas};
    assert(pool.Initialize(psramBacking.data(), psramBacking.size()).is_ok());
    const auto a1 = pool.AllocateProcessArena(11U, 65536U, 100ULL, false),
               a2 = pool.AllocateProcessArena(12U, 65536U, 200ULL, false),
               a3 = pool.AllocateProcessArena(13U, 131072U, 300ULL, true);
    assert(a1 && a2 && a3 &&
           pool.AllocateProcessArena(14U, 65536U, 400ULL, false).error().code() ==
               StatusCode::OutOfMemory);
    auto* p1 = static_cast<std::uint8_t*>(a1.value()->Allocate(64U));
    assert(p1 != nullptr);
    p1[0] = 0x5AU;
    p1[63] = 0xA5U;
    const auto p1Offset = static_cast<std::size_t>(p1 - pool.FindLease(11U)->basePointer);

    FakeSdSnapshot sd{};
    StateSnapshotCallbacks cb{
        &sd,
        [](void* c, std::string_view path, std::span<const std::uint8_t> bytes) noexcept -> Status
        {
            auto* s = static_cast<FakeSdSnapshot*>(c);
            std::memcpy(s->lastPath.data(), path.data(), path.size());
            s->lastPath[path.size()] = '\0';
            std::memcpy(s->data.data(), bytes.data(), bytes.size());
            s->size = bytes.size();
            return Status::ok();
        },
        [](void* c, std::string_view, std::span<std::uint8_t> out) noexcept -> Expected<std::size_t>
        {
            auto* s = static_cast<FakeSdSnapshot*>(c);
            std::memcpy(out.data(), s->data.data(), s->size);
            return s->size;
        }};
    const auto reclaimed = pool.ReclaimLruForBytes(65536U, 12U, cb, scratch);
    assert(reclaimed.has_value() && reclaimed.value() == 1U &&
           std::strcmp(sd.lastPath.data(), "/sd/sys/state/11.bin") == 0 &&
           pool.FindLease(11U)->suspended);
    const auto resumed = pool.ResumeProcessFromSd(11U, 500ULL, cb, scratch);
    assert(resumed.has_value() && resumed.value()->VerifyIntegrity().is_ok());
    const std::uint8_t* restoredBase = pool.FindLease(11U)->basePointer;
    assert(restoredBase[p1Offset] == 0x5AU && restoredBase[p1Offset + 63U] == 0xA5U);
    assert(pool.SuspendProcessToSd(11U, cb, scratch).is_ok());
    sd.data[sd.size - 1U] ^= 0xFFU;
    assert(!pool.ResumeProcessFromSd(11U, 600ULL, cb, scratch).has_value());
}

std::size_t BuildValidGbxPackage(std::span<std::uint8_t> outBuf)
{
    constexpr std::size_t kElfSize = 0x2200U;
    std::array<std::uint8_t, kElfSize> elf{};
    GbxElf32Header eh{};
    std::memcpy(eh.ident,
                "\x7f"
                "ELF\x01\x01\x01",
                7U);
    eh.type = GBX_ELF_TYPE_DYN;
    eh.machine = GBX_ELF_MACHINE_XTENSA;
    eh.version = 1U;
    eh.entry = 0x1020U;
    eh.phoff = eh.ehsize = sizeof(eh);
    eh.phentsize = sizeof(GbxElf32ProgramHeader);
    eh.phnum = 2U;
    const GbxElf32ProgramHeader phText{
        GBX_ELF_PT_LOAD, 0x1000U, 0x1000U, 0x1000U, 0x100U, 0x100U, GBX_ELF_PF_R | GBX_ELF_PF_X,
        0x1000U};
    const GbxElf32ProgramHeader phData{
        GBX_ELF_PT_LOAD, 0x2000U, 0x2000U, 0x2000U, 0x80U, 0x100U, GBX_ELF_PF_R | GBX_ELF_PF_W,
        0x1000U};
    std::memcpy(elf.data(), &eh, sizeof(eh));
    std::memcpy(elf.data() + eh.phoff, &phText, sizeof(phText));
    std::memcpy(elf.data() + eh.phoff + sizeof(phText), &phData, sizeof(phData));
    GbxPackageHeader pkg{};
    pkg.magic = GBX_PACKAGE_MAGIC;
    pkg.format_version = GBX_PACKAGE_FORMAT_VERSION;
    pkg.target_elf_machine = GBX_ELF_MACHINE_XTENSA;
    pkg.min_kernel_abi =
        GbxAbiVersion{GBX_ABI_VERSION_MAJOR, GBX_ABI_VERSION_MINOR, GBX_ABI_VERSION_PATCH, 0U};
    pkg.content_hash64 = 0xCAFEBABEULL;
    pkg.elf_offset = static_cast<std::uint32_t>(sizeof(GbxPackageHeader));
    pkg.elf_size = static_cast<std::uint32_t>(kElfSize);
    pkg.manifest.struct_size = sizeof(GbxExecutableImageManifest);
    std::memcpy(pkg.manifest.image_identifier, "notes", 6U);
    pkg.manifest.main_stack_bytes = 8192U;
    pkg.manifest.user_heap_quota_bytes = 65536U;
    pkg.manifest.capabilities.struct_size = sizeof(GbxCapabilityProfile);
    pkg.manifest.capabilities.mask = GBX_CAP_VFS_READ | GBX_CAP_IPC_ENDPOINT_CONNECT;
    pkg.payload_crc32 = Crc32::Compute(elf);
    pkg.header_crc32 = PackageVerifier::ComputeHeaderCrc32(pkg);
    std::memcpy(outBuf.data(), &pkg, sizeof(pkg));
    std::memcpy(outBuf.data() + sizeof(pkg), elf.data(), kElfSize);
    return sizeof(pkg) + kElfSize;
}

GbxStatus CountSyscall(void* c, const GbxSystemCallFrame*, std::uintptr_t* o0,
                       std::uintptr_t*) noexcept
{
    ++(*static_cast<std::uint32_t*>(c));
    if (o0 != nullptr)
    {
        *o0 = 12345U;
    }
    return GBX_STATUS_OK;
}

void VerifyCallGateRoutes(const GbxSystemCallTableV1& table, std::uint32_t& count)
{
    std::uintptr_t out0 = 0U, out1 = 0U;
    GbxSystemCallFrame frame{};
    frame.syscall_number = GBX_SYSCALL_SYSTEM_REBOOT;
    assert(table.invoke(table.gate_context, &frame, &out0, &out1) != 0);
    assert(GbxWorldCallGateDeniedCount() == 1U);
    for (const std::uint32_t sc : {GBX_SYSCALL_ENTROPY_READ, GBX_SYSCALL_MEMORY_GEOMETRY,
                                   GBX_SYSCALL_CHANNEL_SEND_PULSE, GBX_SYSCALL_VFS_OPEN})
    {
        frame.syscall_number = sc;
        assert(table.invoke(table.gate_context, &frame, &out0, &out1) == 0);
    }
    frame.syscall_number = GBX_SYSCALL_VFS_IOCTL;
    for (const std::uint32_t tag : {1U, 2U, 3U})
    {
        frame.flags = (tag << 28U);
        assert(table.invoke(table.gate_context, &frame, &out0, &out1) == 0);
    }
    assert(count == 7U);
}

void TestRealManifestCallGate(std::uint32_t& count, GbxSystemCallTableV1& outTable)
{
    const std::string_view kRealManifest =
        R"({"app_id":"gbx.telegram","psram_quota_bytes":524288,"main_thread_stack_bytes":16384,"capabilities":["display.access","input.consume","net.client","ui.notification_post"]})";
    const auto rp = GbxImageLoader::ParseManifestJson(kRealManifest);
    assert(rp && rp->stackBytes == 16384U && rp->capabilityTokenCount == 4U);
    static const GbxCallGateDispatchHandlers handlers{
        &count,        &CountSyscall, &CountSyscall, &CountSyscall, &CountSyscall, &CountSyscall,
        &CountSyscall, &CountSyscall, &CountSyscall, &CountSyscall, &CountSyscall};
    GbxWorldCallGateConfigure(21U, 1U, 0U, GBX_CAP_VFS_READ | GBX_CAP_IPC_ENDPOINT_CONNECT,
                              &handlers);
    outTable = GbxWorldCallGateMakeTableV1();
    VerifyCallGateRoutes(outTable, count);
}

void TestGbxLoaderCallGate()
{
    std::uint32_t count = 0U;
    GbxSystemCallTableV1 table{};
    TestRealManifestCallGate(count, table);

    static std::array<std::uint8_t, 4U * 65536U> psramBuf{};
    static std::array<std::uint8_t, 16384U> pkgBuf{};
    static std::array<char, 256U> manBuf{};
    const auto pkgSize = BuildValidGbxPackage(pkgBuf);
    const std::string_view kManifest =
        R"({"id":"notes","psram_quota_bytes":131072,"stack_bytes":8192,"capabilities":0xffffffff})";
    ArenaManager arenas{};
    PsramPoolManager pool{arenas};
    HybridXipMmu mmu{};
    XtensaRelocator reloc{};
    assert(pool.Initialize(psramBuf.data(), psramBuf.size()).is_ok() && mmu.Initialize(8U).is_ok());
    XipMmuBridge bridge{&mmu,
                        [](void* c, GbxProcessId owner, std::uint64_t hash, std::uint16_t pageIdx,
                           std::uint16_t backing, std::uintptr_t, std::size_t, GbxXipPlacement pl,
                           GbxMemoryProtection prot) noexcept -> Status
                        {
                            const auto kind = (pl == GBX_XIP_FLASH_CACHE)
                                                  ? XipBackingKind::kFlashXip
                                                  : XipBackingKind::kPsramXip;
                            const auto res = static_cast<HybridXipMmu*>(c)->MapPage(
                                owner, hash, pageIdx, backing, kind, prot);
                            return res.has_value() ? Status::ok() : res.error();
                        },
                        [](void* c, GbxProcessId owner) noexcept
                        { (void)static_cast<HybridXipMmu*>(c)->EvictOwner(owner); }, nullptr};
    struct FakeFs
    {
        std::span<const std::uint8_t> pkg;
        std::string_view manifest;
    } fakeFs{std::span<const std::uint8_t>{pkgBuf.data(), pkgSize}, kManifest};
    ImageStorageReader reader{&fakeFs,
                              [](void* c, std::string_view path,
                                 std::span<std::uint8_t> out) noexcept -> Expected<std::size_t>
                              {
                                  auto* f = static_cast<FakeFs*>(c);
                                  if (path == "/sd/apps/notes/manifest.json")
                                  {
                                      std::memcpy(out.data(), f->manifest.data(),
                                                  f->manifest.size());
                                      return f->manifest.size();
                                  }
                                  if (path == "/sd/apps/notes/app.gbx")
                                  {
                                      std::memcpy(out.data(), f->pkg.data(), f->pkg.size());
                                      return f->pkg.size();
                                  }
                                  return unexpected(Status{StatusCode::NotFound});
                              }};
    GbxImageLoader loader{bridge, reloc, pool};
    const std::array<RelocationEntry, 1> rels{{{0U, GBX_XTENSA_RELOC_RELATIVE, 0U, 0x40}}};
    std::int32_t exitCode = -99;
    const auto loaded = loader.LoadFromSd(
        "notes", 21U, 1U, reader, pkgBuf, manBuf, table,
        GBX_CAP_VFS_READ | GBX_CAP_IPC_ENDPOINT_CONNECT, rels,
        [](std::uintptr_t, const GbxSystemCallTableV1* tbl, GbxProcessId pid,
           GbxHandle ch) noexcept -> std::int32_t { return gbx_world1_entry(tbl, pid, ch); },
        exitCode, 100ULL);
    assert(loaded && exitCode == 0 && loader.ActiveCount() == 1U && count == 10U &&
           mmu.Stats().usedSlotCount == 2U &&
           loaded->entryVirtualAddress == (loaded->codeVirtualBase + 0x20U) &&
           loaded->dataVirtualBase ==
               reinterpret_cast<std::uintptr_t>(pool.FindLease(21U)->basePointer) + 65536U);
    loader.TeardownProcess(21U);
    assert(loader.ActiveCount() == 0U && !mmu.Stats().usedSlotCount && !pool.Stats().usedPages);
}

void TestLiveEnvironmentServices()
{
    struct SupCtx
    {
        std::uint32_t starts{0U};
        bool healthy{true};
    } supCtx{};
    DaemonIpcCallbacks ipc{&supCtx,
                           [](void* c, std::string_view, std::string_view) noexcept -> Status
                           {
                               ++static_cast<SupCtx*>(c)->starts;
                               return Status::ok();
                           },
                           nullptr, [](void* c, std::string_view) noexcept
                           { return static_cast<SupCtx*>(c)->healthy; }};
    LiveDaemonSupervisor sup{ipc, BackoffScheduleConfig{10ULL, 100ULL, 5000ULL, 3U}};
    ServiceUnitDescriptor u1{}, u2{};
    (void)u1.name.assign("pkgd");
    (void)u2.name.assign("notifd");
    u1.criticality = u2.criticality = UnitCriticality::Restartable;
    assert(sup.RegisterDaemon(u1, "/flash/apps/pkgd.gbx").is_ok() &&
           sup.RegisterDaemon(u2, "/flash/apps/notifd.gbx").is_ok() &&
           sup.AddDependency("notifd", "pkgd").is_ok() && sup.BootAll(0ULL).value() == 2U &&
           supCtx.starts == 2U);
    supCtx.healthy = false;
    assert(sup.Tick(10ULL).unhealthyCount == 2U);
    supCtx.healthy = true;
    assert(sup.Tick(25ULL).runningCount == 2U && supCtx.starts == 4U);
    PackageRegistryIndex idx{};
    LivePackageScanner scanner{idx};
    PackageScanFsCallbacks fs{
        nullptr,
        [](void*, std::string_view dir,
           std::span<ScannedFileEntry> out) noexcept -> Expected<std::size_t>
        {
            (void)out[0].fullPath.assign(dir == "/flash/apps" ? "/flash/apps/shell.gbx"
                                                              : "/sd/apps/notes");
            out[0].isDirectory = (dir != "/flash/apps");
            return 1U;
        },
        [](void*, std::string_view, std::span<std::uint8_t> out) noexcept -> Expected<std::size_t>
        {
            out[0] = 0x47U;
            out[1] = 0x42U;
            return 2U;
        }};
    std::array<std::uint8_t, 64> fileScratch{};
    const auto scan = scanner.ScanAll(fs, fileScratch);
    assert(scan.flashPackagesFound == 1U && scan.sdPackagesFound == 1U &&
           scan.registeredCount == 2U && idx.FindPackage("shell")->pinnedFlashXip &&
           !idx.FindPackage("notes")->pinnedFlashXip);
}

void TestLiveNotificationsCompositor()
{
    struct UiCtx
    {
        LiveCompositorRuntime compositor{};
        std::uint32_t sounds{0U};
    } ui{};
    NotificationOutputSinks sinks{
        &ui,
        [](void* c, std::string_view t, AlertPriority, std::uint64_t id, std::uint64_t ms) noexcept
        { static_cast<UiCtx*>(c)->compositor.ShowBanner(t, id, ms); },
        [](void* c, std::uint16_t n, bool p) noexcept
        { static_cast<UiCtx*>(c)->compositor.SetUnreadBadgeCount(n, p); },
        [](void* c, AlertPriority) noexcept { ++static_cast<UiCtx*>(c)->sounds; }};
    LiveNotificationHub hub{sinks};
    NotificationItem msg{};
    (void)msg.appId.assign("mesh");
    (void)msg.title.assign("Node A");
    (void)msg.body.assign("Ping");
    msg.priority = AlertPriority::PriorityDirect;
    msg.requestAudibleCue = true;
    msg.createdAtMs = 100ULL;
    assert(hub.Publish(msg) && ui.sounds == 1U && ui.compositor.Snapshot().unreadBadgeCount == 1U);
    static std::array<std::uint16_t, 320U * 240U> fb{};
    gbx::api::graphics::Rgb565Canvas canvas{fb, 320U, 240U};
    assert(ui.compositor.RenderFrame(canvas, 200ULL).m_dirtySpanCount > 0U &&
           ui.compositor.RenderFrame(canvas, 4000ULL).m_dirtySpanCount == 1U &&
           !ui.compositor.ActiveBanner().visible);
}

} // namespace

int main()
{
    TestMmuLayoutPms();
    TestPsramPoolLru();
    TestGbxLoaderCallGate();
    TestLiveEnvironmentServices();
    TestLiveNotificationsCompositor();
    std::puts("TestStage2GbxLoaderMmu: ALL PASSED");
    return 0;
}
