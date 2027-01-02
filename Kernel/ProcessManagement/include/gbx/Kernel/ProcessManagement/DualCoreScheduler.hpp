/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (ProcessManagement)
 * Module: GbxKernelProcess
 * File:   DualCoreScheduler.hpp
 *
 * Declares DualCoreScheduler, an asymmetric preemptive tickless dual-core
 * scheduler dedicating Core 0 to realtime tasks and Core 1 to general/app
 * workloads. Fixed static task/timer pools; zero heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Kernel/Abi/ProcessManagement/ProcessTypes.h"
#include "gbx/Kernel/ProcessManagement/RunQueue.hpp"
#include "gbx/Kernel/ProcessManagement/TicklessTimerQueue.hpp"

namespace gbx::kernel::process
{

/// Asymmetric preemptive tickless dual-core scheduler for deterministic host simulation and kernel
/// dispatch. Core 0 is dedicated to GBX_CORE_0_REALTIME; Core 1 hosts GBX_CORE_1_GENERAL and
/// GBX_CORE_ANY workloads to protect realtime determinism on Core 0.
class DualCoreScheduler
{
public:
    static constexpr std::size_t kMaxCores = 2U;
    static constexpr std::size_t kMaxTasks = RunQueue::kMaxQueueNodes;
    static constexpr std::uint16_t kInvalidTask = RunQueue::kInvalidNode;
    static constexpr std::uint8_t kCoreRealtime = 0U;
    static constexpr std::uint8_t kCoreGeneral = 1U;
    static constexpr foundation::Duration kDefaultQuantum =
        foundation::Duration::from_milliseconds(10);

    DualCoreScheduler() noexcept;

    [[nodiscard]] foundation::Expected<std::uint16_t>
    CreateTask(std::uint8_t basePriority, GbxCoreAffinity affinity,
               foundation::Duration quantum = kDefaultQuantum) noexcept;

    [[nodiscard]] foundation::Status EnqueueTask(std::uint16_t taskId,
                                                 foundation::MonotonicTime now) noexcept;
    [[nodiscard]] foundation::Status YieldCurrent(std::uint8_t coreId,
                                                  foundation::MonotonicTime now) noexcept;
    [[nodiscard]] foundation::Status SleepUntil(std::uint16_t taskId, foundation::Deadline deadline,
                                                foundation::MonotonicTime now,
                                                bool wakeFromSleep = false) noexcept;
    [[nodiscard]] foundation::Status SetTaskPriority(std::uint16_t taskId, std::uint8_t newPriority,
                                                     foundation::MonotonicTime now) noexcept;
    [[nodiscard]] foundation::Status BlockCurrent(std::uint8_t core, std::uint32_t key,
                                                  GbxThreadState reason,
                                                  foundation::Deadline deadline,
                                                  foundation::MonotonicTime now) noexcept;
    [[nodiscard]] std::uint8_t Wake(std::uint32_t key, foundation::MonotonicTime now) noexcept;
    [[nodiscard]] bool TimedOut(std::uint16_t id) const noexcept
    {
        return id < kMaxTasks && m_tasks[id].timedOut;
    }
    [[nodiscard]] foundation::Deadline NextDispatchDeadline(std::uint8_t core) const noexcept;
    [[nodiscard]] std::uint8_t AdvanceCore(std::uint8_t core,
                                           foundation::MonotonicTime now) noexcept;
    [[nodiscard]] foundation::Status SuspendTask(std::uint16_t taskId,
                                                 foundation::MonotonicTime now = {}) noexcept
    {
        TaskSlot* slot = LookupTask(taskId);
        if (slot == nullptr)
        {
            return foundation::StatusCode::NotFound;
        }
        if (slot->state == GBX_THREAD_DEAD)
        {
            return foundation::StatusCode::InvalidState;
        }
        const auto coreId = slot->assignedCore;
        if (now < m_cores[coreId].lastAccountTime)
            now = m_cores[coreId].lastAccountTime;
        AccountRunningTime(coreId, now);
        const auto status = DetachFromActive(taskId);
        if (status.is_ok())
        {
            slot->state = GBX_THREAD_SUSPENDED;
            slot->waitKey = 0U;
            EvaluateCoreDispatch(coreId, now);
        }
        return status;
    }
    [[nodiscard]] foundation::Status ResumeTask(std::uint16_t taskId,
                                                foundation::MonotonicTime now) noexcept
    {
        TaskSlot* slot = LookupTask(taskId);
        if (slot == nullptr)
        {
            return foundation::StatusCode::NotFound;
        }
        if (slot->state != GBX_THREAD_SUSPENDED)
        {
            return foundation::StatusCode::InvalidState;
        }
        slot->state = GBX_THREAD_CREATED;
        return EnqueueTask(taskId, now);
    }
    [[nodiscard]] foundation::Status TerminateTask(std::uint16_t taskId,
                                                   foundation::MonotonicTime now = {}) noexcept
    {
        TaskSlot* slot = LookupTask(taskId);
        if (slot == nullptr)
        {
            return foundation::StatusCode::NotFound;
        }
        const auto coreId = slot->assignedCore;
        if (now < m_cores[coreId].lastAccountTime)
            now = m_cores[coreId].lastAccountTime;
        AccountRunningTime(coreId, now);
        const auto status = DetachFromActive(taskId);
        if (status.is_ok())
        {
            *slot = TaskSlot{};
            EvaluateCoreDispatch(coreId, now);
        }
        return status;
    }

