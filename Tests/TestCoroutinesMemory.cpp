/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestCoroutinesMemory.cpp
 *
 * Unit tests for stackless coroutines, static slabs, and TLSF arena allocators.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "gbx/Coroutines/AsyncChannel.hpp"
#include "gbx/Coroutines/AsyncMutex.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/MemoryManagement/KernelObjectPool.hpp"
#include "gbx/MemoryManagement/PhysicalFrameAllocator.hpp"
#include "gbx/MemoryManagement/SlabCache.hpp"
#include "gbx/MemoryManagement/TlsfAllocator.hpp"

namespace
{

int g_failures = 0;

void check_true(bool cond, const char* expr, int line) noexcept
{
    if (!cond)
    {
        std::fprintf(stderr, "FAIL TestCoroutinesMemory:%d: %s\n", line, expr);
        ++g_failures;
    }
}

#define CHECK(expr) check_true(static_cast<bool>(expr), #expr, __LINE__)

gbx::coroutines::Task<int> compute_sum_task(gbx::coroutines::IAsyncExecutor& exec, int a,
                                            int b) noexcept
{
    co_await exec.schedule();
    co_return a + b;
}

gbx::coroutines::Task<void> mutex_worker_task(gbx::coroutines::IAsyncExecutor& exec,
                                              gbx::coroutines::AsyncMutex& mtx, int worker_id,
                                              int& order_accumulator) noexcept
{
    auto lock = co_await mtx.lock_scoped(&exec);
    order_accumulator = (order_accumulator * 10) + worker_id;
    co_await exec.schedule();
    lock.unlock();
}

gbx::coroutines::Task<void> channel_producer_task(gbx::coroutines::IAsyncExecutor& exec,
                                                  gbx::coroutines::AsyncChannel<int, 2U>& ch,
                                                  int& sent_count) noexcept
{
    for (int v = 1; v <= 4; ++v)
    {
        const auto st = co_await ch.send(v * 10, &exec);
        if (st.is_ok())
        {
            ++sent_count;
        }
    }
    ch.close();
}

gbx::coroutines::Task<void> channel_consumer_task(gbx::coroutines::IAsyncExecutor& exec,
                                                  gbx::coroutines::AsyncChannel<int, 2U>& ch,
                                                  int& sum_received) noexcept
{
    while (true)
    {
        const auto item = co_await ch.receive(&exec);
        if (!item.has_value())
        {
            break;
        }
        sum_received += item.value();
    }
}

void test_coroutines_and_sync() noexcept
{
    using namespace gbx::coroutines;
    CoroutineFramePool<128U, 16U, 256U, 16U, 512U, 8U> pool{};
    CooperativeExecutor<32U> executor{pool};
    ScopedCoroutineFrameAllocator pool_scope{pool};

    // 1. Task<int> lazy execution and symmetric completion.
    int sum_out = 0;
    auto parent = [&]() -> Task<void> { sum_out = co_await compute_sum_task(executor, 19, 23); };
    CHECK(DetachedTask::spawn(executor, parent()).is_ok());
    while (executor.drain_ready(32U) > 0U)
    {
    }
    CHECK(sum_out == 42);

    // 2. AsyncMutex FIFO handoff across 2 contending coroutines.
    AsyncMutex mtx{};
    int order_acc = 0;
    CHECK(DetachedTask::spawn(executor, mutex_worker_task(executor, mtx, 1, order_acc)).is_ok());
    CHECK(DetachedTask::spawn(executor, mutex_worker_task(executor, mtx, 2, order_acc)).is_ok());
    while (executor.drain_ready(32U) > 0U)
    {
    }
    CHECK(order_acc == 12);
    CHECK(!mtx.is_locked());

    // 3. AsyncChannel bounded backpressure (capacity 2, 4 items sent & received).
    AsyncChannel<int, 2U> channel{};
    int sent_count = 0;
    int sum_received = 0;
    CHECK(DetachedTask::spawn(executor, channel_producer_task(executor, channel, sent_count))
              .is_ok());
    CHECK(DetachedTask::spawn(executor, channel_consumer_task(executor, channel, sum_received))
              .is_ok());
    while (executor.drain_ready(32U) > 0U)
    {
    }
    CHECK(sent_count == 4);
    CHECK(sum_received == 100);
    CHECK(channel.is_closed());

    // All coroutine frames must be cleanly returned to the deterministic pool.
    const CoroutineFramePoolTelemetry tel = pool.telemetry();
    CHECK(tel.active_frames == 0U);
    CHECK(tel.total_allocations > 0U);
    CHECK(tel.allocation_failures == 0U);
}

struct PooledSampleObject
{
    int id{0};
    bool* destroyed_flag{nullptr};
    PooledSampleObject(int obj_id, bool* flag) noexcept
        : id(obj_id)
        , destroyed_flag(flag)
    {
    }
    ~PooledSampleObject() noexcept
    {
        if (destroyed_flag != nullptr)
        {
            *destroyed_flag = true;
        }
    }
};

void test_physical_frames_slab_and_object_pool() noexcept
{
    using namespace gbx::memory;

    // PhysicalFrameAllocator: single, contiguous, CoW retain, and double-free rejection.
    PhysicalFrameAllocator<32U> pfa{};
    pfa.initialize(0x3C000000U, 65'536U, 16U);
    CHECK(pfa.free_frame_count() == 16U);

    const auto single = pfa.allocate_one();
    CHECK(single.has_value() && single.value().address == 0x3C000000U);
    const auto contig = pfa.allocate_contiguous(4U);
    CHECK(contig.has_value() && contig.value().frame_index == 1U);
    CHECK(pfa.free_frame_count() == 11U);

    CHECK(pfa.retain_frame(single.value().frame_index).is_ok());
    CHECK(pfa.frame_reference_count(single.value().frame_index) == 2U);
    CHECK(pfa.free_frames(single.value().frame_index, 1U).is_ok());
    CHECK(pfa.frame_reference_count(single.value().frame_index) == 1U);
    CHECK(pfa.free_frames(single.value().frame_index, 1U).is_ok());
    CHECK(pfa.free_frames(single.value().frame_index, 1U).code() ==
          gbx::foundation::StatusCode::DoubleFree);
    CHECK(pfa.free_frames(contig.value().frame_index, 4U).is_ok());
    CHECK(pfa.free_frame_count() == 16U);

    // SlabCache: exhaustion, out-of-range check, and full reclaim.
    SlabCache<64U, 4U> slab{};
    std::array<void*, 4U> ptrs{};
    for (std::size_t i = 0U; i < 4U; ++i)
    {
        ptrs[i] = slab.allocate();
        CHECK(ptrs[i] != nullptr && slab.owns(ptrs[i]));
    }
    CHECK(slab.allocate() == nullptr);
    CHECK(slab.telemetry().allocation_failures == 1U);
    alignas(64) std::array<std::uint8_t, 64U> stack_dummy{};
    CHECK(slab.deallocate(stack_dummy.data()).code() == gbx::foundation::StatusCode::OutOfRange);
    for (void* p : ptrs)
    {
        CHECK(slab.deallocate(p).is_ok());
    }
    CHECK(slab.telemetry().active_blocks == 0U);

    // KernelObjectPool: placement construct and explicit destructor invocation.
    KernelObjectPool<PooledSampleObject, 4U> obj_pool{};
    bool was_destroyed = false;
    PooledSampleObject* obj = obj_pool.create(77, &was_destroyed);
    CHECK(obj != nullptr && obj->id == 77 && !was_destroyed);
    CHECK(obj_pool.destroy(obj).is_ok());
    CHECK(was_destroyed);
    CHECK(obj_pool.telemetry().active_blocks == 0U);
}

void test_tlsf_allocator() noexcept
{
    using namespace gbx::memory;

    alignas(16) std::array<std::uint8_t, 32'768U> pool_mem{};
    TlsfAllocator tlsf{};
    CHECK(tlsf.initialize(pool_mem.data(), pool_mem.size(), 16'384U).is_ok());
    CHECK(tlsf.verify_integrity().is_ok());

    void* a = tlsf.allocate(128U);
    void* b = tlsf.allocate(2'048U, 64U);
    void* c = tlsf.allocate(4'096U);
    CHECK(a != nullptr && b != nullptr && c != nullptr);
    CHECK((reinterpret_cast<std::uintptr_t>(b) % 64U) == 0U);
    std::memset(a, 0xA5, 128U);
    std::memset(b, 0x5A, 2'048U);
    std::memset(c, 0x3C, 4'096U);

    // Reallocate grows block while preserving bytes.
    void* a_grown = tlsf.reallocate(a, 512U);
    CHECK(a_grown != nullptr);
    CHECK(static_cast<const std::uint8_t*>(a_grown)[0] == 0xA5U);
    CHECK(static_cast<const std::uint8_t*>(a_grown)[127] == 0xA5U);
    CHECK(tlsf.verify_integrity().is_ok());

    // Hard manifest quota (16,384 bytes) must reject oversized allocation.
    CHECK(tlsf.allocate(14'000U) == nullptr);
    CHECK(tlsf.stats().allocation_failures >= 1U);

    // Free in non-LIFO order to exercise bidirectional physical coalescing.
    CHECK(tlsf.deallocate(b).is_ok());
    CHECK(tlsf.deallocate(b).code() == gbx::foundation::StatusCode::DoubleFree);
    CHECK(tlsf.deallocate(c).is_ok());
    CHECK(tlsf.deallocate(a_grown).is_ok());
    CHECK(tlsf.verify_integrity().is_ok());

    const GbxHeapStats st = tlsf.stats();
    CHECK(st.used_bytes == 0U);
    CHECK(st.allocation_count == 0U);
    CHECK(st.largest_free_block_bytes >= 30'000U);

    // O(1) revoke resets metadata cleanly.
    tlsf.revoke_all();
    CHECK(tlsf.stats().free_bytes == 0U);
    CHECK(tlsf.verify_integrity().is_ok());
}

} // namespace

int main()
{
    test_coroutines_and_sync();
    test_physical_frames_slab_and_object_pool();
    test_tlsf_allocator();

    if (g_failures != 0)
    {
        std::fprintf(stderr, "TestCoroutinesMemory: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("TestCoroutinesMemory: PASS\n");
    return 0;
}
