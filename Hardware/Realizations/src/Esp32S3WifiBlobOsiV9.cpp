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
std::array<std::uint32_t, 2U> g_wifiThreadSemHandles{Esp32S3WifiOsiAdapter::kInvalidHandle,
                                                     Esp32S3WifiOsiAdapter::kInvalidHandle};
std::array<std::size_t, Esp32S3WifiOsiAdapter::kMaxQueues> g_queueItemSizes{};

} // namespace

namespace blob_osi_detail
{

void BlobResetThreadSemHandle() noexcept
{
    g_wifiThreadSemHandles.fill(Esp32S3WifiOsiAdapter::kInvalidHandle);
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
    return (g_blobOsi != nullptr) && g_blobOsi->IsInIsr();
}
void* BlobSpinLockCreate()
{
    return reinterpret_cast<void*>(static_cast<std::uintptr_t>(1U));
}
void BlobSpinLockDelete(void*) {}
void BlobTaskYieldFromIsr() {}
void BlobNoop() {}
int BlobReturnZeroInt()
{
    return 0;
}

std::uint32_t BlobWifiIntDisable(void*)
{
    return (g_blobOsi != nullptr) ? g_blobOsi->Base().EnterCritical() : 0U;
}

void BlobWifiIntRestore(void*, std::uint32_t tmp)
{
    if (g_blobOsi != nullptr)
    {
        g_blobOsi->Base().ExitCritical(tmp);
    }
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

std::int32_t BlobSemphrTake(void* semphr, std::uint32_t ticks)
{
    if (g_blobOsi == nullptr)
    {
        return 0;
    }
    return g_blobOsi->TakeSemaphoreWait(DecodeHandle(semphr), ticks).is_ok() ? 1 : 0;
}

std::int32_t BlobSemphrGive(void* semphr)
{
    if (g_blobOsi == nullptr)
    {
        return 0;
    }
    return g_blobOsi->Base().GiveSemaphore(DecodeHandle(semphr)).is_ok() ? 1 : 0;
}

void* BlobWifiThreadSemphrGet()
{
    if (g_blobOsi == nullptr)
    {
        return nullptr;
    }
    const std::size_t coreIdx = static_cast<std::size_t>(g_blobOsi->Base().CurrentCoreId() & 1U);
    if (g_wifiThreadSemHandles[coreIdx] == Esp32S3WifiOsiAdapter::kInvalidHandle)
    {
        const auto res = g_blobOsi->Base().CreateSemaphore(1U, 0U);
        if (!res.has_value())
        {
            return nullptr;
        }
        g_wifiThreadSemHandles[coreIdx] = *res;
    }
    return EncodeHandle(g_wifiThreadSemHandles[coreIdx]);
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
    return g_blobOsi->LockRecursiveMutexWait(DecodeHandle(mutex), g_blobOsi->ActiveTaskId()).is_ok()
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

std::int32_t BlobQueueSend(void* queue, void* item, std::uint32_t ticks)
{
    const std::uint32_t handle = DecodeHandle(queue);
    if (g_blobOsi == nullptr || item == nullptr || handle >= g_queueItemSizes.size() ||
        g_queueItemSizes[handle] == 0U)
    {
        return 0;
    }
    const auto span = std::span<const std::uint8_t>{static_cast<const std::uint8_t*>(item),
                                                    g_queueItemSizes[handle]};
    return g_blobOsi->SendQueueWait(handle, span, ticks).is_ok() ? 1 : 0;
}

std::int32_t BlobQueueSendFromIsr(void* queue, void* item, void*)
{
    return BlobQueueSend(queue, item, 0U);
}

std::int32_t BlobQueueRecv(void* queue, void* item, std::uint32_t ticks)
{
    const std::uint32_t handle = DecodeHandle(queue);
    if (g_blobOsi == nullptr || item == nullptr || handle >= g_queueItemSizes.size() ||
        g_queueItemSizes[handle] == 0U)
    {
        return 0;
    }
    const auto span =
        std::span<std::uint8_t>{static_cast<std::uint8_t*>(item), g_queueItemSizes[handle]};
    return g_blobOsi->ReceiveQueueWait(handle, span, ticks).is_ok() ? 1 : 0;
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

std::uint32_t BlobEventGroupSetBits(void* eg, std::uint32_t bits)
{
    if (g_blobOsi == nullptr)
    {
        return 0U;
    }
    static_cast<void>(g_blobOsi->Base().SetEventBits(DecodeHandle(eg), bits));
    const auto cur = g_blobOsi->Base().ReadEventBits(DecodeHandle(eg));
    return cur.has_value() ? *cur : 0U;
}

std::uint32_t BlobEventGroupClearBits(void* eg, std::uint32_t bits)
{
    if (g_blobOsi == nullptr)
    {
        return 0U;
    }
    const auto cur = g_blobOsi->Base().ReadEventBits(DecodeHandle(eg));
    static_cast<void>(g_blobOsi->Base().ClearEventBits(DecodeHandle(eg), bits));
    return cur.has_value() ? *cur : 0U;
}

std::uint32_t BlobEventGroupWaitBits(void* eg, std::uint32_t bits, int clearOnExit, int waitAll,
                                     std::uint32_t)
{
    if (g_blobOsi == nullptr)
    {
        return 0U;
    }
    const auto res =
        g_blobOsi->WaitEventBits(DecodeHandle(eg), bits, clearOnExit != 0, waitAll != 0);
    return res.has_value() ? *res : 0U;
}

} // namespace blob_osi_detail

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
