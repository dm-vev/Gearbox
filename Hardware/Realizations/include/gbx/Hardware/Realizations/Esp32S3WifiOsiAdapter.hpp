/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3WifiOsiAdapter.hpp
 *
 * Static-pool Core-0 radio OSI adapter satisfying Espressif `wifi_osi_funcs_t`
 * primitives with zero heap allocation and zero external RTOS dependencies.
 */

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::hardware::realizations
{

using OsiTimerCallback = void (*)(void* context) noexcept;

struct WifiOsiHooks
{
    std::uint64_t (*monotonicTimeUs)(void* context) noexcept {nullptr};
    std::uint32_t (*currentCoreId)(void* context) noexcept {nullptr};
    std::uint32_t (*irqSave)(void* context) noexcept {nullptr};
    void (*irqRestore)(void* context, std::uint32_t savedState) noexcept {nullptr};
    void* context{nullptr};
};

struct WifiOsiStats
{
    std::size_t activeAllocations{0U};
    std::size_t activeAllocatedBytes{0U};
    std::size_t peakAllocations{0U};
    std::uint32_t failedAllocations{0U};
    std::uint32_t coreMismatchCount{0U};
};

// Layer 1 static-pool Core-0 radio OSI adapter compatible with wifi_osi_funcs_t
// requirements using zero heap allocation and zero external RTOS dependencies.
class Esp32S3WifiOsiAdapter
{
public:
    static constexpr std::uint32_t kInvalidHandle = 0xFFFFFFFFU;
    static constexpr std::size_t kPoolSlotCount = 16U;
    static constexpr std::size_t kPoolSlotBytes = 256U;
    static constexpr std::size_t kMaxSemaphores = 16U;
    static constexpr std::size_t kMaxMutexes = 12U;
    static constexpr std::size_t kMaxQueues = 8U;
    static constexpr std::size_t kQueueMaxItems = 32U;
    static constexpr std::size_t kQueueItemMaxBytes = 32U;
    static constexpr std::size_t kMaxTimers = 48U;
    static constexpr std::size_t kMaxEventGroups = 4U;

    explicit Esp32S3WifiOsiAdapter(const WifiOsiHooks& hooks = {}) noexcept
        : m_hooks(hooks)
    {
    }

    [[nodiscard]] std::uint32_t EnterCritical() noexcept
    {
        const std::uint32_t saved =
            (m_hooks.irqSave != nullptr) ? m_hooks.irqSave(m_hooks.context) : 0U;
        while (m_spinlock.test_and_set(std::memory_order_acquire))
        {
        }
        return saved;
    }

    void ExitCritical(std::uint32_t savedState) noexcept
    {
        m_spinlock.clear(std::memory_order_release);
        if (m_hooks.irqRestore != nullptr)
        {
            m_hooks.irqRestore(m_hooks.context, savedState);
        }
    }

    [[nodiscard]] std::uint64_t MonotonicTimeUs() const noexcept
    {
        return (m_hooks.monotonicTimeUs != nullptr) ? m_hooks.monotonicTimeUs(m_hooks.context)
                                                    : 0ULL;
    }

    [[nodiscard]] std::uint32_t CurrentCoreId() const noexcept
    {
        return (m_hooks.currentCoreId != nullptr) ? m_hooks.currentCoreId(m_hooks.context) : 0U;
    }

    [[nodiscard]] foundation::Status VerifyCore0Pinned() noexcept
    {
        if (CurrentCoreId() != 0U)
        {
            ++m_coreMismatchCount;
            return foundation::StatusCode::AccessDenied;
        }
        return foundation::StatusCode::Ok;
    }

    [[nodiscard]] foundation::Expected<void*> Allocate(std::size_t sizeBytes) noexcept;
    [[nodiscard]] foundation::Expected<void*> Reallocate(void* pointer,
                                                         std::size_t newSizeBytes) noexcept;
    [[nodiscard]] foundation::Status Free(void* pointer) noexcept;
    [[nodiscard]] std::size_t LeakCount() const noexcept { return m_activeAllocations; }
    [[nodiscard]] WifiOsiStats Stats() const noexcept
    {
        return WifiOsiStats{m_activeAllocations, m_activeAllocatedBytes, m_peakAllocations,
                            m_failedAllocations, m_coreMismatchCount};
    }

    [[nodiscard]] foundation::Expected<std::uint32_t>
    CreateSemaphore(std::uint32_t maxCount, std::uint32_t initialCount) noexcept;
    [[nodiscard]] foundation::Status DestroySemaphore(std::uint32_t handle) noexcept
    {
        return FreeSlot(m_semaphores, handle);
    }
    [[nodiscard]] foundation::Status TakeSemaphore(std::uint32_t handle) noexcept;
    [[nodiscard]] foundation::Status GiveSemaphore(std::uint32_t handle) noexcept;

    [[nodiscard]] foundation::Expected<std::uint32_t> CreateMutex() noexcept
    {
        return AllocSlot(m_mutexes);
    }
    [[nodiscard]] foundation::Status DestroyMutex(std::uint32_t handle) noexcept;
    [[nodiscard]] foundation::Status LockMutex(std::uint32_t handle,
                                               std::uint32_t ownerId) noexcept;
    [[nodiscard]] foundation::Status UnlockMutex(std::uint32_t handle,
                                                 std::uint32_t ownerId) noexcept;

    [[nodiscard]] foundation::Expected<std::uint32_t> CreateQueue(std::size_t itemSizeBytes,
                                                                  std::size_t capacity) noexcept;
    [[nodiscard]] foundation::Status DestroyQueue(std::uint32_t handle) noexcept
    {
        return FreeSlot(m_queues, handle);
    }
    [[nodiscard]] foundation::Status SendQueue(std::uint32_t handle,
                                               std::span<const std::uint8_t> itemData,
                                               bool front = false) noexcept;
    [[nodiscard]] foundation::Status ReceiveQueue(std::uint32_t handle,
                                                  std::span<std::uint8_t> outItemData) noexcept;
    [[nodiscard]] foundation::Expected<std::size_t> QueueDepth(std::uint32_t handle) const noexcept
    {
        if (handle >= kMaxQueues || !m_queues[handle].active)
        {
            return foundation::Status{foundation::StatusCode::InvalidHandle};
        }
        return m_queues[handle].depth;
    }

    [[nodiscard]] foundation::Expected<std::uint32_t> CreateTimer(OsiTimerCallback callback,
                                                                  void* context) noexcept;
    [[nodiscard]] foundation::Status RebindTimer(std::uint32_t handle, OsiTimerCallback callback,
                                                 void* context) noexcept
    {
        if (callback == nullptr)
        {
            return foundation::StatusCode::InvalidArgument;
        }
        const std::uint32_t saved = EnterCritical();
        if (handle >= kMaxTimers || !m_timers[handle].active)
        {
            ExitCritical(saved);
            return foundation::StatusCode::InvalidHandle;
        }
        m_timers[handle].callback = callback;
        m_timers[handle].context = context;
        m_timers[handle].armed = false;
        ExitCritical(saved);
        return foundation::StatusCode::Ok;
    }
    [[nodiscard]] foundation::Status DestroyTimer(std::uint32_t handle) noexcept
    {
        return FreeSlot(m_timers, handle);
    }
    [[nodiscard]] foundation::Status ArmTimer(std::uint32_t handle, std::uint64_t periodUs,
                                              bool periodic) noexcept;
    [[nodiscard]] foundation::Status DisarmTimer(std::uint32_t handle) noexcept
    {
        if (handle >= kMaxTimers || !m_timers[handle].active)
        {
            return foundation::StatusCode::InvalidHandle;
        }
        m_timers[handle].armed = false;
        return foundation::StatusCode::Ok;
    }
    std::uint32_t PollTimers(std::uint64_t nowUs) noexcept;

    [[nodiscard]] foundation::Expected<std::uint32_t> CreateEventGroup() noexcept
    {
        return AllocSlot(m_eventGroups);
    }
    [[nodiscard]] foundation::Status DestroyEventGroup(std::uint32_t handle) noexcept
    {
        return FreeSlot(m_eventGroups, handle);
    }
    [[nodiscard]] foundation::Status SetEventBits(std::uint32_t handle, std::uint32_t bits) noexcept
    {
        if (handle >= kMaxEventGroups || !m_eventGroups[handle].active)
        {
            return foundation::StatusCode::InvalidHandle;
        }
        m_eventGroups[handle].bits |= bits;
        return foundation::StatusCode::Ok;
    }
    [[nodiscard]] foundation::Status ClearEventBits(std::uint32_t handle,
                                                    std::uint32_t bits) noexcept
    {
        if (handle >= kMaxEventGroups || !m_eventGroups[handle].active)
        {
            return foundation::StatusCode::InvalidHandle;
        }
        m_eventGroups[handle].bits &= ~bits;
        return foundation::StatusCode::Ok;
    }
    [[nodiscard]] foundation::Expected<std::uint32_t>
    ReadEventBits(std::uint32_t handle) const noexcept
    {
        if (handle >= kMaxEventGroups || !m_eventGroups[handle].active)
        {
            return foundation::Status{foundation::StatusCode::InvalidHandle};
        }
        return m_eventGroups[handle].bits;
    }

private:
    struct alignas(8) PoolSlot
    {
        std::array<std::uint8_t, kPoolSlotBytes> storage{};
        std::size_t requestedBytes{0U};
        bool inUse{false};
    };

    struct SemaphoreSlot
    {
        std::uint32_t count{0U};
        std::uint32_t maxCount{0U};
        bool active{false};
    };

    struct MutexSlot
    {
        std::uint32_t ownerId{kInvalidHandle};
        bool locked{false};
        bool active{false};
    };

    struct QueueSlot
    {
        std::array<std::array<std::uint8_t, kQueueItemMaxBytes>, kQueueMaxItems> items{};
        std::size_t itemSizeBytes{0U};
        std::size_t capacity{0U};
        std::size_t head{0U};
        std::size_t tail{0U};
        std::size_t depth{0U};
        bool active{false};
    };

    struct TimerSlot
    {
        OsiTimerCallback callback{nullptr};
        void* context{nullptr};
        std::uint64_t periodUs{0U};
        std::uint64_t deadlineUs{0U};
        bool periodic{false};
        bool armed{false};
        bool active{false};
    };

    struct EventGroupSlot
    {
        std::uint32_t bits{0U};
        bool active{false};
    };

    template <typename SlotType, std::size_t SlotCount>
    [[nodiscard]] static foundation::Expected<std::uint32_t>
    AllocSlot(std::array<SlotType, SlotCount>& slots) noexcept
    {
        for (std::uint32_t i = 0U; i < static_cast<std::uint32_t>(SlotCount); ++i)
        {
            if (!slots[i].active)
            {
                slots[i] = SlotType{};
                slots[i].active = true;
                return i;
            }
        }
        return foundation::Status{foundation::StatusCode::OutOfMemory};
    }

    template <typename SlotType, std::size_t SlotCount>
    [[nodiscard]] static foundation::Status FreeSlot(std::array<SlotType, SlotCount>& slots,
                                                     std::uint32_t handle) noexcept
    {
        if (handle >= SlotCount || !slots[handle].active)
        {
            return foundation::StatusCode::InvalidHandle;
        }
        slots[handle] = SlotType{};
        return foundation::StatusCode::Ok;
    }

    [[nodiscard]] std::size_t FindPoolSlotIndex(const void* pointer) const noexcept;

    WifiOsiHooks m_hooks{};
    std::atomic_flag m_spinlock = ATOMIC_FLAG_INIT;
    std::array<PoolSlot, kPoolSlotCount> m_pool{};
    std::array<SemaphoreSlot, kMaxSemaphores> m_semaphores{};
    std::array<MutexSlot, kMaxMutexes> m_mutexes{};
    std::array<QueueSlot, kMaxQueues> m_queues{};
    std::array<TimerSlot, kMaxTimers> m_timers{};
    std::array<EventGroupSlot, kMaxEventGroups> m_eventGroups{};
    std::size_t m_activeAllocations{0U};
    std::size_t m_activeAllocatedBytes{0U};
    std::size_t m_peakAllocations{0U};
    std::uint32_t m_failedAllocations{0U};
    std::uint32_t m_coreMismatchCount{0U};
};

} // namespace gbx::hardware::realizations
