/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3WifiBlobOsiV9.cpp
 *
 * Core zero-FreeRTOS `wifi_osi_funcs_t` v9 callbacks (IRQs, critical sections,
 * semaphores, recursive mutexes, queues, and event groups).
 */

#include "gbx/Hardware/Realizations/Esp32S3WifiBlobOsiV9.hpp"

#include "Esp32S3WifiBlobOsiV9Internal.hpp"

namespace gbx::hardware::realizations
{
namespace
{

Esp32S3WifiOsiExtended* g_blobOsi = nullptr;
WifiBlobIrqCallbacks g_blobIrqCb{};
std::array<void*, Esp32S3WifiOsiExtended::kMaxRadioTasks + 1U> g_threadSems{};
std::array<std::size_t, Esp32S3WifiOsiAdapter::kMaxQueues> g_queueItemSizes{};

} // namespace

namespace blob_osi_detail
{

void BlobResetThreadSemHandle() noexcept
{
    g_threadSems.fill(nullptr);
}

bool BlobEnvIsChip()
{
#if defined(GEARBOX_TARGET_ESP32S3)
    return true;
#else
    return false;
#endif
}

void BlobSetIntr(std::int32_t cpuNo, std::uint32_t src, std::uint32_t num, std::int32_t prio)
{
    if (g_blobIrqCb.routeIntr != nullptr)
    {
        g_blobIrqCb.routeIntr(g_blobIrqCb.ctx, cpuNo, src, num, prio);
    }
}

void BlobClearIntr(std::uint32_t src, std::uint32_t num)
{
    if (g_blobIrqCb.clearIntr != nullptr)
    {
        g_blobIrqCb.clearIntr(g_blobIrqCb.ctx, src, num);
    }
}

void BlobSetIsr(std::int32_t n, void* f, void* arg)
{
    if (g_blobIrqCb.registerIsr != nullptr)
    {
        g_blobIrqCb.registerIsr(n, f, arg);
    }
}

void BlobIntsOn(std::uint32_t mask)
{
    if (g_blobIrqCb.enableMask != nullptr)
    {
        g_blobIrqCb.enableMask(mask);
    }
}

void BlobIntsOff(std::uint32_t mask)
{
    if (g_blobIrqCb.disableMask != nullptr)
    {
        g_blobIrqCb.disableMask(mask);
    }
}

bool BlobIsFromIsr()
{
    return g_blobOsi && g_blobOsi->InIsr();
}
void BlobTaskYieldFromIsr()
{
    if (g_blobOsi && g_blobOsi->Hooks().requestYield)
        g_blobOsi->Hooks().requestYield();
}
void BlobNoop() {}
int BlobReturnZeroInt()
{
    return 0;
}

void* BlobSemphrCreate(std::uint32_t maxCount, std::uint32_t initCount)
{
    if (g_blobOsi == nullptr)
    {
        return nullptr;
    }
    const auto res = g_blobOsi->Base().CreateSemaphore(maxCount, initCount);
    return res.has_value() ? EncodeHandle(*res) : nullptr;
}

void BlobSemphrDelete(void* semphr)
{
    if (g_blobOsi != nullptr)
    {
        static_cast<void>(g_blobOsi->Base().DestroySemaphore(DecodeHandle(semphr)));
    }
}

void* BlobWifiThreadSemphrGet()
{
    if (!g_blobOsi)
        return nullptr;
    const auto task = g_blobOsi->ActiveTaskId();
    if (task >= g_threadSems.size())
        return nullptr;
    auto& sem = g_threadSems[task];
    if (!sem)
        sem = BlobSemphrCreate(1U, 0U);
    return sem;
}

void ReleaseThreadSemaphore(std::uint32_t task)
{
    if (task < g_threadSems.size() && g_threadSems[task])
    {
        BlobSemphrDelete(g_threadSems[task]);
        g_threadSems[task] = nullptr;
    }
}

void* BlobMutexCreate()
{
    if (g_blobOsi == nullptr)
    {
        return nullptr;
    }
    const auto res = g_blobOsi->CreateRecursiveMutex();
    return res.has_value() ? EncodeHandle(*res) : nullptr;
}

void BlobMutexDelete(void* mutex)
{
    if (g_blobOsi != nullptr)
    {
        static_cast<void>(g_blobOsi->DestroyRecursiveMutex(DecodeHandle(mutex)));
    }
}

std::int32_t BlobMutexLock(void* mutex)
{
    if (g_blobOsi == nullptr)
    {
        return 0;
    }
    return g_blobOsi->LockRecursiveMutex(DecodeHandle(mutex), g_blobOsi->ActiveTaskId()).is_ok()
               ? 1
               : 0;
}

std::int32_t BlobMutexUnlock(void* mutex)
{
    if (g_blobOsi == nullptr)
    {
        return 0;
    }
    return g_blobOsi->UnlockRecursiveMutex(DecodeHandle(mutex), g_blobOsi->ActiveTaskId()).is_ok()
               ? 1
               : 0;
}

void* BlobQueueCreate(std::uint32_t len, std::uint32_t itemSize)
{
    if (g_blobOsi == nullptr)
    {
        return nullptr;
    }
    const auto res = g_blobOsi->Base().CreateQueue(itemSize, len);
    if (!res.has_value())
    {
        return nullptr;
    }
    g_queueItemSizes[*res] = itemSize;
    return EncodeHandle(*res);
}

void BlobQueueDelete(void* queue)
{
    const std::uint32_t handle = DecodeHandle(queue);
    if (handle < g_queueItemSizes.size())
    {
        g_queueItemSizes[handle] = 0U;
    }
    if (g_blobOsi != nullptr)
    {
        static_cast<void>(g_blobOsi->Base().DestroyQueue(handle));
    }
}

std::size_t QueueItemSize(std::uint32_t handle)
{
    return handle < g_queueItemSizes.size() ? g_queueItemSizes[handle] : 0U;
}
std::uint32_t BlobQueueMsgWaiting(void* queue)
{
    if (g_blobOsi == nullptr)
    {
        return 0U;
    }
    const auto d = g_blobOsi->Base().QueueDepth(DecodeHandle(queue));
    return d.has_value() ? static_cast<std::uint32_t>(*d) : 0U;
}

void* BlobEventGroupCreate()
{
    if (g_blobOsi == nullptr)
    {
        return nullptr;
    }
    const auto res = g_blobOsi->Base().CreateEventGroup();
    return res.has_value() ? EncodeHandle(*res) : nullptr;
}

void BlobEventGroupDelete(void* eg)
{
    if (g_blobOsi != nullptr)
    {
        static_cast<void>(g_blobOsi->Base().DestroyEventGroup(DecodeHandle(eg)));
    }
}

} // namespace blob_osi_detail

bool WifiSleepLocked() noexcept
{
    return blob_osi_detail::SleepLocked();
}

void BindWifiBlobOsiRuntime(Esp32S3WifiOsiExtended* extended,
                            const WifiBlobIrqCallbacks& irqCallbacks) noexcept
{
    g_blobOsi = extended;
    g_blobIrqCb = irqCallbacks;
    g_queueItemSizes.fill(0U);
    blob_osi_detail::BlobResetThreadSemHandle();
}

Esp32S3WifiOsiExtended* GetBoundWifiBlobOsi() noexcept
{
    return g_blobOsi;
}

} // namespace gbx::hardware::realizations
