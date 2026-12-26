/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3WifiOsiTable.cpp
 *
 * C-compatible trampoline functions forwarding Espressif `wifi_osi_funcs_t`
 * calls into the currently bound `Esp32S3WifiOsiAdapter` instance.
 */

#include "gbx/Hardware/Realizations/Esp32S3WifiOsiTable.hpp"

#include <array>
#include <atomic>
#include <span>

namespace gbx::hardware::realizations
{

namespace
{

std::atomic<Esp32S3WifiOsiAdapter*> g_boundAdapter{nullptr};
std::array<std::size_t, Esp32S3WifiOsiAdapter::kMaxQueues> g_queueItemSizes{};

[[nodiscard]] Esp32S3WifiOsiAdapter* BoundAdapter() noexcept
{
    return g_boundAdapter.load(std::memory_order_acquire);
}

[[nodiscard]] void* EncodeHandle(std::uint32_t handle) noexcept
{
    return reinterpret_cast<void*>(static_cast<std::uintptr_t>(handle) + 1U);
}

[[nodiscard]] std::uint32_t DecodeHandle(const void* handlePtr) noexcept
{
    if (handlePtr == nullptr)
    {
        return Esp32S3WifiOsiAdapter::kInvalidHandle;
    }
    return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(handlePtr) - 1U);
}

void* MallocTrampoline(std::size_t sizeBytes) noexcept
{
    Esp32S3WifiOsiAdapter* adapter = BoundAdapter();
    if (adapter == nullptr)
    {
        return nullptr;
    }
    const auto res = adapter->Allocate(sizeBytes);
    return res.has_value() ? res.value() : nullptr;
}

void* ReallocTrampoline(void* pointer, std::size_t newSizeBytes) noexcept
{
    Esp32S3WifiOsiAdapter* adapter = BoundAdapter();
    if (adapter == nullptr)
    {
        return nullptr;
    }
    const auto res = adapter->Reallocate(pointer, newSizeBytes);
    return res.has_value() ? res.value() : nullptr;
}

void FreeTrampoline(void* pointer) noexcept
{
    Esp32S3WifiOsiAdapter* adapter = BoundAdapter();
    if (adapter != nullptr)
    {
        static_cast<void>(adapter->Free(pointer));
    }
}

void* SemphrCreateTrampoline(std::uint32_t maxCount, std::uint32_t initialCount) noexcept
{
    Esp32S3WifiOsiAdapter* adapter = BoundAdapter();
    if (adapter == nullptr)
    {
        return nullptr;
    }
    const auto res = adapter->CreateSemaphore(maxCount, initialCount);
    return res.has_value() ? EncodeHandle(res.value()) : nullptr;
}

std::int32_t SemphrTakeTrampoline(void* semaphore, std::uint32_t /*blockTimeTicks*/) noexcept
{
    Esp32S3WifiOsiAdapter* adapter = BoundAdapter();
    if (adapter == nullptr)
    {
        return 0;
    }
    return adapter->TakeSemaphore(DecodeHandle(semaphore)).is_ok() ? 1 : 0;
}

std::int32_t SemphrGiveTrampoline(void* semaphore) noexcept
{
    Esp32S3WifiOsiAdapter* adapter = BoundAdapter();
    if (adapter == nullptr)
    {
        return 0;
    }
    return adapter->GiveSemaphore(DecodeHandle(semaphore)).is_ok() ? 1 : 0;
}

void* MutexCreateTrampoline() noexcept
{
    Esp32S3WifiOsiAdapter* adapter = BoundAdapter();
    if (adapter == nullptr)
    {
        return nullptr;
    }
    const auto res = adapter->CreateMutex();
    return res.has_value() ? EncodeHandle(res.value()) : nullptr;
}

void MutexDeleteTrampoline(void* mutex) noexcept
{
    Esp32S3WifiOsiAdapter* adapter = BoundAdapter();
    if (adapter != nullptr)
    {
        static_cast<void>(adapter->DestroyMutex(DecodeHandle(mutex)));
    }
}

std::int32_t MutexLockTrampoline(void* mutex) noexcept
{
    Esp32S3WifiOsiAdapter* adapter = BoundAdapter();
    if (adapter == nullptr)
    {
        return 0;
    }
    return adapter->LockMutex(DecodeHandle(mutex), adapter->CurrentCoreId()).is_ok() ? 1 : 0;
}

std::int32_t MutexUnlockTrampoline(void* mutex) noexcept
{
    Esp32S3WifiOsiAdapter* adapter = BoundAdapter();
    if (adapter == nullptr)
    {
        return 0;
    }
    return adapter->UnlockMutex(DecodeHandle(mutex), adapter->CurrentCoreId()).is_ok() ? 1 : 0;
}

void* QueueCreateTrampoline(std::uint32_t queueLength, std::uint32_t itemSizeBytes) noexcept
{
    Esp32S3WifiOsiAdapter* adapter = BoundAdapter();
    if (adapter == nullptr)
    {
        return nullptr;
    }
    const auto res = adapter->CreateQueue(itemSizeBytes, queueLength);
    if (!res.has_value())
    {
        return nullptr;
    }
    g_queueItemSizes[res.value()] = itemSizeBytes;
    return EncodeHandle(res.value());
}

std::int32_t QueueSendTrampoline(void* queue, const void* item,
                                 std::uint32_t /*blockTimeTicks*/) noexcept
{
    Esp32S3WifiOsiAdapter* adapter = BoundAdapter();
    const std::uint32_t handle = DecodeHandle(queue);
    if (adapter == nullptr || item == nullptr || handle >= Esp32S3WifiOsiAdapter::kMaxQueues ||
        g_queueItemSizes[handle] == 0U)
    {
        return 0;
    }
    const std::span<const std::uint8_t> data{static_cast<const std::uint8_t*>(item),
                                             g_queueItemSizes[handle]};
    return adapter->SendQueue(handle, data).is_ok() ? 1 : 0;
}

std::int32_t QueueRecvTrampoline(void* queue, void* outItem,
                                 std::uint32_t /*blockTimeTicks*/) noexcept
{
    Esp32S3WifiOsiAdapter* adapter = BoundAdapter();
    const std::uint32_t handle = DecodeHandle(queue);
    if (adapter == nullptr || outItem == nullptr || handle >= Esp32S3WifiOsiAdapter::kMaxQueues ||
        g_queueItemSizes[handle] == 0U)
    {
        return 0;
    }
    const std::span<std::uint8_t> data{static_cast<std::uint8_t*>(outItem),
                                       g_queueItemSizes[handle]};
    return adapter->ReceiveQueue(handle, data).is_ok() ? 1 : 0;
}

void* TimerCreateTrampoline(WifiOsiTimerCb callback, void* context) noexcept
{
    Esp32S3WifiOsiAdapter* adapter = BoundAdapter();
    if (adapter == nullptr)
    {
        return nullptr;
    }
    const auto res = adapter->CreateTimer(callback, context);
    return res.has_value() ? EncodeHandle(res.value()) : nullptr;
}

std::int32_t TimerArmTrampoline(void* timer, std::uint64_t periodUs, bool periodic) noexcept
{
    Esp32S3WifiOsiAdapter* adapter = BoundAdapter();
    if (adapter == nullptr)
    {
        return 0;
    }
    return adapter->ArmTimer(DecodeHandle(timer), periodUs, periodic).is_ok() ? 1 : 0;
}

std::uint32_t EnterCriticalTrampoline() noexcept
{
    Esp32S3WifiOsiAdapter* adapter = BoundAdapter();
    return (adapter != nullptr) ? adapter->EnterCritical() : 0U;
}

void ExitCriticalTrampoline(std::uint32_t savedState) noexcept
{
    Esp32S3WifiOsiAdapter* adapter = BoundAdapter();
    if (adapter != nullptr)
    {
        adapter->ExitCritical(savedState);
    }
}

std::uint64_t GetTimeUsTrampoline() noexcept
{
    Esp32S3WifiOsiAdapter* adapter = BoundAdapter();
    return (adapter != nullptr) ? adapter->MonotonicTimeUs() : 0ULL;
}

constexpr GbxWifiOsiFuncsTable kWifiOsiFuncsTable{
    MallocTrampoline,       ReallocTrampoline,     FreeTrampoline,        SemphrCreateTrampoline,
    SemphrTakeTrampoline,   SemphrGiveTrampoline,  MutexCreateTrampoline, MutexDeleteTrampoline,
    MutexLockTrampoline,    MutexUnlockTrampoline, QueueCreateTrampoline, QueueSendTrampoline,
    QueueRecvTrampoline,    TimerCreateTrampoline, TimerArmTrampoline,    EnterCriticalTrampoline,
    ExitCriticalTrampoline, GetTimeUsTrampoline,
};

} // namespace

void BindWifiOsiAdapter(Esp32S3WifiOsiAdapter* adapter) noexcept
{
    g_queueItemSizes.fill(0U);
    g_boundAdapter.store(adapter, std::memory_order_release);
}

const GbxWifiOsiFuncsTable* GetWifiOsiFuncsTable() noexcept
{
    return &kWifiOsiFuncsTable;
}

} // namespace gbx::hardware::realizations