    [[nodiscard]] foundation::Expected<std::uint16_t>
    DispatchCore(std::uint8_t coreId, foundation::MonotonicTime now) noexcept;
    [[nodiscard]] foundation::Deadline AdvanceTo(foundation::MonotonicTime now) noexcept;

    [[nodiscard]] foundation::Deadline
    NextWakeupDeadline(bool wakeFromSleepOnly = false) const noexcept
    {
        return m_timers.NextDeadline(wakeFromSleepOnly);
    }
    [[nodiscard]] foundation::Duration
    IdleTicklessDelta(foundation::MonotonicTime now, bool wakeFromSleepOnly = false) const noexcept
    {
        return CanEnterLowPowerSleep() ? m_timers.TicklessDelta(now, wakeFromSleepOnly)
                                       : foundation::Duration::zero();
    }
    [[nodiscard]] bool CanEnterLowPowerSleep() const noexcept
    {
        return m_cores[kCoreRealtime].runningTask == kInvalidTask &&
               m_cores[kCoreGeneral].runningTask == kInvalidTask &&
               m_cores[kCoreRealtime].runQueue.IsEmpty() &&
               m_cores[kCoreGeneral].runQueue.IsEmpty();
    }

    [[nodiscard]] std::uint16_t RunningTask(std::uint8_t coreId) const noexcept
    {
        return (coreId < kMaxCores) ? m_cores[coreId].runningTask : kInvalidTask;
    }
    [[nodiscard]] GbxThreadState TaskState(std::uint16_t taskId) const noexcept
    {
        return (taskId < kMaxTasks && m_tasks[taskId].allocated) ? m_tasks[taskId].state
                                                                 : GBX_THREAD_DEAD;
    }
    [[nodiscard]] foundation::Duration TaskCpuTime(std::uint16_t taskId) const noexcept
    {
        return (taskId < kMaxTasks && m_tasks[taskId].allocated) ? m_tasks[taskId].cpuTime
                                                                 : foundation::Duration::zero();
    }
    [[nodiscard]] std::uint64_t ContextSwitches(std::uint8_t coreId) const noexcept
    {
        return (coreId < kMaxCores) ? m_cores[coreId].contextSwitches : 0U;
    }
    [[nodiscard]] std::uint64_t Preemptions(std::uint8_t coreId) const noexcept
    {
        return (coreId < kMaxCores) ? m_cores[coreId].preemptions : 0U;
    }

    void Reset() noexcept
    {
        m_tasks.fill(TaskSlot{});
        for (CoreState& core : m_cores)
        {
            core.runQueue.Clear();
            core.runningTask = kInvalidTask;
            core.lastAccountTime = foundation::MonotonicTime{};
            core.contextSwitches = 0U;
            core.preemptions = 0U;
        }
        m_timers.Clear();
    }

private:
    struct TaskSlot
    {
        GbxThreadState state{GBX_THREAD_DEAD};
        GbxCoreAffinity affinity{GBX_CORE_ANY};
        std::uint8_t priority{0U};
        std::uint8_t assignedCore{kCoreGeneral};
        std::uint32_t sleepTimerId{0U};
        foundation::Duration quantum{kDefaultQuantum};
        foundation::Duration sliceRemaining{kDefaultQuantum};
        foundation::Duration cpuTime{foundation::Duration::zero()};
        bool allocated{false};
        bool timedOut{false};
        std::uint32_t waitKey{0};
    };

    struct CoreState
    {
        RunQueue runQueue;
        std::uint16_t runningTask{kInvalidTask};
        foundation::MonotonicTime lastAccountTime{};
        std::uint64_t contextSwitches{0U};
        std::uint64_t preemptions{0U};

        explicit CoreState(GbxCoreAffinity domain) noexcept
            : runQueue(domain)
        {
        }
    };

    [[nodiscard]] static constexpr std::uint8_t SelectTargetCore(GbxCoreAffinity affinity) noexcept
    {
        return (affinity == GBX_CORE_0_REALTIME) ? kCoreRealtime : kCoreGeneral;
    }
    [[nodiscard]] TaskSlot* LookupTask(std::uint16_t taskId) noexcept
    {
        return (taskId < kMaxTasks && m_tasks[taskId].allocated) ? &m_tasks[taskId] : nullptr;
    }
    [[nodiscard]] foundation::Status DetachFromActive(std::uint16_t taskId) noexcept;
    void DispatchNextIfIdle(CoreState& core, foundation::MonotonicTime now) noexcept
    {
        const auto next = core.runQueue.DequeueHighest();
        if (now > core.lastAccountTime)
            core.lastAccountTime = now;
        if (next.has_value())
        {
            core.runningTask = next.value();
            ++core.contextSwitches;
            m_tasks[core.runningTask].state = GBX_THREAD_RUNNING;
        }
    }
    void AccountRunningTime(std::uint8_t coreId, foundation::MonotonicTime now) noexcept;
    std::uint8_t WakeExpiredTimers(foundation::MonotonicTime now) noexcept;
    void EvaluateCoreDispatch(std::uint8_t coreId, foundation::MonotonicTime now) noexcept;

    std::array<TaskSlot, kMaxTasks> m_tasks{};
    std::array<CoreState, kMaxCores> m_cores;
    TicklessTimerQueue m_timers{};
};

} // namespace gbx::kernel::process
