/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3WifiOsiExtendedTable.cpp
 *
 * C callback trampoline table binding the extended Wi-Fi OSI adapter to radio blobs.
 */

#include "gbx/Hardware/Realizations/Esp32S3WifiOsiExtended.hpp"

#include <atomic>

namespace gbx::hardware::realizations
{
namespace
{

std::atomic<Esp32S3WifiOsiExtended*> g_boundExt{nullptr};

[[nodiscard]] Esp32S3WifiOsiExtended* BoundExt() noexcept
{
    return g_boundExt.load(std::memory_order_acquire);
}

[[nodiscard]] void* EncodeExtHandle(std::uint32_t handle) noexcept
{
    return reinterpret_cast<void*>(static_cast<std::uintptr_t>(handle) + 1U);
}

[[nodiscard]] std::uint32_t DecodeExtHandle(const void* ptr) noexcept
{
    return (ptr != nullptr) ? static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(ptr) - 1U)
                            : Esp32S3WifiOsiAdapter::kInvalidHandle;
}

void* MallocDmaCb(std::size_t n) noexcept
{
    auto* ext = BoundExt();
    if (ext == nullptr)
    {
        return nullptr;
    }
    const auto res = ext->AllocateTiered(n, true);
    return res.has_value() ? *res : nullptr;
}

void* MallocControlCb(std::size_t n) noexcept
{
    auto* ext = BoundExt();
    if (ext == nullptr)
    {
        return nullptr;
    }
    const auto res = ext->AllocateTiered(n, false);
    return res.has_value() ? *res : nullptr;
}

void FreeAnyCb(void* p) noexcept
{
    if (auto* ext = BoundExt(); ext != nullptr)
    {
        static_cast<void>(ext->FreeTiered(p));
    }
}

std::int32_t SemphrTakeBlockingCb(void* sem, std::uint32_t ticks) noexcept
{
    auto* ext = BoundExt();
    return (ext != nullptr && ext->TakeSemaphoreWait(DecodeExtHandle(sem), ticks).is_ok()) ? 1 : 0;
}

void SemphrDeleteCb(void* sem) noexcept
{
    if (auto* ext = BoundExt(); ext != nullptr)
    {
        static_cast<void>(ext->Base().DestroySemaphore(DecodeExtHandle(sem)));
    }
}

void QueueDeleteCb(void* q) noexcept
{
    if (auto* ext = BoundExt(); ext != nullptr)
    {
        static_cast<void>(ext->Base().DestroyQueue(DecodeExtHandle(q)));
    }
}

std::int32_t TimerDisarmCb(void* t) noexcept
{
    auto* ext = BoundExt();
    return (ext != nullptr && ext->Base().DisarmTimer(DecodeExtHandle(t)).is_ok()) ? 1 : 0;
}

void TimerDeleteCb(void* t) noexcept
{
    if (auto* ext = BoundExt(); ext != nullptr)
    {
        static_cast<void>(ext->Base().DestroyTimer(DecodeExtHandle(t)));
    }
}

void* RecMutexCreateCb() noexcept
{
    auto* ext = BoundExt();
    const auto h = (ext != nullptr)
                       ? ext->CreateRecursiveMutex()
                       : foundation::Expected<std::uint32_t>{foundation::StatusCode::InvalidState};
    return h.has_value() ? EncodeExtHandle(*h) : nullptr;
}

void RecMutexDeleteCb(void* m) noexcept
{
    if (auto* ext = BoundExt(); ext != nullptr)
    {
        static_cast<void>(ext->DestroyRecursiveMutex(DecodeExtHandle(m)));
    }
}

std::int32_t RecMutexLockCb(void* m) noexcept
{
    auto* ext = BoundExt();
    return (ext != nullptr &&
            ext->LockRecursiveMutex(DecodeExtHandle(m), ext->ActiveTaskId()).is_ok())
               ? 1
               : 0;
}

std::int32_t RecMutexUnlockCb(void* m) noexcept
{
    auto* ext = BoundExt();
    return (ext != nullptr &&
            ext->UnlockRecursiveMutex(DecodeExtHandle(m), ext->ActiveTaskId()).is_ok())
               ? 1
               : 0;
}

void* EventGroupCreateCb() noexcept
{
    auto* ext = BoundExt();
    const auto h = (ext != nullptr)
                       ? ext->Base().CreateEventGroup()
                       : foundation::Expected<std::uint32_t>{foundation::StatusCode::InvalidState};
    return h.has_value() ? EncodeExtHandle(*h) : nullptr;
}

void EventGroupDeleteCb(void* g) noexcept
{
    if (auto* ext = BoundExt(); ext != nullptr)
    {
        static_cast<void>(ext->Base().DestroyEventGroup(DecodeExtHandle(g)));
    }
}

std::uint32_t EventGroupSetBitsCb(void* g, std::uint32_t bits) noexcept
{
    auto* ext = BoundExt();
    if (ext == nullptr)
    {
        return 0U;
    }
    const std::uint32_t h = DecodeExtHandle(g);
    static_cast<void>(ext->Base().SetEventBits(h, bits));
    const auto cur = ext->Base().ReadEventBits(h);
    return cur.has_value() ? *cur : 0U;
}

std::uint32_t EventGroupClearBitsCb(void* g, std::uint32_t bits) noexcept
{
    auto* ext = BoundExt();
    if (ext == nullptr)
    {
        return 0U;
    }
    const std::uint32_t h = DecodeExtHandle(g);
    static_cast<void>(ext->Base().ClearEventBits(h, bits));
    const auto cur = ext->Base().ReadEventBits(h);
    return cur.has_value() ? *cur : 0U;
}

std::uint32_t EventGroupWaitBitsCb(void* g, std::uint32_t bits, bool clear, bool all) noexcept
{
    auto* ext = BoundExt();
    const auto res =
        (ext != nullptr)
            ? ext->WaitEventBits(DecodeExtHandle(g), bits, clear, all)
            : foundation::Expected<std::uint32_t>{foundation::StatusCode::InvalidState};
    return res.has_value() ? *res : 0U;
}

void* TaskCreateCb(WifiOsiTaskEntry entry, void* arg, std::uint32_t coreId) noexcept
{
    auto* ext = BoundExt();
    const auto h = (ext != nullptr)
                       ? ext->CreateCore0Task(entry, arg, coreId)
                       : foundation::Expected<std::uint32_t>{foundation::StatusCode::InvalidState};
    return h.has_value() ? EncodeExtHandle(*h) : nullptr;
}

void TaskDeleteCb(void* t) noexcept
{
    if (auto* ext = BoundExt(); ext != nullptr)
    {
        static_cast<void>(ext->DeleteCore0Task(DecodeExtHandle(t)));
    }
}

std::uint32_t GetRandomCb() noexcept
{
    auto* ext = BoundExt();
    return (ext != nullptr) ? ext->NextRandomU32() : 0U;
}

void DelayUsCb(std::uint32_t us) noexcept
{
    if (auto* ext = BoundExt(); ext != nullptr)
    {
        ext->DelayUs(us);
    }
}

} // namespace

void BindWifiOsiExtended(Esp32S3WifiOsiExtended* extended) noexcept
{
    BindWifiOsiAdapter((extended != nullptr) ? &extended->Base() : nullptr);
    g_boundExt.store(extended, std::memory_order_release);
}

const GbxWifiOsiExtendedTable* GetWifiOsiExtendedTable() noexcept
{
    static const GbxWifiOsiExtendedTable kTable{
        GetWifiOsiFuncsTable(),
        MallocDmaCb,
        MallocControlCb,
        FreeAnyCb,
        SemphrTakeBlockingCb,
        SemphrDeleteCb,
        QueueDeleteCb,
        TimerDisarmCb,
        TimerDeleteCb,
        RecMutexCreateCb,
        RecMutexDeleteCb,
        RecMutexLockCb,
        RecMutexUnlockCb,
        EventGroupCreateCb,
        EventGroupDeleteCb,
        EventGroupSetBitsCb,
        EventGroupClearBitsCb,
        EventGroupWaitBitsCb,
        TaskCreateCb,
        TaskDeleteCb,
        GetRandomCb,
        DelayUsCb,
    };
    return &kTable;
}

} // namespace gbx::hardware::realizations
