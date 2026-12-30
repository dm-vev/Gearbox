/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestImageLoaderIsolation.cpp
 *
 * Unit tests for .gbx image validation, relocation, and World1 sandbox limits.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>

#define GBX_CHECK(expr)                                                                            \
    do                                                                                             \
    {                                                                                              \
        if (!(expr))                                                                               \
        {                                                                                          \
            (void)std::fprintf(stderr, "TestImageLoaderIsolation failed at %s:%d: %s\n", __FILE__, \
                               __LINE__, #expr);                                                   \
            std::abort();                                                                          \
        }                                                                                          \
    } while (0)

#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Crc32.hpp"
#include "gbx/Kernel/Abi/Architecture/EspressifEsp32S3/Esp32S3SoC.h"
#include "gbx/Kernel/Abi/Architecture/HostCpu/HostCpuIsa.h"
#include "gbx/Kernel/Abi/Architecture/Xtensa/XtensaIsa.h"
#include "gbx/Kernel/Architecture/Isa/HostCpu/HostRelocator.hpp"
#include "gbx/Kernel/Architecture/Isa/Xtensa/XtensaRelocator.hpp"
#include "gbx/Kernel/Architecture/Realizations/EspressifEsp32S3/HybridXipMmu.hpp"
#include "gbx/Kernel/Core/WorldCallGate.hpp"
#include "gbx/Kernel/ImageLoader/ElfSegmentValidator.hpp"
#include "gbx/Kernel/ImageLoader/PackageVerifier.hpp"

namespace
{

using gbx::foundation::Expected;
using gbx::foundation::Status;
using gbx::foundation::StatusCode;
using gbx::kernel::architecture::RelocationEntry;
using gbx::kernel::architecture::SymbolAddressResolver;
using gbx::kernel::architecture::isa::host::HostRelocator;
using gbx::kernel::architecture::isa::xtensa::XtensaRelocator;
using gbx::kernel::architecture::realizations::esp32s3::HybridXipMmu;
using gbx::kernel::architecture::realizations::esp32s3::XipBackingKind;
using gbx::kernel::core::ArenaTeardownCallback;
using gbx::kernel::core::CallerContext;
using gbx::kernel::core::ExecutionWorld;
using gbx::kernel::core::FaultRecord;
using gbx::kernel::core::WorldCallGate;
using gbx::kernel::loader::ElfSegmentValidator;
using gbx::kernel::loader::PackageVerifier;
using gbx::kernel::loader::ValidatedSegmentInfo;

struct FakeElfImage
{
    std::array<std::uint8_t, 16384> bytes{};
    std::size_t size{0U};
};

FakeElfImage BuildTestElf(std::uint16_t machine, std::uint32_t textFlags, std::uint32_t dataFlags,
                          std::uint32_t stackFlags, std::uint32_t dataVaddr)
{
    FakeElfImage image{};
    GbxElf32Header eh{};
    eh.ident[0] = GBX_ELF_MAGIC0;
    eh.ident[1] = GBX_ELF_MAGIC1;
    eh.ident[2] = GBX_ELF_MAGIC2;
    eh.ident[3] = GBX_ELF_MAGIC3;
    eh.ident[4] = GBX_ELF_CLASS_32;
    eh.ident[5] = GBX_ELF_DATA_LSB;
    eh.ident[6] = 1U;
    eh.type = GBX_ELF_TYPE_DYN;
    eh.machine = machine;
    eh.version = 1U;
    eh.entry = 0x1020U;
    eh.phoff = sizeof(GbxElf32Header);
    eh.ehsize = sizeof(GbxElf32Header);
    eh.phentsize = sizeof(GbxElf32ProgramHeader);
    eh.phnum = 3U;

    GbxElf32ProgramHeader phText{};
    phText.type = GBX_ELF_PT_LOAD;
    phText.offset = 0x1000U;
    phText.vaddr = 0x1000U;
    phText.paddr = 0x1000U;
    phText.filesz = 0x200U;
    phText.memsz = 0x200U;
    phText.flags = textFlags;
    phText.align = 0x1000U;

    GbxElf32ProgramHeader phData{};
    phData.type = GBX_ELF_PT_LOAD;
    phData.offset = 0x2000U;
    phData.vaddr = dataVaddr;
    phData.paddr = dataVaddr;
    phData.filesz = 0x100U;
    phData.memsz = 0x300U;
    phData.flags = dataFlags;
    phData.align = 0x1000U;

    GbxElf32ProgramHeader phStack{};
    phStack.type = GBX_ELF_PT_GNU_STACK;
    phStack.flags = stackFlags;

    std::memcpy(image.bytes.data(), &eh, sizeof(eh));
    std::memcpy(image.bytes.data() + eh.phoff, &phText, sizeof(phText));
    std::memcpy(image.bytes.data() + eh.phoff + sizeof(phText), &phData, sizeof(phData));
    std::memcpy(image.bytes.data() + eh.phoff + 2U * sizeof(phText), &phStack, sizeof(phStack));
    image.size = 0x3000U;
    return image;
}

void TestElfSegmentValidator()
{
    const FakeElfImage valid =
        BuildTestElf(GBX_ELF_MACHINE_XTENSA, GBX_ELF_PF_R | GBX_ELF_PF_X,
                     GBX_ELF_PF_R | GBX_ELF_PF_W, GBX_ELF_PF_R | GBX_ELF_PF_W, 0x2000U);
    const std::span<const std::uint8_t> span{valid.bytes.data(), valid.size};

    const auto hdr = ElfSegmentValidator::ValidateHeader(span, GBX_ELF_MACHINE_XTENSA);
    GBX_CHECK(hdr.has_value());

    std::array<ValidatedSegmentInfo, 4> segments{};
    const auto summary = ElfSegmentValidator::ValidateSegments(span, hdr.value(), segments);
    GBX_CHECK(summary.has_value());
    GBX_CHECK(summary.value().loadSegmentCount == 2U);
    GBX_CHECK(summary.value().entryPointExecutable);

    // Wrong machine rejected.
    const auto wrongMachine = ElfSegmentValidator::ValidateHeader(span, GBX_ELF_MACHINE_X86_64);
    GBX_CHECK(!wrongMachine.has_value());

    // W^X on PT_LOAD rejected.
    const FakeElfImage wxText =
        BuildTestElf(GBX_ELF_MACHINE_XTENSA, GBX_ELF_PF_R | GBX_ELF_PF_W | GBX_ELF_PF_X,
                     GBX_ELF_PF_R | GBX_ELF_PF_W, GBX_ELF_PF_R | GBX_ELF_PF_W, 0x2000U);
    const auto wxRes = ElfSegmentValidator::ValidateSegments(
        std::span<const std::uint8_t>{wxText.bytes.data(), wxText.size}, hdr.value(), segments);
    GBX_CHECK(!wxRes.has_value() && wxRes.error().code() == StatusCode::WriteXorExecuteViolation);

    // Executable PT_GNU_STACK rejected.
    const FakeElfImage execStack = BuildTestElf(
        GBX_ELF_MACHINE_XTENSA, GBX_ELF_PF_R | GBX_ELF_PF_X, GBX_ELF_PF_R | GBX_ELF_PF_W,
        GBX_ELF_PF_R | GBX_ELF_PF_W | GBX_ELF_PF_X, 0x2000U);
    const auto stackRes = ElfSegmentValidator::ValidateSegments(
        std::span<const std::uint8_t>{execStack.bytes.data(), execStack.size}, hdr.value(),
        segments);
    GBX_CHECK(!stackRes.has_value() &&
              stackRes.error().code() == StatusCode::WriteXorExecuteViolation);

    // Misaligned PT_LOAD offset vs vaddr rejected.
    const FakeElfImage misaligned =
        BuildTestElf(GBX_ELF_MACHINE_XTENSA, GBX_ELF_PF_R | GBX_ELF_PF_X,
                     GBX_ELF_PF_R | GBX_ELF_PF_W, GBX_ELF_PF_R | GBX_ELF_PF_W, 0x1100U);
    const auto alignRes = ElfSegmentValidator::ValidateSegments(
        std::span<const std::uint8_t>{misaligned.bytes.data(), misaligned.size}, hdr.value(),
        segments);
    GBX_CHECK(!alignRes.has_value() && alignRes.error().code() == StatusCode::InvalidAlignment);

    // Overlapping PT_LOAD ranges with congruent offset/vaddr alignment rejected.
    FakeElfImage overlap = misaligned;
    GbxElf32ProgramHeader phOverlap{};
    std::memcpy(&phOverlap, overlap.bytes.data() + sizeof(GbxElf32Header) + sizeof(phOverlap),
                sizeof(phOverlap));
    phOverlap.offset = 0x1100U;
    std::memcpy(overlap.bytes.data() + sizeof(GbxElf32Header) + sizeof(phOverlap), &phOverlap,
                sizeof(phOverlap));
    const auto ovRes = ElfSegmentValidator::ValidateSegments(
        std::span<const std::uint8_t>{overlap.bytes.data(), overlap.size}, hdr.value(), segments);
    GBX_CHECK(!ovRes.has_value() && ovRes.error().code() == StatusCode::RegionOverlap);
}

void TestPackageVerifier()
{
    std::array<std::uint8_t, sizeof(GbxPackageHeader) + 64U> pkg{};
    GbxPackageHeader header{};
    header.magic = GBX_PACKAGE_MAGIC;
    header.format_version = GBX_PACKAGE_FORMAT_VERSION;
    header.target_elf_machine = GBX_ELF_MACHINE_XTENSA;
    header.min_kernel_abi =
        GbxAbiVersion{GBX_ABI_VERSION_MAJOR, GBX_ABI_VERSION_MINOR, GBX_ABI_VERSION_PATCH, 0U};
    header.elf_offset = static_cast<std::uint32_t>(sizeof(GbxPackageHeader));
    header.elf_size = 64U;
    header.manifest.struct_size = sizeof(GbxExecutableImageManifest);
    std::memcpy(header.manifest.image_identifier, "sample.app", 11U);
    header.manifest.main_stack_bytes = 8192U;
    header.manifest.user_heap_quota_bytes = 65536U;
    header.manifest.capabilities.struct_size = sizeof(GbxCapabilityProfile);
    header.manifest.capabilities.mask = GBX_CAP_VFS_READ | GBX_CAP_IPC_ENDPOINT_CONNECT;

    const std::span<std::uint8_t> payload{pkg.data() + sizeof(GbxPackageHeader), 64U};
    for (std::size_t i = 0U; i < payload.size(); ++i)
    {
        payload[i] = static_cast<std::uint8_t>(i + 1U);
    }
    header.payload_crc32 = gbx::foundation::Crc32::Compute(payload);
    header.header_crc32 = PackageVerifier::ComputeHeaderCrc32(header);
    std::memcpy(pkg.data(), &header, sizeof(header));

    const GbxCapabilityMask ceiling =
        GBX_CAP_VFS_READ | GBX_CAP_VFS_WRITE | GBX_CAP_IPC_ENDPOINT_CONNECT;
    const auto ok = PackageVerifier::VerifyPackage(pkg, ceiling);
    GBX_CHECK(ok.has_value());
    GBX_CHECK(ok.value().effectiveCapabilities ==
              (GBX_CAP_VFS_READ | GBX_CAP_IPC_ENDPOINT_CONNECT));

    // Capability ceiling violation rejected.
    const auto denied = PackageVerifier::VerifyPackage(pkg, GBX_CAP_VFS_READ);
    GBX_CHECK(!denied.has_value() && denied.error().code() == StatusCode::CapabilityMissing);

    // Payload corruption caught by CRC-32.
    pkg[sizeof(GbxPackageHeader) + 5U] ^= 0x55U;
    const auto badCrc = PackageVerifier::VerifyPackage(pkg, ceiling);
    GBX_CHECK(!badCrc.has_value() && badCrc.error().code() == StatusCode::ChecksumMismatch);

    // Bad magic rejected.
    pkg[0] = 0xFFU;
    const auto badMagic = PackageVerifier::VerifyPackage(pkg, ceiling);
    GBX_CHECK(!badMagic.has_value() && badMagic.error().code() == StatusCode::InvalidPackageMagic);
}

void TestRelocators()
{
    std::array<std::uint8_t, 32> hostSeg{};
    HostRelocator x64(GBX_ELF_MACHINE_X86_64);
    GBX_CHECK(x64.supported_elf_machine() == GBX_ELF_MACHINE_X86_64);

    auto symResolver = [](std::uint32_t idx) noexcept -> Expected<std::uintptr_t>
    {
        return idx == 1U ? Expected<std::uintptr_t>{0x40001000U}
                         : Expected<std::uintptr_t>{StatusCode::SymbolNotFound};
    };
    const std::array<RelocationEntry, 2> x64Entries{{
        {0U, GBX_HOST_X86_64_RELOC_RELATIVE, 0U, 0x20},
        {8U, GBX_HOST_X86_64_RELOC_64, 1U, 4},
    }};
    Status st = x64.apply_relocation_batch(hostSeg.data(), hostSeg.size(), 0x20000000U, x64Entries,
                                           SymbolAddressResolver{symResolver});
    GBX_CHECK(st.is_ok());
    GBX_CHECK(gbx::foundation::read_little_endian_u64(hostSeg.data()) == 0x20000020ULL);
    GBX_CHECK(gbx::foundation::read_little_endian_u64(hostSeg.data() + 8U) == 0x40001004ULL);

    // Out-of-bounds relocation rejected.
    const RelocationEntry oob{28U, GBX_HOST_X86_64_RELOC_64, 1U, 0};
    GBX_CHECK(x64.apply_relocation(hostSeg.data(), hostSeg.size(), 0U, 0x1000U, oob).code() ==
              StatusCode::OutOfRange);

    // Xtensa relocator checks.
    std::array<std::uint8_t, 16> xtSeg{};
    XtensaRelocator xt{};
    GBX_CHECK(xt.supported_elf_machine() == GBX_ELF_MACHINE_XTENSA);
    const std::array<RelocationEntry, 2> xtEntries{{
        {0U, GBX_XTENSA_RELOC_RELATIVE, 0U, 0x100},
        {4U, GBX_XTENSA_RELOC_32, 1U, 8},
    }};
    st = xt.apply_relocation_batch(xtSeg.data(), xtSeg.size(), 0x42400000U, xtEntries,
                                   SymbolAddressResolver{symResolver});
    GBX_CHECK(st.is_ok());
    GBX_CHECK(gbx::foundation::read_little_endian_u32(xtSeg.data()) == 0x42400100U);
    GBX_CHECK(gbx::foundation::read_little_endian_u32(xtSeg.data() + 4U) == 0x40001008U);

    // Unsupported relocation rejected.
    const RelocationEntry badType{0U, 255U, 0U, 0};
    GBX_CHECK(xt.apply_relocation(xtSeg.data(), xtSeg.size(), 0U, 0U, badType).code() ==
              StatusCode::UnsupportedRelocation);
}

void TestHybridXipMmu()
{
    HybridXipMmu mmu{};
    GBX_CHECK(mmu.Initialize(3U).is_ok());

    const auto s0 = mmu.MapPage(10U, 0xAAAULL, 0U, 100U, XipBackingKind::kPsramXip,
                                GBX_MEM_PROT_READ | GBX_MEM_PROT_EXECUTE);
    const auto s1 =
        mmu.MapPage(10U, 0xAAAULL, 1U, 101U, XipBackingKind::kFlashXip, GBX_MEM_PROT_READ);
    const auto s2 = mmu.MapPage(11U, 0xBBBULL, 0U, 102U, XipBackingKind::kPsramXip,
                                GBX_MEM_PROT_READ | GBX_MEM_PROT_WRITE);
    GBX_CHECK(s0.has_value() && s1.has_value() && s2.has_value());
    GBX_CHECK((s0.value().encodedEntry & GBX_ESP32S3_MMU_TARGET_PSRAM_BIT) != 0U);
    GBX_CHECK((s1.value().encodedEntry & GBX_ESP32S3_MMU_TARGET_PSRAM_BIT) == 0U);

    // W^X rejected.
    const auto wx = mmu.MapPage(10U, 0xAAAULL, 2U, 103U, XipBackingKind::kPsramXip,
                                GBX_MEM_PROT_WRITE | GBX_MEM_PROT_EXECUTE);
    GBX_CHECK(!wx.has_value() && wx.error().code() == StatusCode::WriteXorExecuteViolation);

    // Pin slot 0, touch slot 1 so slot 2 becomes LRU victim.
    GBX_CHECK(mmu.PinSlot(s0.value().slotIndex).is_ok());
    const auto hit1 =
        mmu.MapPage(10U, 0xAAAULL, 1U, 101U, XipBackingKind::kFlashXip, GBX_MEM_PROT_READ);
    GBX_CHECK(hit1.has_value() && hit1.value().cacheHit);

    const auto s3 =
        mmu.MapPage(12U, 0xCCCULL, 0U, 104U, XipBackingKind::kFlashXip, GBX_MEM_PROT_READ);
    GBX_CHECK(s3.has_value() && s3.value().evictedPrevious);
    GBX_CHECK(s3.value().evictedPageNumber == 102U);

    // Owner 10 unpinned slot reclaimed, pinned slot stays intact.
    GBX_CHECK(mmu.EvictOwner(10U) == 1U);
    GBX_CHECK(mmu.UnpinSlot(s0.value().slotIndex).is_ok());
    GBX_CHECK(mmu.EvictOwner(10U) == 1U);
    GBX_CHECK(mmu.Stats().evictions == 1U);
    GBX_CHECK(mmu.Stats().hits == 1U);
}

GbxStatus SampleSyscallHandler(void* ctx, const GbxSystemCallFrame* frame, std::uintptr_t* out0,
                               std::uintptr_t* /*out1*/)
{
    auto* counter = static_cast<std::uint32_t*>(ctx);
    ++(*counter);
    if (out0 != nullptr)
    {
        *out0 = frame->arg0 + 1U;
    }
    return GBX_STATUS_OK;
}

void TestWorldCallGateIsolation()
{
    WorldCallGate gate{};
    std::uint32_t handled = 0U;
    std::uintptr_t out0 = 0U;
    std::uintptr_t out1 = 0U;

    const CallerContext userLow{42U, 7U, ExecutionWorld::kWorld1User, GBX_CAP_VFS_READ};
    GbxSystemCallFrame rebootFrame{};
    rebootFrame.syscall_number = GBX_SYSCALL_SYSTEM_REBOOT;
    GBX_CHECK(gate.DispatchCall(userLow, rebootFrame, SampleSyscallHandler, &handled, &out0, &out1)
                  .code() == StatusCode::AccessDenied);

    GbxSystemCallFrame spawnFrame{};
    spawnFrame.syscall_number = GBX_SYSCALL_PROCESS_SPAWN;
    GBX_CHECK(gate.DispatchCall(userLow, spawnFrame, SampleSyscallHandler, &handled, &out0, &out1)
                  .code() == StatusCode::CapabilityMissing);

    GbxSystemCallFrame openFrame{};
    openFrame.syscall_number = GBX_SYSCALL_VFS_OPEN;
    openFrame.arg0 = 99U;
    GBX_CHECK(gate.DispatchCall(userLow, openFrame, SampleSyscallHandler, &handled, &out0, &out1)
                  .is_ok());
    GBX_CHECK(handled == 1U && out0 == 100U);

    // World1 fault containment + minidump round-trip + arena teardown callback.
    GbxProcessId tornDownPid = 0U;
    auto teardownFn = [&](GbxProcessId pid) noexcept { tornDownPid = pid; };

    const std::array<std::uint64_t, 3> trace{{0x42401000ULL, 0x42402020ULL, 0x42403040ULL}};
    const std::array<std::uint8_t, 8> regs{{1, 2, 3, 4, 5, 6, 7, 8}};
    FaultRecord fault{};
    fault.processId = 42U;
    fault.threadId = 7U;
    fault.reason = GBX_FAULT_MEMORY_PROTECTION_VIOLATION;
    fault.coreId = 1U;
    fault.timestampNs = 123456789ULL;
    fault.instructionPointer = 0x42401000ULL;
    fault.stackPointer = 0x3C410000ULL;
    fault.faultAddress = 0x40370000ULL;
    fault.architectureTag = GBX_SOC_TAG_ESPRESSIF_ESP32S3;
    fault.backtrace = trace;
    fault.archRegisters = regs;

    std::array<std::uint8_t, 512> dumpBuf{};
    const auto written =
        gate.HandleWorld1Fault(fault, "sample.app", dumpBuf, ArenaTeardownCallback{teardownFn});
    GBX_CHECK(written.has_value());
    GBX_CHECK(tornDownPid == 42U);
    GBX_CHECK(gate.Stats().containedFaults == 1U);

    const auto decoded = WorldCallGate::DeserializeMinidump(
        std::span<const std::uint8_t>{dumpBuf.data(), written.value()});
    GBX_CHECK(decoded.has_value());
    GBX_CHECK(decoded.value().process_id == 42U);
    GBX_CHECK(decoded.value().reason == GBX_FAULT_MEMORY_PROTECTION_VIOLATION);
    GBX_CHECK(decoded.value().backtrace_depth == 3U);
    GBX_CHECK(decoded.value().arch_register_size == 8U);
    GBX_CHECK(std::strcmp(decoded.value().process_name, "sample.app") == 0);

    // Corrupted minidump rejected by CRC-32.
    dumpBuf[written.value() - 1U] ^= 0xAAU;
    const auto badDump = WorldCallGate::DeserializeMinidump(
        std::span<const std::uint8_t>{dumpBuf.data(), written.value()});
    GBX_CHECK(!badDump.has_value() && badDump.error().code() == StatusCode::ChecksumMismatch);
}

} // namespace

int main()
{
    TestElfSegmentValidator();
    TestPackageVerifier();
    TestRelocators();
    TestHybridXipMmu();
    TestWorldCallGateIsolation();
    std::puts("TestImageLoaderIsolation: ALL PASSED");
    return 0;
}
