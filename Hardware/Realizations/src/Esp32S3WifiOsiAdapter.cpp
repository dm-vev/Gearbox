/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project | Layer 1: GbxHardwareRealizations
 * File: Esp32S3WifiOsiAdapter.cpp — Static-pool Core-0 Wi-Fi OSI primitives.
 */
#include "gbx/Hardware/Realizations/Esp32S3WifiOsiAdapter.hpp"
#include <cstring>
namespace gbx::hardware::realizations
{
namespace
{
class CriticalGuard
{
public:
    explicit CriticalGuard(Esp32S3WifiOsiAdapter& owner) noexcept
        : m_owner(owner)
        , m_saved(owner.EnterCritical())
    {
    }
    ~CriticalGuard() noexcept { m_owner.ExitCritical(m_saved); }
    CriticalGuard(const CriticalGuard&) = delete;
    CriticalGuard& operator=(const CriticalGuard&) = delete;

private:
    Esp32S3WifiOsiAdapter& m_owner;
    std::uint32_t m_saved;
};
} // namespace

std::size_t Esp32S3WifiOsiAdapter::FindPoolSlotIndex(const void* pointer) const noexcept
{
    for (std::size_t i = 0U; pointer != nullptr && i < kPoolSlotCount; ++i)
    {
        if (m_pool[i].storage.data() == pointer)
        {
            return i;
        }
    }
    return kPoolSlotCount;
}

foundation::Expected<void*> Esp32S3WifiOsiAdapter::Allocate(std::size_t sizeBytes) noexcept
{
    const CriticalGuard guard{*this};
    if (sizeBytes == 0U || sizeBytes > kPoolSlotBytes)
    {
        ++m_failedAllocations;
        return foundation::Status{(sizeBytes == 0U) ? foundation::StatusCode::InvalidArgument
                                                    : foundation::StatusCode::OutOfMemory};
    }
    for (std::size_t i = 0U; i < kPoolSlotCount; ++i)
    {
        if (!m_pool[i].inUse)
        {
            m_pool[i].inUse = true;
            m_pool[i].requestedBytes = sizeBytes;
            m_pool[i].storage.fill(0U);
            ++m_activeAllocations;
            m_activeAllocatedBytes += sizeBytes;
            m_peakAllocations =
                (m_activeAllocations > m_peakAllocations) ? m_activeAllocations : m_peakAllocations;
            return static_cast<void*>(m_pool[i].storage.data());
        }
    }
    ++m_failedAllocations;
    return foundation::Status{foundation::StatusCode::OutOfMemory};
}

foundation::Expected<void*> Esp32S3WifiOsiAdapter::Reallocate(void* pointer,
                                                              std::size_t newSizeBytes) noexcept
{
    if (pointer == nullptr)
    {
        return Allocate(newSizeBytes);
    }
    if (newSizeBytes == 0U)
    {
        if (const auto s = Free(pointer); !s.is_ok())
        {
            return s;
        }
        return static_cast<void*>(nullptr);
    }
    const CriticalGuard guard{*this};
    if (newSizeBytes > kPoolSlotBytes)
    {
        ++m_failedAllocations;
        return foundation::Status{foundation::StatusCode::OutOfMemory};
    }
    const std::size_t idx = FindPoolSlotIndex(pointer);
    if (idx == kPoolSlotCount || !m_pool[idx].inUse)
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    const std::size_t oldBytes = m_pool[idx].requestedBytes;
    m_activeAllocatedBytes = (m_activeAllocatedBytes - oldBytes) + newSizeBytes;
    m_pool[idx].requestedBytes = newSizeBytes;
    if (newSizeBytes > oldBytes)
    {
        std::memset(m_pool[idx].storage.data() + oldBytes, 0, newSizeBytes - oldBytes);
    }
    return pointer;
}

foundation::Status Esp32S3WifiOsiAdapter::Free(void* pointer) noexcept
{
    if (pointer == nullptr)
    {
        return foundation::StatusCode::Ok;
    }
    const CriticalGuard guard{*this};
    const std::size_t idx = FindPoolSlotIndex(pointer);
    if (idx == kPoolSlotCount)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (!m_pool[idx].inUse)
    {
        return foundation::StatusCode::DoubleFree;
    }
    m_activeAllocatedBytes -= m_pool[idx].requestedBytes;
    --m_activeAllocations;
    m_pool[idx].requestedBytes = 0U;
    m_pool[idx].inUse = false;
    return foundation::StatusCode::Ok;
}

foundation::Expected<std::uint32_t>
Esp32S3WifiOsiAdapter::CreateSemaphore(std::uint32_t maxCount, std::uint32_t initialCount) noexcept
{
    if (maxCount == 0U || initialCount > maxCount)
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    const CriticalGuard guard{*this};
    const auto h = AllocSlot(m_semaphores);
    if (h.has_value())
    {
        m_semaphores[h.value()] = SemaphoreSlot{initialCount, maxCount, true};
    }
    return h;
}

foundation::Status Esp32S3WifiOsiAdapter::TakeSemaphore(std::uint32_t handle) noexcept
{
    const CriticalGuard guard{*this};
    if (handle >= kMaxSemaphores || !m_semaphores[handle].active)
    {
        return foundation::StatusCode::InvalidHandle;
    }
    if (m_semaphores[handle].count == 0U)
    {
        return foundation::StatusCode::WouldBlock;
    }
    --m_semaphores[handle].count;
    return foundation::StatusCode::Ok;
}

foundation::Status Esp32S3WifiOsiAdapter::GiveSemaphore(std::uint32_t handle) noexcept
{
    const CriticalGuard guard{*this};
    if (handle >= kMaxSemaphores || !m_semaphores[handle].active)
    {
        return foundation::StatusCode::InvalidHandle;
    }
    if (m_semaphores[handle].count >= m_semaphores[handle].maxCount)
    {
        return foundation::StatusCode::OutOfRange;
    }
    ++m_semaphores[handle].count;
    return foundation::StatusCode::Ok;
}

foundation::Status Esp32S3WifiOsiAdapter::DestroyMutex(std::uint32_t handle) noexcept
{
    const CriticalGuard guard{*this};
    if (handle >= kMaxMutexes || !m_mutexes[handle].active)
    {
        return foundation::StatusCode::InvalidHandle;
    }
    if (m_mutexes[handle].locked)
    {
        return foundation::StatusCode::Busy;
    }
    return FreeSlot(m_mutexes, handle);
}

foundation::Status Esp32S3WifiOsiAdapter::LockMutex(std::uint32_t handle,
                                                    std::uint32_t ownerId) noexcept
{
    const CriticalGuard guard{*this};
    if (handle >= kMaxMutexes || !m_mutexes[handle].active)
    {
        return foundation::StatusCode::InvalidHandle;
    }
    if (m_mutexes[handle].locked)
    {
        return foundation::StatusCode::Busy;
    }
    m_mutexes[handle].locked = true;
    m_mutexes[handle].ownerId = ownerId;
    return foundation::StatusCode::Ok;
}

foundation::Status Esp32S3WifiOsiAdapter::UnlockMutex(std::uint32_t handle,
                                                      std::uint32_t ownerId) noexcept
{
    const CriticalGuard guard{*this};
    if (handle >= kMaxMutexes || !m_mutexes[handle].active)
    {
        return foundation::StatusCode::InvalidHandle;
    }
    if (!m_mutexes[handle].locked)
    {
        return foundation::StatusCode::InvalidState;
    }
    if (m_mutexes[handle].ownerId != ownerId)
    {
        return foundation::StatusCode::AccessDenied;
    }
    m_mutexes[handle].locked = false;
    m_mutexes[handle].ownerId = kInvalidHandle;
    return foundation::StatusCode::Ok;
}

foundation::Expected<std::uint32_t>
Esp32S3WifiOsiAdapter::CreateQueue(std::size_t itemSizeBytes, std::size_t capacity) noexcept
{
    if (itemSizeBytes == 0U || itemSizeBytes > kQueueItemMaxBytes || capacity == 0U ||
        capacity > kQueueMaxItems)
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    const CriticalGuard guard{*this};
    const auto h = AllocSlot(m_queues);
    if (h.has_value())
    {
        m_queues[h.value()].itemSizeBytes = itemSizeBytes;
        m_queues[h.value()].capacity = capacity;
    }
    return h;
}

foundation::Status Esp32S3WifiOsiAdapter::SendQueue(std::uint32_t handle,
                                                    std::span<const std::uint8_t> itemData) noexcept
{
    const CriticalGuard guard{*this};
    if (handle >= kMaxQueues || !m_queues[handle].active)
    {
        return foundation::StatusCode::InvalidHandle;
    }
    QueueSlot& q = m_queues[handle];
    if (itemData.size() != q.itemSizeBytes)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (q.depth >= q.capacity)
    {
        return foundation::StatusCode::QueueFull;
    }
    std::memcpy(q.items[q.tail].data(), itemData.data(), q.itemSizeBytes);
    q.tail = (q.tail + 1U) % q.capacity;
    ++q.depth;
    return foundation::StatusCode::Ok;
}

foundation::Status Esp32S3WifiOsiAdapter::ReceiveQueue(std::uint32_t handle,
                                                       std::span<std::uint8_t> outItemData) noexcept
{
    const CriticalGuard guard{*this};
    if (handle >= kMaxQueues || !m_queues[handle].active)
    {
        return foundation::StatusCode::InvalidHandle;
    }
    QueueSlot& q = m_queues[handle];
    if (outItemData.size() != q.itemSizeBytes)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (q.depth == 0U)
    {
        return foundation::StatusCode::QueueEmpty;
    }
    std::memcpy(outItemData.data(), q.items[q.head].data(), q.itemSizeBytes);
    q.head = (q.head + 1U) % q.capacity;
    --q.depth;
    return foundation::StatusCode::Ok;
}

foundation::Expected<std::uint32_t> Esp32S3WifiOsiAdapter::CreateTimer(OsiTimerCallback callback,
                                                                       void* context) noexcept
{
    if (callback == nullptr)
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    const CriticalGuard guard{*this};
    const auto h = AllocSlot(m_timers);
    if (h.has_value())
    {
        m_timers[h.value()] = TimerSlot{callback, context, 0U, 0U, false, false, true};
    }
    return h;
}

foundation::Status Esp32S3WifiOsiAdapter::ArmTimer(std::uint32_t handle, std::uint64_t periodUs,
                                                   bool periodic) noexcept
{
    if (periodUs == 0ULL && periodic)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    const CriticalGuard guard{*this};
    if (handle >= kMaxTimers || !m_timers[handle].active)
    {
        return foundation::StatusCode::InvalidHandle;
    }
    m_timers[handle].periodUs = periodUs;
    m_timers[handle].deadlineUs = MonotonicTimeUs() + periodUs;
    m_timers[handle].periodic = periodic;
    m_timers[handle].armed = true;
    return foundation::StatusCode::Ok;
}

std::uint32_t Esp32S3WifiOsiAdapter::PollTimers(std::uint64_t nowUs) noexcept
{
    std::uint32_t fired = 0U;
    for (auto& timer : m_timers)
    {
        OsiTimerCallback cb = nullptr;
        void* ctx = nullptr;
        {
            const CriticalGuard guard{*this};
            if (!timer.active || !timer.armed || nowUs < timer.deadlineUs)
            {
                continue;
            }
            timer.deadlineUs = timer.periodic ? (nowUs + timer.periodUs) : timer.deadlineUs;
            timer.armed = timer.periodic;
            cb = timer.callback;
            ctx = timer.context;
        }
        cb(ctx);
        ++fired;
    }
    return fired;
}

} // namespace gbx::hardware::realizations
