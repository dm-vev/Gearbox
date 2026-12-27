/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3WifiOsiExtended.cpp
 *
 * Extended zero-FreeRTOS Wi-Fi OSI primitives with blocking wait hooks and recursive mutexes.
 */

#include "gbx/Hardware/Realizations/Esp32S3WifiOsiExtended.hpp"

namespace gbx::hardware::realizations
{

Esp32S3WifiOsiExtended::Esp32S3WifiOsiExtended(Esp32S3WifiOsiAdapter& baseAdapter,
                                               Esp32S3CryptoAccel* cryptoAccel,
                                               WifiOsiSchedulerHooks schedHooks,
                                               Esp32S3WifiOsiPool* pool) noexcept
    : m_base(baseAdapter)
    , m_crypto(cryptoAccel)
    , m_schedHooks(schedHooks)
    , m_pool(pool)
{
}

std::uint32_t Esp32S3WifiOsiExtended::ActiveTaskId() const noexcept
{
    return (m_schedHooks.currentTaskId != nullptr)
               ? m_schedHooks.currentTaskId(m_schedHooks.context)
               : m_base.CurrentCoreId();
}

foundation::Expected<void*> Esp32S3WifiOsiExtended::AllocateTiered(std::size_t sizeBytes,
                                                                   bool dmaCapable) noexcept
{
    if (m_pool != nullptr)
    {
        return m_pool->Allocate(sizeBytes, dmaCapable ? WifiOsiPoolRegion::DramDma
                                                      : WifiOsiPoolRegion::PsramControl);
    }
    return m_base.Allocate(sizeBytes);
}

foundation::Expected<void*>
Esp32S3WifiOsiExtended::ReallocateTiered(void* pointer, std::size_t newSizeBytes) noexcept
{
    if (m_pool != nullptr && (pointer == nullptr || m_pool->OwnsPointer(pointer)))
    {
        return m_pool->Reallocate(pointer, newSizeBytes);
    }
    return m_base.Reallocate(pointer, newSizeBytes);
}

foundation::Status Esp32S3WifiOsiExtended::FreeTiered(void* pointer) noexcept
{
    if (m_pool != nullptr && m_pool->OwnsPointer(pointer))
    {
        return m_pool->Free(pointer);
    }
    return m_base.Free(pointer);
}

foundation::Status Esp32S3WifiOsiExtended::TakeSemaphoreWait(std::uint32_t handle,
                                                             std::uint32_t blockTimeTicks) noexcept
{
    std::uint32_t remaining = blockTimeTicks;
    for (;;)
    {
        const auto st = m_base.TakeSemaphore(handle);
        if (st.code() != foundation::StatusCode::WouldBlock || remaining == 0U ||
            m_schedHooks.yieldWaitTick == nullptr)
        {
            return st;
        }
        ++m_waitYieldCount;
        if (!m_schedHooks.yieldWaitTick(m_schedHooks.context, remaining))
        {
            return foundation::StatusCode::TimedOut;
        }
        --remaining;
    }
}

foundation::Status Esp32S3WifiOsiExtended::SendQueueWait(std::uint32_t handle,
                                                         std::span<const std::uint8_t> itemData,
                                                         std::uint32_t blockTimeTicks) noexcept
{
    std::uint32_t remaining = blockTimeTicks;
    for (;;)
    {
        const auto st = m_base.SendQueue(handle, itemData);
        if (st.code() != foundation::StatusCode::QueueFull || remaining == 0U ||
            m_schedHooks.yieldWaitTick == nullptr)
        {
            return st;
        }
        ++m_waitYieldCount;
        if (!m_schedHooks.yieldWaitTick(m_schedHooks.context, remaining))
        {
            return foundation::StatusCode::TimedOut;
        }
        --remaining;
    }
}

foundation::Status Esp32S3WifiOsiExtended::ReceiveQueueWait(std::uint32_t handle,
                                                            std::span<std::uint8_t> outItemData,
                                                            std::uint32_t blockTimeTicks) noexcept
{
    std::uint32_t remaining = blockTimeTicks;
    for (;;)
    {
        const auto st = m_base.ReceiveQueue(handle, outItemData);
        if (st.code() != foundation::StatusCode::QueueEmpty || remaining == 0U ||
            m_schedHooks.yieldWaitTick == nullptr)
        {
            return st;
        }
        ++m_waitYieldCount;
        if (!m_schedHooks.yieldWaitTick(m_schedHooks.context, remaining))
        {
            return foundation::StatusCode::TimedOut;
        }
        --remaining;
    }
}

foundation::Expected<std::uint32_t> Esp32S3WifiOsiExtended::CreateRecursiveMutex() noexcept
{
    const std::uint32_t saved = m_base.EnterCritical();
    for (std::uint32_t i = 0U; i < static_cast<std::uint32_t>(kMaxRecursiveMutexes); ++i)
    {
        if (!m_recMutexes[i].active)
        {
            m_recMutexes[i] = RecursiveMutexSlot{Esp32S3WifiOsiAdapter::kInvalidHandle, 0U, true};
            m_base.ExitCritical(saved);
            return i;
        }
    }
    m_base.ExitCritical(saved);
    return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfMemory});
}

