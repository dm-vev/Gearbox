/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (ProcessManagement)
 * Module: GbxKernelProcess
 * File:   DualCoreScheduler.cpp
 *
 * Implements DualCoreScheduler task lifecycle, core-affinity dispatch,
 * time-slice accounting, timer wakeups, and preemption. Zero heap allocation.
 */

#include "gbx/Kernel/ProcessManagement/DualCoreScheduler.hpp"

namespace gbx::kernel::process
{

DualCoreScheduler::DualCoreScheduler() noexcept
    : m_cores{CoreState(GBX_CORE_0_REALTIME), CoreState(GBX_CORE_1_GENERAL)}
{
}

foundation::Expected<std::uint16_t>
DualCoreScheduler::CreateTask(std::uint8_t basePriority, GbxCoreAffinity affinity,
                              foundation::Duration quantum) noexcept
{
    if (basePriority > GBX_PRIORITY_MAX || affinity > GBX_CORE_1_GENERAL ||
        quantum.nanoseconds() <= 0)
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    for (std::uint16_t taskId = 0U; taskId < kMaxTasks; ++taskId)
    {
        if (!m_tasks[taskId].allocated)
        {
            m_tasks[taskId] = TaskSlot{GBX_THREAD_CREATED,
                                       affinity,
                                       basePriority,
                                       SelectTargetCore(affinity),
                                       0U,
                                       quantum,
                                       quantum,
                                       foundation::Duration::zero(),
                                       true};
            return taskId;
        }
    }
    return foundation::Status{foundation::StatusCode::QueueFull};
}

foundation::Status DualCoreScheduler::EnqueueTask(std::uint16_t taskId,
                                                  foundation::MonotonicTime now) noexcept
{
    TaskSlot* slot = LookupTask(taskId);
    if (slot == nullptr)
    {
        return foundation::StatusCode::NotFound;
    }
    if (slot->state == GBX_THREAD_DEAD || slot->state == GBX_THREAD_SUSPENDED)
    {
        return foundation::StatusCode::InvalidState;
    }
    if (slot->state == GBX_THREAD_READY || slot->state == GBX_THREAD_RUNNING)
    {
        return foundation::StatusCode::AlreadyExists;
    }
    const auto status =
        m_cores[slot->assignedCore].runQueue.Enqueue(taskId, slot->priority, slot->affinity);
    if (!status.is_ok())
    {
        return status;
    }
    slot->state = GBX_THREAD_READY;
    EvaluateCoreDispatch(slot->assignedCore, now);
    return foundation::Status::ok();
}

foundation::Status DualCoreScheduler::YieldCurrent(std::uint8_t coreId,
                                                   foundation::MonotonicTime now) noexcept
{
    if (coreId >= kMaxCores)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    AccountRunningTime(coreId, now);
    CoreState& core = m_cores[coreId];
    if (core.runningTask == kInvalidTask)
    {
        return foundation::StatusCode::InvalidState;
    }
    const std::uint16_t yieldedId = core.runningTask;
    TaskSlot& yielded = m_tasks[yieldedId];
    yielded.sliceRemaining = yielded.quantum;
    const auto status = core.runQueue.Enqueue(yieldedId, yielded.priority, yielded.affinity);
    if (!status.is_ok())
    {
        return status;
    }
    yielded.state = GBX_THREAD_READY;
    core.runningTask = kInvalidTask;
    DispatchNextIfIdle(core, now);
    return foundation::Status::ok();
}

foundation::Status DualCoreScheduler::SleepUntil(std::uint16_t taskId,
                                                 foundation::Deadline deadline,
                                                 foundation::MonotonicTime now,
                                                 bool wakeFromSleep) noexcept
{
    TaskSlot* slot = LookupTask(taskId);
    if (slot == nullptr)
    {
        return foundation::StatusCode::NotFound;
    }
    if (slot->state == GBX_THREAD_DEAD || slot->state == GBX_THREAD_SUSPENDED)
    {
        return foundation::StatusCode::InvalidState;
    }
    if (deadline.is_expired(now))
    {
        return foundation::Status::ok();
    }
    const auto timerRes = m_timers.ScheduleOneShot(taskId, deadline, wakeFromSleep);
    if (!timerRes.has_value())
    {
        return timerRes.error();
    }
    if (slot->state == GBX_THREAD_RUNNING)
    {
        AccountRunningTime(slot->assignedCore, now);
    }
    const auto detachStatus = DetachFromActive(taskId);
    if (!detachStatus.is_ok())
    {
        const auto cancelStatus = m_timers.Cancel(timerRes.value());
        return cancelStatus.is_ok() ? detachStatus : cancelStatus;
    }
    slot->sleepTimerId = timerRes.value();
    slot->state = GBX_THREAD_SLEEPING;
    EvaluateCoreDispatch(slot->assignedCore, now);
    return foundation::Status::ok();
}

foundation::Status DualCoreScheduler::SetTaskPriority(std::uint16_t taskId,
                                                      std::uint8_t newPriority,
                                                      foundation::MonotonicTime now) noexcept
{
    if (newPriority > GBX_PRIORITY_MAX)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    TaskSlot* slot = LookupTask(taskId);
    if (slot == nullptr || slot->state == GBX_THREAD_DEAD)
    {
        return foundation::StatusCode::NotFound;
    }
    slot->priority = newPriority;
    if (slot->state == GBX_THREAD_READY)
    {
        const auto status = m_cores[slot->assignedCore].runQueue.Reprioritize(taskId, newPriority);
        if (!status.is_ok())
        {
            return status;
        }
    }
    EvaluateCoreDispatch(slot->assignedCore, now);
    return foundation::Status::ok();
}

foundation::Status DualCoreScheduler::DetachFromActive(std::uint16_t taskId) noexcept
{
    TaskSlot& slot = m_tasks[taskId];
    if (slot.state == GBX_THREAD_READY)
    {
        return m_cores[slot.assignedCore].runQueue.Remove(taskId);
    }
    if (slot.state == GBX_THREAD_RUNNING)
    {
        m_cores[slot.assignedCore].runningTask = kInvalidTask;
    }
    else if (slot.state == GBX_THREAD_SLEEPING && slot.sleepTimerId != 0U)
    {
        const auto cancelStatus = m_timers.Cancel(slot.sleepTimerId);
        if (!cancelStatus.is_ok())
        {
            return cancelStatus;
        }
        slot.sleepTimerId = 0U;
    }
    return foundation::Status::ok();
}

foundation::Expected<std::uint16_t>
DualCoreScheduler::DispatchCore(std::uint8_t coreId, foundation::MonotonicTime now) noexcept
{
    if (coreId >= kMaxCores)
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    CoreState& core = m_cores[coreId];
    if (core.runningTask == kInvalidTask)
    {
        DispatchNextIfIdle(core, now);
    }
    if (core.runningTask == kInvalidTask)
    {
        return foundation::Status{foundation::StatusCode::QueueEmpty};
    }
    return core.runningTask;
}

foundation::Deadline DualCoreScheduler::AdvanceTo(foundation::MonotonicTime now) noexcept
{
    AccountRunningTime(kCoreRealtime, now);
    AccountRunningTime(kCoreGeneral, now);
    WakeExpiredTimers(now);
    EvaluateCoreDispatch(kCoreRealtime, now);
    EvaluateCoreDispatch(kCoreGeneral, now);
    return NextWakeupDeadline(false);
}

void DualCoreScheduler::AccountRunningTime(std::uint8_t coreId,
                                           foundation::MonotonicTime now) noexcept
{
    CoreState& core = m_cores[coreId];
    if (core.runningTask == kInvalidTask || now <= core.lastAccountTime)
    {
        core.lastAccountTime = now;
        return;
    }
    const foundation::Duration elapsed = now - core.lastAccountTime;
    TaskSlot& running = m_tasks[core.runningTask];
    running.cpuTime = foundation::Duration::from_nanoseconds(running.cpuTime.nanoseconds() +
                                                             elapsed.nanoseconds());
    const std::int64_t rem = running.sliceRemaining.nanoseconds() - elapsed.nanoseconds();
    running.sliceRemaining = foundation::Duration::from_nanoseconds((rem > 0) ? rem : 0);
    core.lastAccountTime = now;
}

void DualCoreScheduler::WakeExpiredTimers(foundation::MonotonicTime now) noexcept
{
    std::array<ExpiredTimer, TicklessTimerQueue::kMaxTimers> expired{};
    const std::size_t count = m_timers.Advance(now, expired);
    for (std::size_t index = 0U; index < count; ++index)
    {
        const auto taskId = static_cast<std::uint16_t>(expired[index].ownerId);
        TaskSlot* slot = LookupTask(taskId);
        if (slot != nullptr && slot->state == GBX_THREAD_SLEEPING &&
            slot->sleepTimerId == expired[index].timerId)
        {
            slot->sleepTimerId = 0U;
            slot->sliceRemaining = slot->quantum;
            const auto enq = m_cores[slot->assignedCore].runQueue.Enqueue(taskId, slot->priority,
                                                                          slot->affinity);
            slot->state = enq.is_ok() ? GBX_THREAD_READY : GBX_THREAD_CREATED;
        }
    }
}

void DualCoreScheduler::EvaluateCoreDispatch(std::uint8_t coreId,
                                             foundation::MonotonicTime now) noexcept
{
    CoreState& core = m_cores[coreId];
    if (core.runningTask == kInvalidTask)
    {
        DispatchNextIfIdle(core, now);
        return;
    }
    TaskSlot& running = m_tasks[core.runningTask];
    if (core.runQueue.IsEmpty())
    {
        if (running.sliceRemaining.nanoseconds() == 0)
        {
            running.sliceRemaining = running.quantum;
        }
        return;
    }
    const std::uint8_t highestReady = core.runQueue.HighestPriority();
    const bool higherPreempts = highestReady > running.priority;
    const bool sliceExpired =
        (running.sliceRemaining.nanoseconds() == 0) && (highestReady >= running.priority);
    if (!higherPreempts && !sliceExpired)
    {
        return;
    }
    AccountRunningTime(coreId, now);
    if (sliceExpired)
    {
        running.sliceRemaining = running.quantum;
    }
    const std::uint16_t id = core.runningTask;
    // Time-slice expiry rotates to the back; higher-priority preemption keeps front spot.
    const auto enq = sliceExpired
                         ? core.runQueue.Enqueue(id, running.priority, running.affinity)
                         : core.runQueue.EnqueueFront(id, running.priority, running.affinity);
    if (!enq.is_ok())
    {
        return;
    }
    running.state = GBX_THREAD_READY;
    core.runningTask = kInvalidTask;
    ++core.preemptions;
    DispatchNextIfIdle(core, now);
}

} // namespace gbx::kernel::process
