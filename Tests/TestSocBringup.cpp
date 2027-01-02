/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestSocBringup.cpp
 *
 * Unit tests for SoC bring-up ordering, clock trees, and peripheral init.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include <cstdint>
#include <cstdio>

#include "gbx/Bootloader/Esp32S3/SocBringup.hpp"

extern "C" std::int32_t gbx_app_main(std::uint32_t abiVersion) noexcept;

namespace
{

using gbx::bootloader::u32;
using gbx::bootloader::esp32s3::SocBringup;

int g_failures = 0;

void Expect(bool condition, const char* message) noexcept
{
    if (!condition)
    {
        std::printf("FAIL: %s\n", message);
        ++g_failures;
    }
}

void DummyCore1Entry() noexcept {}

bool RangesOverlap(u32 startA, u32 lenA, u32 startB, u32 lenB) noexcept
{
    const std::uint64_t endA = static_cast<std::uint64_t>(startA) + lenA;
    const std::uint64_t endB = static_cast<std::uint64_t>(startB) + lenB;
    return static_cast<std::uint64_t>(startA) < endB && static_cast<std::uint64_t>(startB) < endA;
}

void TestDefaultResetState() noexcept
{
    SocBringup::ResetHostState();
    Expect(SocBringup::CpuFreqMhz() == 0U, "initial CPU freq should be 0 MHz");
    Expect(!SocBringup::PllConfigured(), "initial PLL configured flag should be false");
    Expect(!SocBringup::IsCore1Booted(), "initial Core 1 booted flag should be false");
    Expect(SocBringup::Core1Entry() == nullptr, "initial Core 1 entry should be nullptr");
    Expect(SocBringup::ProbeExternalPsramBytes() == 0U, "initial mock PSRAM should be 0");
}

void TestConfigureCpuPll240Mhz() noexcept
{
    SocBringup::ResetHostState();
    const bool ok = SocBringup::ConfigureCpuPll240Mhz();
    Expect(ok, "ConfigureCpuPll240Mhz should return true");
    Expect(SocBringup::CpuFreqMhz() == 240U, "CPU freq should be 240 MHz after PLL config");
    Expect(SocBringup::PllConfigured(), "PllConfigured should be true after PLL config");
}

void TestPsramProbeMock() noexcept
{
    SocBringup::ResetHostState();
    constexpr u32 kEightMiB = 8U * 1024U * 1024U;
    constexpr u32 kFourMiB = 4U * 1024U * 1024U;

    SocBringup::SetHostMockPsramBytes(kEightMiB);
    Expect(SocBringup::ProbeExternalPsramBytes() == kEightMiB, "PSRAM mock should return 8 MiB");

    Expect(SocBringup::ConfigureExtMemCaches(), "full workspace mapping");
    SocBringup::SetHostMockPsramBytes(kFourMiB);
    Expect(!SocBringup::ConfigureExtMemCaches(), "reject partial workspace mapping");
    Expect(SocBringup::ProbeExternalPsramBytes() == kFourMiB, "PSRAM mock should return 4 MiB");

    SocBringup::SetHostMockPsramBytes(0U);
    Expect(!SocBringup::ConfigureExtMemCaches(), "require PSRAM before workspace access");
    Expect(SocBringup::ProbeExternalPsramBytes() == 0U, "PSRAM mock should return 0");
}

void TestBootAppCpuCore1() noexcept
{
    SocBringup::ResetHostState();

    const bool rejected = SocBringup::BootAppCpuCore1(nullptr);
    Expect(!rejected, "BootAppCpuCore1(nullptr) must return false");
    Expect(!SocBringup::IsCore1Booted(), "Core 1 must remain unbooted after nullptr");
    Expect(SocBringup::Core1Entry() == nullptr, "Core 1 entry must remain nullptr");

    const bool accepted = SocBringup::BootAppCpuCore1(&DummyCore1Entry);
    Expect(accepted, "BootAppCpuCore1(valid) must return true");
    Expect(SocBringup::IsCore1Booted(), "Core 1 should be marked booted");
    Expect(SocBringup::Core1Entry() == &DummyCore1Entry, "Core 1 entry pointer mismatch");
}

void TestWorld1StubLinkage() noexcept
{
    Expect(gbx_app_main(0U) == -1, "gbx_app_main(0) must return -1");
    Expect(gbx_app_main(1U) == 0, "gbx_app_main(1) must return 0");
    Expect(gbx_app_main(2U) == 0, "gbx_app_main(2) must return 0");
}

void TestWorld1LinkerLayoutDisjoint() noexcept
{
    // Kernel MMU window bases (page-aligned; image header adds 0x20 inside first page).
    constexpr u32 kKernelIromBase = 0x42000000U;
    constexpr u32 kKernelIromLen = 0x180000U;
    constexpr u32 kKernelDromBase = 0x3C180000U;
    constexpr u32 kKernelDromLen = 0x080000U;
    constexpr u32 kKernelIramBase = 0x40378000U;
    constexpr u32 kKernelIramLen = 0x010000U;
    constexpr u32 kKernelDramBase = 0x3FC98000U;
    constexpr u32 kKernelDramLen = 0x040000U;

    // World1 regions from Bootloader/ld/esp32s3_world1_gbx.ld.
    constexpr u32 kWorld1IromBase = 0x42400000U;
    constexpr u32 kWorld1IromLen = 0x080000U;
    constexpr u32 kWorld1DromBase = 0x3C480000U;
    constexpr u32 kWorld1DromLen = 0x040000U;
    constexpr u32 kWorld1RamBase = 0x3C800000U;
    constexpr u32 kWorld1RamLen = 0x200000U;

    Expect(!RangesOverlap(kWorld1IromBase, kWorld1IromLen, kKernelIromBase, kKernelIromLen),
           "World1 IROM overlaps kernel IROM MMU window");
    Expect(!RangesOverlap(kWorld1DromBase, kWorld1DromLen, kKernelDromBase, kKernelDromLen),
           "World1 DROM overlaps kernel DROM MMU window");
    Expect(!RangesOverlap(kWorld1DromBase, kWorld1DromLen, kWorld1RamBase, kWorld1RamLen),
           "World1 DROM overlaps World1 PSRAM arena");
    Expect(!RangesOverlap(kWorld1RamBase, kWorld1RamLen, kKernelDromBase, kKernelDromLen),
           "World1 PSRAM overlaps kernel DROM");
    Expect(!RangesOverlap(kWorld1RamBase, kWorld1RamLen, kKernelDramBase, kKernelDramLen),
           "World1 PSRAM overlaps kernel DRAM");
    Expect(!RangesOverlap(kWorld1IromBase, kWorld1IromLen, kKernelIramBase, kKernelIramLen),
           "World1 IROM overlaps kernel IRAM");
}

} // namespace

int main()
{
    TestDefaultResetState();
    TestConfigureCpuPll240Mhz();
    TestPsramProbeMock();
    TestBootAppCpuCore1();
    TestWorld1StubLinkage();
    TestWorld1LinkerLayoutDisjoint();

    if (g_failures != 0)
    {
        std::printf("TestSocBringup FAILED (%d failure(s))\n", g_failures);
        return 1;
    }

    std::printf("TestSocBringup PASSED\n");
    return 0;
}