foundation::Status Esp32S3WifiOsiExtended::DestroyRecursiveMutex(std::uint32_t handle) noexcept
{
    const std::uint32_t saved = m_base.EnterCritical();
    if (handle >= kMaxRecursiveMutexes || !m_recMutexes[handle].active)
    {
        m_base.ExitCritical(saved);
        return foundation::StatusCode::InvalidHandle;
    }
    if (m_recMutexes[handle].lockDepth > 0U)
    {
        m_base.ExitCritical(saved);
        return foundation::StatusCode::Busy;
    }
    m_recMutexes[handle] = RecursiveMutexSlot{};
    m_base.ExitCritical(saved);
    return foundation::StatusCode::Ok;
}

foundation::Status Esp32S3WifiOsiExtended::LockRecursiveMutex(std::uint32_t handle,
                                                              std::uint32_t ownerTaskId) noexcept
{
    const std::uint32_t saved = m_base.EnterCritical();
    if (handle >= kMaxRecursiveMutexes || !m_recMutexes[handle].active)
    {
        m_base.ExitCritical(saved);
        return foundation::StatusCode::InvalidHandle;
    }
    RecursiveMutexSlot& slot = m_recMutexes[handle];
    if (slot.lockDepth > 0U && slot.ownerTaskId != ownerTaskId)
    {
        m_base.ExitCritical(saved);
        return foundation::StatusCode::Busy;
    }
    slot.ownerTaskId = ownerTaskId;
    ++slot.lockDepth;
    m_base.ExitCritical(saved);
    return foundation::StatusCode::Ok;
}

foundation::Status
Esp32S3WifiOsiExtended::LockRecursiveMutexWait(std::uint32_t handle,
                                               std::uint32_t ownerTaskId) noexcept
{
    for (std::uint32_t tries = 0U; tries < 2000U; ++tries)
    {
        const auto st = LockRecursiveMutex(handle, ownerTaskId);
        if (st.code() != foundation::StatusCode::Busy || m_schedHooks.yieldWaitTick == nullptr)
        {
            return st;
        }
        ++m_waitYieldCount;
        if (!m_schedHooks.yieldWaitTick(m_schedHooks.context, 2000U - tries))
        {
            return foundation::StatusCode::TimedOut;
        }
    }
    return foundation::StatusCode::TimedOut;
}

foundation::Status Esp32S3WifiOsiExtended::UnlockRecursiveMutex(std::uint32_t handle,
                                                                std::uint32_t ownerTaskId) noexcept
{
    const std::uint32_t saved = m_base.EnterCritical();
    if (handle >= kMaxRecursiveMutexes || !m_recMutexes[handle].active)
    {
        m_base.ExitCritical(saved);
        return foundation::StatusCode::InvalidHandle;
    }
    RecursiveMutexSlot& slot = m_recMutexes[handle];
    if (slot.lockDepth == 0U || slot.ownerTaskId != ownerTaskId)
    {
        m_base.ExitCritical(saved);
        return (slot.lockDepth == 0U) ? foundation::StatusCode::InvalidState
                                      : foundation::StatusCode::AccessDenied;
    }
    --slot.lockDepth;
    if (slot.lockDepth == 0U)
    {
        slot.ownerTaskId = Esp32S3WifiOsiAdapter::kInvalidHandle;
    }
    m_base.ExitCritical(saved);
    return foundation::StatusCode::Ok;
}

