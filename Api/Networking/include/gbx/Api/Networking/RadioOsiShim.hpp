/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   RadioOsiShim.hpp
 *
 * RTOS-free radio OSI shim vtable, typed C++20 wrapper enforcing Core-0
 * affinity, and static-pool fake host backend with leak accounting.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::networking
{
using OsiMutexHandle = std::uint32_t;
using OsiSemaphoreHandle = std::uint32_t;
using OsiQueueHandle = std::uint32_t;
using OsiTimerHandle = std::uint32_t;
using OsiTaskHandle = std::uint32_t;
inline constexpr OsiMutexHandle kInvalidOsiHandle = 0U;
inline constexpr std::uint32_t kRadioOsiCoreZero = 0U;
using OsiTimerCallback = void (*)(void* arg) noexcept;
using OsiTaskEntry = void (*)(void* arg) noexcept;
/// @brief RTOS-free Core-0 radio OSI function-pointer vtable.
struct RadioOsiFuncs
{
    void* ctx{nullptr};
    std::uint32_t (*coreId)(void*) noexcept {nullptr};
    std::uint64_t (*nowUs)(void*) noexcept {nullptr};
    void* (*allocBytes)(void*, std::size_t) noexcept {nullptr};
    void* (*callocBytes)(void*, std::size_t, std::size_t) noexcept {nullptr};
    void* (*reallocBytes)(void*, void*, std::size_t) noexcept {nullptr};
    void (*freeBytes)(void*, void*) noexcept {nullptr};
    OsiMutexHandle (*mutexCreate)(void*) noexcept {nullptr};
    bool (*mutexLock)(void*, OsiMutexHandle, std::uint32_t) noexcept {nullptr};
    bool (*mutexUnlock)(void*, OsiMutexHandle) noexcept {nullptr};
    void (*mutexDelete)(void*, OsiMutexHandle) noexcept {nullptr};
    OsiSemaphoreHandle (*semCreate)(void*, std::uint32_t, std::uint32_t) noexcept {nullptr};
    bool (*semTake)(void*, OsiSemaphoreHandle, std::uint32_t) noexcept {nullptr};
    bool (*semGive)(void*, OsiSemaphoreHandle) noexcept {nullptr};
    void (*semDelete)(void*, OsiSemaphoreHandle) noexcept {nullptr};
    OsiQueueHandle (*queueCreate)(void*, std::uint32_t, std::uint32_t) noexcept {nullptr};
    bool (*queueSend)(void*, OsiQueueHandle, const void*, std::uint32_t) noexcept {nullptr};
    bool (*queueReceive)(void*, OsiQueueHandle, void*, std::uint32_t) noexcept {nullptr};
    void (*queueDelete)(void*, OsiQueueHandle) noexcept {nullptr};
    OsiTimerHandle (*timerCreate)(void*, OsiTimerCallback, void*) noexcept {nullptr};
    bool (*timerArm)(void*, OsiTimerHandle, std::uint64_t, bool) noexcept {nullptr};
    bool (*timerDisarm)(void*, OsiTimerHandle) noexcept {nullptr};
    void (*timerDelete)(void*, OsiTimerHandle) noexcept {nullptr};
    OsiTaskHandle (*taskCreate)(void*, const char*, OsiTaskEntry, void*,
                                std::uint32_t) noexcept {nullptr};
    void (*taskDelete)(void*, OsiTaskHandle) noexcept {nullptr};
};

/// @brief Allocation, handle, and timer counters exposed by HostRadioOsiBackend.
struct RadioOsiStats
{
    std::uint32_t liveAllocations{0U};
    std::uint32_t totalAllocations{0U};
    std::uint32_t totalFrees{0U};
    std::size_t liveBytes{0U};
    std::size_t peakBytes{0U};
    std::uint32_t allocFailures{0U};
    std::uint32_t liveMutexes{0U};
    std::uint32_t liveSemaphores{0U};
    std::uint32_t liveQueues{0U};
    std::uint32_t liveTimers{0U};
    std::uint32_t liveTasks{0U};
    std::uint32_t timerFires{0U};
    std::uint64_t nowUs{0ULL};
    [[nodiscard]] constexpr bool HasLeaks() const noexcept
    {
        return liveAllocations != 0U || liveBytes != 0U || liveMutexes != 0U ||
               liveSemaphores != 0U || liveQueues != 0U || liveTimers != 0U || liveTasks != 0U;
    }
};
/// @brief Typed C++20 wrapper enforcing complete vtable validation and Core-0 affinity.
class RadioOsiShim
{
public:
    using Status = foundation::Status;
    using Code = foundation::StatusCode;
    using HandleRes = foundation::Expected<std::uint32_t>;
    RadioOsiShim() noexcept = default;
    [[nodiscard]] Status Bind(const RadioOsiFuncs& funcs) noexcept;
    [[nodiscard]] bool IsBound() const noexcept { return m_bound; }
    [[nodiscard]] std::uint32_t CoreId() const noexcept
    {
        return m_bound ? m_f.coreId(m_f.ctx) : ~0U;
    }
    [[nodiscard]] std::uint64_t NowUs() const noexcept
    {
        return m_bound ? m_f.nowUs(m_f.ctx) : 0ULL;
    }
    [[nodiscard]] void* Allocate(std::size_t n) const noexcept
    {
        return m_bound ? m_f.allocBytes(m_f.ctx, n) : nullptr;
    }
    [[nodiscard]] void* Calloc(std::size_t c, std::size_t e) const noexcept
    {
        return m_bound ? m_f.callocBytes(m_f.ctx, c, e) : nullptr;
    }
    [[nodiscard]] void* Reallocate(void* p, std::size_t n) const noexcept
    {
        return m_bound ? m_f.reallocBytes(m_f.ctx, p, n) : nullptr;
    }
    void Free(void* p) const noexcept
    {
        if (m_bound && p)
        {
            m_f.freeBytes(m_f.ctx, p);
        }
    }
    [[nodiscard]] HandleRes CreateMutex() const noexcept
    {
        return m_bound ? Wrap(m_f.mutexCreate(m_f.ctx)) : HandleRes{Code::InvalidState};
    }
    [[nodiscard]] Status LockMutex(OsiMutexHandle h, std::uint32_t ms) const noexcept
    {
        return (m_bound && h) ? Flag(m_f.mutexLock(m_f.ctx, h, ms), Code::TimedOut)
                              : Status{Code::InvalidHandle};
    }
    [[nodiscard]] Status UnlockMutex(OsiMutexHandle h) const noexcept
    {
        return (m_bound && h) ? Flag(m_f.mutexUnlock(m_f.ctx, h), Code::InvalidState)
                              : Status{Code::InvalidHandle};
    }
    void DeleteMutex(OsiMutexHandle h) const noexcept
    {
        if (m_bound && h)
        {
            m_f.mutexDelete(m_f.ctx, h);
        }
    }
    [[nodiscard]] HandleRes CreateSemaphore(std::uint32_t m, std::uint32_t i) const noexcept
    {
        return (m_bound && m && i <= m) ? Wrap(m_f.semCreate(m_f.ctx, m, i))
                                        : HandleRes{Code::InvalidArgument};
    }
    [[nodiscard]] Status TakeSemaphore(OsiSemaphoreHandle h, std::uint32_t ms) const noexcept
    {
        return (m_bound && h) ? Flag(m_f.semTake(m_f.ctx, h, ms), Code::WouldBlock)
                              : Status{Code::InvalidHandle};
    }
    [[nodiscard]] Status GiveSemaphore(OsiSemaphoreHandle h) const noexcept
    {
        return (m_bound && h) ? Flag(m_f.semGive(m_f.ctx, h), Code::OutOfRange)
                              : Status{Code::InvalidHandle};
    }
    void DeleteSemaphore(OsiSemaphoreHandle h) const noexcept
    {
        if (m_bound && h)
        {
            m_f.semDelete(m_f.ctx, h);
        }
    }
    [[nodiscard]] HandleRes CreateQueue(std::uint32_t l, std::uint32_t s) const noexcept
    {
        return (m_bound && l && s) ? Wrap(m_f.queueCreate(m_f.ctx, l, s))
                                   : HandleRes{Code::InvalidArgument};
    }
    [[nodiscard]] Status SendQueue(OsiQueueHandle h, const void* p, std::uint32_t ms) const noexcept
    {
        return (m_bound && h && p) ? Flag(m_f.queueSend(m_f.ctx, h, p, ms), Code::QueueFull)
                                   : Status{Code::InvalidArgument};
    }
    [[nodiscard]] Status ReceiveQueue(OsiQueueHandle h, void* p, std::uint32_t ms) const noexcept
    {
        return (m_bound && h && p) ? Flag(m_f.queueReceive(m_f.ctx, h, p, ms), Code::QueueEmpty)
                                   : Status{Code::InvalidArgument};
    }
    void DeleteQueue(OsiQueueHandle h) const noexcept
    {
        if (m_bound && h)
        {
            m_f.queueDelete(m_f.ctx, h);
        }
    }
    [[nodiscard]] HandleRes CreateTimer(OsiTimerCallback cb, void* a) const noexcept
    {
        return (m_bound && cb) ? Wrap(m_f.timerCreate(m_f.ctx, cb, a))
                               : HandleRes{Code::InvalidArgument};
    }
    [[nodiscard]] Status ArmTimer(OsiTimerHandle h, std::uint64_t p, bool r) const noexcept
    {
        return (m_bound && h && p) ? Flag(m_f.timerArm(m_f.ctx, h, p, r), Code::NotFound)
                                   : Status{Code::InvalidArgument};
    }
    [[nodiscard]] Status DisarmTimer(OsiTimerHandle h) const noexcept
    {
        return (m_bound && h) ? Flag(m_f.timerDisarm(m_f.ctx, h), Code::NotFound)
                              : Status{Code::InvalidHandle};
    }
    void DeleteTimer(OsiTimerHandle h) const noexcept
    {
        if (m_bound && h)
        {
            m_f.timerDelete(m_f.ctx, h);
        }
    }
    [[nodiscard]] HandleRes CreateRadioTask(const char* name, OsiTaskEntry entry, void* arg,
                                            std::uint32_t core = kRadioOsiCoreZero) const noexcept;
    void DeleteTask(OsiTaskHandle h) const noexcept
    {
        if (m_bound && h)
        {
            m_f.taskDelete(m_f.ctx, h);
        }
    }

private:
    [[nodiscard]] static Status Flag(bool ok, Code e) noexcept
    {
        return ok ? Status::ok() : Status{e};
    }
    [[nodiscard]] static HandleRes Wrap(std::uint32_t h) noexcept
    {
        return h ? HandleRes{h} : HandleRes{Code::OutOfMemory};
    }
    RadioOsiFuncs m_f{};
    bool m_bound{false};
};
/// @brief Deterministic static-pool fake host backend with leak accounting and clock-driven timers.
class HostRadioOsiBackend
{
public:
    static constexpr std::size_t kPoolBytes = 16384U;
    static constexpr std::size_t kSlotBytes = 256U;
    static constexpr std::size_t kMaxBlocks = kPoolBytes / kSlotBytes;
    static constexpr std::size_t kMaxMutexes = 8U;
    static constexpr std::size_t kMaxSemaphores = 8U;
    static constexpr std::size_t kMaxQueues = 4U;
    static constexpr std::size_t kMaxQueueBytes = 512U;
    static constexpr std::size_t kMaxTimers = 8U;
    static constexpr std::size_t kMaxTasks = 4U;
    HostRadioOsiBackend() noexcept { Reset(); }
    void Reset() noexcept
    {
        m_heap.fill(0U);
        m_blocks.fill({});
        m_mutexes.fill({});
        m_semaphores.fill({});
        m_queues.fill({});
        m_timers.fill({});
        m_tasks.fill({});
        m_nextHandle = 1U;
        m_stats = {};
    }
    [[nodiscard]] RadioOsiFuncs BuildVtable() noexcept;
    [[nodiscard]] RadioOsiStats Stats() const noexcept { return m_stats; }
    [[nodiscard]] bool HasLeaks() const noexcept { return m_stats.HasLeaks(); }
    std::uint32_t AdvanceClockUs(std::uint64_t deltaUs) noexcept;

private:
    struct PoolBlock
    {
        std::size_t requested{0U};
        std::size_t slots{0U};
        bool inUse{false};
    };
    struct MutexSlot
    {
        std::uint32_t handle{0U};
        bool inUse{false};
        bool locked{false};
    };
    struct SemaphoreSlot
    {
        std::uint32_t handle{0U};
        std::uint32_t count{0U};
        std::uint32_t maxCount{0U};
        bool inUse{false};
    };
    struct QueueSlot
    {
        std::uint32_t handle{0U};
        std::uint32_t length{0U};
        std::uint32_t itemSize{0U};
        std::uint32_t head{0U};
        std::uint32_t count{0U};
        bool inUse{false};
        std::array<std::uint8_t, kMaxQueueBytes> storage{};
    };
    struct TimerSlot
    {
        std::uint32_t handle{0U};
        OsiTimerCallback cb{nullptr};
        void* arg{nullptr};
        std::uint64_t periodUs{0ULL};
        std::uint64_t fireAtUs{0ULL};
        bool periodic{false};
        bool armed{false};
        bool inUse{false};
    };
    struct TaskSlot
    {
        std::uint32_t handle{0U};
        bool inUse{false};
    };

    [[nodiscard]] void* AllocImpl(std::size_t size) noexcept;
    [[nodiscard]] void* ReallocImpl(void* ptr, std::size_t newSize) noexcept;
    void FreeImpl(void* ptr) noexcept;
    friend struct HostOsiOps;
    alignas(8) std::array<std::uint8_t, kPoolBytes> m_heap{};
    std::array<PoolBlock, kMaxBlocks> m_blocks{};
    std::array<MutexSlot, kMaxMutexes> m_mutexes{};
    std::array<SemaphoreSlot, kMaxSemaphores> m_semaphores{};
    std::array<QueueSlot, kMaxQueues> m_queues{};
    std::array<TimerSlot, kMaxTimers> m_timers{};
    std::array<TaskSlot, kMaxTasks> m_tasks{};
    std::uint32_t m_nextHandle{1U};
    RadioOsiStats m_stats{};
};

} // namespace gbx::api::networking
