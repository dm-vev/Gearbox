/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestKernelMemory.cpp
 *
 * Unit tests for kernel page allocator, MPU region bounds, and OOM handling.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "gbx/Kernel/MemoryManagement/AppPsramArena.hpp"
#include "gbx/Kernel/MemoryManagement/ArenaManager.hpp"
#include "gbx/Kernel/MemoryManagement/MemoryQuotaTracker.hpp"
#include "gbx/MemoryManagement/SlabCache.hpp"
#include "gbx/MemoryManagement/TlsfAllocator.hpp"

namespace
{

int Fail(const char* message) noexcept
{
    (void)std::fputs(message, stderr);
    (void)std::fputc('\n', stderr);
    return 1;
}

std::uint32_t NextRandom(std::uint32_t& state) noexcept
{
    state ^= state << 13U;
    state ^= state >> 17U;
    state ^= state << 5U;
    return state;
}

bool TestSlabCache() noexcept
{
    gbx::memory::SlabCache<64U, 8U> pool{};
    std::array<void*, 8U> slots{};
    for (void*& slot : slots)
    {
        slot = pool.allocate();
        if (slot == nullptr || !pool.owns(slot))
        {
            return false;
        }
    }
    if (pool.allocate() != nullptr)
    {
        return false;
    }
    if (pool.deallocate(reinterpret_cast<void*>(0x1234U)).code() !=
        gbx::foundation::StatusCode::OutOfRange)
    {
        return false;
    }
    for (void* slot : slots)
    {
        if (!pool.deallocate(slot).is_ok())
        {
            return false;
        }
    }
    const auto tel = pool.telemetry();
    return tel.active_blocks == 0U && tel.peak_active_blocks == 8U && tel.allocation_failures == 1U;
}

bool TestQuotaTracker() noexcept
{
    gbx::kernel::memory::MemoryQuotaTracker quota{};
    if (!quota.Configure(750U, 1000U).is_ok())
    {
        return false;
    }
    if (!quota.TryCharge(500U).is_ok() || quota.EvaluatePressure() != GBX_PRESSURE_NORMAL)
    {
        return false;
    }
    if (!quota.TryCharge(300U).is_ok() || quota.EvaluatePressure() != GBX_PRESSURE_WARNING)
    {
        return false;
    }
    if (!quota.TryCharge(120U).is_ok() || quota.EvaluatePressure() != GBX_PRESSURE_CRITICAL)
    {
        return false;
    }
    if (quota.TryCharge(100U).code() != gbx::foundation::StatusCode::QuotaExceeded)
    {
        return false;
    }
    quota.Release(600U);
    return quota.UsedBytes() == 320U && quota.PeakUsedBytes() == 920U &&
           quota.EvaluatePressure() == GBX_PRESSURE_NORMAL;
}

bool TestArenaTeardown() noexcept
{
    alignas(16) std::array<std::uint8_t, 8192U> backingA{};
    alignas(16) std::array<std::uint8_t, 8192U> backingB{};
    gbx::kernel::memory::ArenaManager manager{};

    const auto invalidOwner = manager.CreateArena(0U, backingA.data(), backingA.size(), 4096U);
    if (invalidOwner.has_value() ||
        invalidOwner.error().code() != gbx::foundation::StatusCode::InvalidArgument)
    {
        return false;
    }

    const auto aRes = manager.CreateArena(10U, backingA.data(), backingA.size(), 4096U);
    const auto bRes = manager.CreateArena(20U, backingB.data(), backingB.size(), 4096U);
    if (!aRes.has_value() || !bRes.has_value() || manager.ActiveArenaCount() != 2U)
    {
        return false;
    }

    void* ptrA = aRes.value()->Allocate(256U, 64U);
    void* ptrB = bRes.value()->Allocate(512U);
    if (ptrA == nullptr || ptrB == nullptr || (reinterpret_cast<std::uintptr_t>(ptrA) % 64U) != 0U)
    {
        return false;
    }
    std::memset(ptrA, 0xA5, 256U);

    // Cross-arena deallocation must fail with AccessDenied.
    if (manager.FreeOwnerPointer(20U, ptrA).code() != gbx::foundation::StatusCode::AccessDenied)
    {
        return false;
    }
    if (aRes.value()->Allocate(4096U) != nullptr)
    {
        return false;
    }

    // Double-free must be deterministically rejected with DoubleFree.
    if (!aRes.value()->Deallocate(ptrA).is_ok())
    {
        return false;
    }
    if (aRes.value()->Deallocate(ptrA).code() != gbx::foundation::StatusCode::DoubleFree)
    {
        return false;
    }

    // O(1) crash teardown zeroizes backing storage and frees arena slot.
    if (!manager.DestroyArena(10U, true).is_ok() || manager.ActiveArenaCount() != 1U)
    {
        return false;
    }
    for (const std::uint8_t byte : backingA)
    {
        if (byte != 0U)
        {
            return false;
        }
    }
    manager.DestroyAllArenas(true);
    return manager.ActiveArenaCount() == 0U;
}

bool TestTlsfFuzz() noexcept
{
    alignas(16) std::array<std::uint8_t, 32768U> backing{};
    gbx::memory::TlsfAllocator alloc{};
    if (!alloc.initialize(backing.data(), backing.size(), 24576U).is_ok())
    {
        return false;
    }

    std::array<void*, 32U> live{};
    std::uint32_t rng = 0xC0FFEE42U;
    for (std::size_t step = 0U; step < 1200U; ++step)
    {
        const std::size_t slot = NextRandom(rng) % live.size();
        if (live[slot] != nullptr)
        {
            if ((NextRandom(rng) & 3U) == 0U)
            {
                const std::size_t grow = 16U + (NextRandom(rng) % 768U);
                if (void* resized = alloc.reallocate(live[slot], grow); resized != nullptr)
                {
                    live[slot] = resized;
                }
            }
            else
            {
                if (!alloc.deallocate(live[slot]).is_ok())
                {
                    return false;
                }
                live[slot] = nullptr;
            }
        }
        else
        {
            const std::size_t req = 8U + (NextRandom(rng) % 512U);
            const std::size_t align = (std::size_t{8} << (NextRandom(rng) % 4U));
            live[slot] = alloc.allocate(req, align);
            if (live[slot] != nullptr)
            {
                if ((reinterpret_cast<std::uintptr_t>(live[slot]) % align) != 0U)
                {
                    return false;
                }
                std::memset(live[slot], static_cast<int>(slot & 0xFFU), req);
            }
        }
        if ((step % 100U) == 0U && !alloc.verify_integrity().is_ok())
        {
            return false;
        }
    }

    for (void*& ptr : live)
    {
        if (ptr != nullptr)
        {
            if (!alloc.deallocate(ptr).is_ok())
            {
                return false;
            }
            ptr = nullptr;
        }
    }
    return alloc.verify_integrity().is_ok() && alloc.stats().used_bytes == 0U;
}

} // namespace

int main()
{
    if (!TestSlabCache())
    {
        return Fail("TestKernelMemory: SlabCache failed");
    }
    if (!TestQuotaTracker())
    {
        return Fail("TestKernelMemory: MemoryQuotaTracker failed");
    }
    if (!TestArenaTeardown())
    {
        return Fail("TestKernelMemory: ArenaManager isolation/teardown failed");
    }
    if (!TestTlsfFuzz())
    {
        return Fail("TestKernelMemory: TLSF fuzz loop failed");
    }
    (void)std::puts("TestKernelMemory: PASS");
    return 0;
}