foundation::Expected<std::uint32_t>
Esp32S3WifiOsiExtended::CreateCore0Task(WifiOsiTaskEntry entry, void* arg,
                                        std::uint32_t coreId) noexcept
{
    if (entry == nullptr)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    if (coreId != 0U)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::AccessDenied});
    }
    const std::uint32_t saved = m_base.EnterCritical();
    for (std::uint32_t i = 0U; i < static_cast<std::uint32_t>(kMaxRadioTasks); ++i)
    {
        if (!m_tasks[i].active)
        {
            m_tasks[i] = RadioTaskSlot{entry, arg, true};
            ++m_activeTasks;
            const auto hook = m_schedHooks.onTaskCreated;
            void* hookCtx = m_schedHooks.context;
            m_base.ExitCritical(saved);
            if (hook != nullptr)
            {
                hook(hookCtx, i, entry, arg);
            }
            return i;
        }
    }
    m_base.ExitCritical(saved);
    return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfMemory});
}

foundation::Status Esp32S3WifiOsiExtended::DeleteCore0Task(std::uint32_t handle) noexcept
{
    const std::uint32_t saved = m_base.EnterCritical();
    if (handle >= kMaxRadioTasks || !m_tasks[handle].active)
    {
        m_base.ExitCritical(saved);
        return foundation::StatusCode::InvalidHandle;
    }
    m_tasks[handle] = RadioTaskSlot{};
    --m_activeTasks;
    m_base.ExitCritical(saved);
    return foundation::StatusCode::Ok;
}

foundation::Expected<std::uint32_t> Esp32S3WifiOsiExtended::WaitEventBits(std::uint32_t handle,
                                                                          std::uint32_t waitMask,
                                                                          bool clearOnExit,
                                                                          bool waitAll) noexcept
{
    auto cur = m_base.ReadEventBits(handle);
    if (!cur.has_value())
    {
        return cur;
    }
    const std::uint32_t matched = (*cur) & waitMask;
    if (waitAll ? (matched != waitMask) : (matched == 0U))
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::WouldBlock});
    }
    if (clearOnExit)
    {
        static_cast<void>(m_base.ClearEventBits(handle, matched));
    }
    return *cur;
}

std::uint32_t Esp32S3WifiOsiExtended::NextRandomU32() noexcept
{
    if (m_crypto != nullptr)
    {
        if (const auto w = m_crypto->ReadTrngWord(); w.has_value())
        {
            return *w;
        }
    }
    std::uint32_t x = m_fallbackRng;
    x ^= x << 13U;
    x ^= x >> 17U;
    x ^= x << 5U;
    m_fallbackRng = x;
    return x;
}

void Esp32S3WifiOsiExtended::DelayUs(std::uint32_t microseconds) noexcept
{
    m_totalDelayUs += microseconds;
#if defined(GEARBOX_TARGET_ESP32S3)
    if (microseconds == 0U)
    {
        return;
    }
    constexpr std::uint32_t kCyclesPerUs = 240U;
    std::uint32_t remaining = microseconds;
    while (remaining > 0U)
    {
        const std::uint32_t stepUs = (remaining > 1000U) ? 1000U : remaining;
        const std::uint32_t waitCycles = stepUs * kCyclesPerUs;
        std::uint32_t start = 0U;
        asm volatile("rsr %0, ccount" : "=r"(start));
        for (;;)
        {
            std::uint32_t now = 0U;
            asm volatile("rsr %0, ccount" : "=r"(now));
            if (static_cast<std::uint32_t>(now - start) >= waitCycles)
            {
                break;
            }
        }
        remaining -= stepUs;
    }
#endif
}

} // namespace gbx::hardware::realizations
